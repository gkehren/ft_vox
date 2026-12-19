#include <Sim/GameSimulation.hpp>
#include <World/WorldCollisionView.hpp>

#include <algorithm>
#include <cmath>

namespace sim
{
namespace
{
using namespace trail;
using items::ItemId;

bool matches(ItemId item, Material group)
{
    using enum ItemId;
    switch (group)
    {
    case Material::Earth:
        return item == Dirt || item == CoarseDirt || item == Gravel || item == Sand ||
               item == RedSand || item == Cobblestone;
    case Material::Brick: return item == Bricks;
    case Material::Reed: return item == BambooStalk;
    case Material::Log:
        return item == OakLog || item == AcaciaLog || item == JungleLog || item == DarkOakLog ||
               item == MangroveLog || item == SpruceLog || item == CherryLog || item == BirchLog;
    case Material::Rock: return item == Cobblestone;
    case Material::Sand: return item == Sand || item == RedSand;
    case Material::None: return false;
    }
    return false;
}

// Slab clipping, normalized ray. On a tie a wall wins over a mob; stable
// incarnation order resolves overlap between two actors.
double entry(const physics::Aabb &box, glm::dvec3 eye, glm::dvec3 ray, double limit)
{
    double tNear = 0.0, tFar = limit;
    for (int axis = 0; axis < 3; ++axis)
    {
        if (std::abs(ray[axis]) < 1e-12)
        {
            if (eye[axis] < box.min[axis] || eye[axis] >= box.max[axis])
                return limit;
            continue;
        }
        const double a = (box.min[axis] - eye[axis]) / ray[axis];
        const double b = (box.max[axis] - eye[axis]) / ray[axis];
        tNear = std::max(tNear, std::min(a, b));
        tFar = std::min(tFar, std::max(a, b));
        if (tNear >= tFar)
            return limit;
    }
    return tNear;
}
} // namespace

unsigned trail::available(const items::Inventory &bag, Material material)
{
    unsigned total = 0;
    for (auto stack : bag.slots())
        if (matches(stack.item, material))
            total += stack.count;
    return total;
}

Result trail::prepare(items::Inventory &staged, Recipe page)
{
    if (size_t(page) >= book.size())
        return Result::Inactive;
    auto copy = staged;
    const auto pattern = book[size_t(page)];
    for (auto cost : {pattern.first, pattern.second})
    {
        for (int i = 0; i < items::kInventorySize && cost.count; ++i)
        {
            const auto stack = copy.stack(i);
            if (matches(stack.item, cost.material))
                cost.count -= copy.removeCount(i, cost.count).removed.count;
        }
        if (cost.count)
            return Result::Missing;
    }
    if (!pattern.product.isEmpty() && copy.addStack(pattern.product).result != items::ItemResult::Ok)
        return Result::Full;
    staged = copy;
    return Result::Crafted;
}

bool GameSimulation::onTrail() const
{
    const auto &player = localState();
    return m_trail.enabled && m_world && m_players.size() == 1 && player.positioned && !player.flight;
}

Focus GameSimulation::trailFocus(glm::dvec3 direction) const
{
    Focus out;
    const double length = glm::length(direction);
    if (!onTrail() || !(length > 0) || !std::isfinite(length))
        return out;
    const auto eye = localState().controller.eye();
    const auto ray = direction / length;
    WorldCollisionView world(*m_world);
    const auto hit = traceVoxelTarget(world, eye, direction);
    double limit = (hit.hit || hit.terrainUnavailable) ? hit.distance : kInteractionReach;
    if (m_mobsEnabled)
        for (const auto &mob : m_mobs.mobs())
        {
            const double distance = entry(mob.body.bounds(), eye, ray, limit);
            if (distance < limit)
            {
                limit = distance;
                out = {mob.replicationId, mob.species, mob.vitality, mob.ram, mob.windup > 0, distance <= 3.25};
            }
        }
    if (!out.actor && hit.hit)
    {
        out.terrain = true;
        out.hasFace = hit.hasPlaceFace;
        out.cell = hit.block;
        out.adjacent = hit.adjacent;
    }
    return out;
}

Result GameSimulation::craftTrail(const Focus &target)
{
    auto &player = localState();
    auto staged = player.inventory;
    const Result result = prepare(staged, m_trail.page);
    if (result != Result::Crafted)
        return result;
    if (m_trail.page == Recipe::Call)
    {
        if (!m_mobsEnabled)
            return Result::Inactive;
        if (std::ranges::any_of(m_mobs.mobs(), [](const auto &mob) { return mob.ram; }))
            return Result::AlreadyCalled;
        if (!target.hasFace || target.adjacent.y != target.cell.y + 1 ||
            !cellInWorldEnvelope(target.adjacent))
            return Result::AimGround;
        const auto feet = glm::dvec3(target.adjacent) + glm::dvec3(0.5, physics::skin, 0.5);
        const auto gap = feet - player.controller.body.position;
        // Don't materialise a ram in the player or immediately knock them back.
        if (gap.x * gap.x + gap.z * gap.z < 4.0)
            return Result::AimGround;
        WorldCollisionView world(*m_world);
        if (!m_mobs.callRam(feet, world))
            return Result::NoRoom;
    }
    else
    {
        // Put a new tool in hand if the normal add path left it on the bar.
        // Never displace a stack to reach a product in the main inventory.
        const auto product = book[size_t(m_trail.page)].product.item;
        for (int slot = 0; slot < items::kHotbarSize; ++slot)
            if (staged.stack(slot).item == product)
            {
                staged.setSelectedSlot(slot);
                break;
            }
    }
    player.inventory = staged;
    return m_trail.page == Recipe::Call ? Result::Called : Result::Crafted;
}

Result GameSimulation::trailAction(Action action, glm::dvec3 direction, WorldEditResult *edit)
{
    if (edit)
        *edit = {};
    if (!onTrail() || localState().controller.body.waitingForTerrain)
        return Result::Inactive;
    if (action == Action::Next)
    {
        m_trail.page = Recipe((size_t(m_trail.page) + 1) % book.size());
        return m_trail.notify(Result::None);
    }
    const Focus target = trailFocus(direction);
    const auto say = [&](Result result) { return m_trail.notify(result); };
    if (action == Action::Make)
        return say(craftTrail(target));
    if (action == Action::Place)
    {
        if (!target.hasFace || std::ranges::any_of(m_mobs.mobs(), [&](const auto &mob) {
                return physics::overlaps(mob.body.bounds(), physics::voxelBounds(target.adjacent));
            }))
            return say(Result::Blocked);
        return say(placeSelectedBlock(target.adjacent, edit) == PlaceResult::Ok ?
                   Result::Placed : Result::Blocked);
    }
    if (action != Action::Primary)
        return Result::Inactive;
    if (!target.actor)
    {
        if (!target.terrain)
            return say(Result::Miss);
        return say(breakBlock(target.cell, edit) == BreakResult::Ok ? Result::Mining : Result::Blocked);
    }

    if (!target.inReach)
        return say(Result::TooFar);
    if (m_trail.cooldown > 0.0)
        return say(Result::Recovering);
    const auto damage = inventory().selectedStack().item == ItemId::Bricks ? 2u : 1u;
    const bool finalHit = damage >= target.health;
    if (finalHit)
    {
        // Reserve the one physical drop before removing the mob. Do not
        // evict an older item if the world entity budget is already full.
        const auto &population = m_mobs.mobs();
        const auto it = std::ranges::find(population, target.actor, &entities::Mob::replicationId);
        if (it == population.end() || m_items.size() >= items::ItemEntitySettings::capacity ||
            !m_items.spawn({ItemId::BambooStalk, uint16_t(target.ram ? 2 : 1)},
                           it->body.position + glm::dvec3(0, 0.35, 0), {0, 2.0, 0}, 6))
            return say(Result::Full);
    }
    m_mobs.strike(target.actor, damage, direction);
    m_trail.cooldown = 0.32;
    return say(!finalHit ? Result::Hit : target.ram ? Result::RamLoot : Result::Loot);
}

void GameSimulation::advanceTrail(const PlayerCommand &input, const WorldCollisionView &world)
{
    auto &state = m_trail;
    auto &player = localState();
    auto &controller = player.controller;
    auto &body = controller.body;
    auto &settings = controller.settings;
    constexpr double dt = physics::PlayerController::fixedStep;
    state.cooldown = std::max(0.0, state.cooldown - dt);
    state.noticeTime = std::max(0.0, state.noticeTime - dt);
    if (state.noticeTime == 0.0)
        state.notice = Result::None;
    if (state.motionReset != player.motionReset || body.waitingForTerrain)
    {
        state.motionReset = player.motionReset;
        state.takeoff.reset();
        state.onPad = false;
    }

    const glm::dvec2 position(body.position.x, body.position.z);
    const bool dry = controller.submerged.water + controller.submerged.lava == 0;
    if (state.onPad && body.velocity.y > settings.jumpSpeed && !state.takeoff)
    {
        state.takeoff = position;
        state.notify(Result::Launch);
    }
    if (!dry)
        state.takeoff.reset();
    if (state.takeoff && body.grounded)
    {
        state.last = glm::length(position - *state.takeoff);
        state.best = std::max(state.best, state.last);
        state.takeoff.reset();
        state.notify(Result::Landed);
    }

    // Only the centre support on the current grid can launch. Reads observe
    // pending edits, so a deleted pad cannot provide a free boosted jump.
    TextureType tile = AIR;
    if (dry && !body.waitingForTerrain && body.grounded)
        world.sampleWithType(glm::ivec3(glm::floor(body.position - glm::dvec3(0, 2 * physics::skin, 0))), &tile);
    state.onPad = tile == BAMBOO_BLOCK;
    state.onRoad = tile == STONE_BRICKS;
    state.gliding = dry && !body.grounded && body.velocity.y < 0 && input.swimUp &&
                    player.inventory.selectedStack().item == ItemId::Glass;
    if (state.onPad)
        settings.jumpSpeed = 15.0;
    if (state.onRoad)
        settings.sprintSpeed = 11.0;
    if (state.gliding)
        settings.terminalSpeed = 3.0;

    glm::dvec3 impulse{};
    if (m_mobsEnabled && m_mobs.repel(body, impulse))
    {
        body.velocity = impulse;
        state.cooldown = 0.55;
        state.notify(Result::Knocked);
    }
}
} // namespace sim
