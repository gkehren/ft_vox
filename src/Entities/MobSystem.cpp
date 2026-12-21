#include "MobSystem.hpp"
#include <utils.hpp>
#include <algorithm>
#include <cassert>
#include <cmath>
#include <limits>
#include <numbers>

namespace entities
{
namespace
{
uint64_t mix(uint64_t x)
{
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}
double random(uint64_t &state)
{
    state = mix(state);
    return double(state >> 11) * 0x1.0p-53;
}
double angle(double v)
{
    return std::remainder(v, 2 * std::numbers::pi);
}
double distance2(glm::dvec3 a, glm::dvec3 b)
{
    auto d = glm::dvec2(a.x - b.x, a.z - b.z);
    return glm::dot(d, d);
}
bool dry(const physics::VoxelCollisionWorld &w, const physics::Body &b, physics::QueryStats &q)
{
    if (!physics::clear(w, b.bounds(), q))
        return false;
    auto i = physics::immersion(w, b.bounds(), q);
    return i.water + i.lava < 0.001;
}
// Only invariants the fixed-step loop and populate() arithmetic actually rely
// on (uint32 group-size subtraction, division by fixedStep, percentage draw).
// Deliberately lenient about, e.g., retireDistance < spawnMax.
// Issue #476: these were assert-only, so Release accepted fixedStep <= 0
// (division by zero / huge float->uint64 UB). Now runtime-checked too.
bool settingsAreValid(const MobSettings &s)
{
    return std::isfinite(s.spawnMin) && std::isfinite(s.spawnMax) && std::isfinite(s.retireDistance) &&
           std::isfinite(s.spawnInterval) && std::isfinite(s.spawnChance) && std::isfinite(s.fixedStep) &&
           s.spawnMin >= 0.0 && s.spawnMax >= s.spawnMin &&
           s.spawnInterval > 0.0 &&
           s.spawnChance >= 0.0 && s.spawnChance <= 1.0 &&
           s.minGroupSize > 0 && s.maxGroupSize >= s.minGroupSize &&
           s.maxGroupAttemptsPerScan > 0 &&
           s.fixedStep > 0.0 &&
           s.maxSteps > 0;
}
void validateSettings([[maybe_unused]] const MobSettings &s)
{
    assert(settingsAreValid(s) && "MobSettings failed validation");
}
} // namespace
MobSystem::MobSystem()
{
    m_mobs.reserve(MobSettings::capacity);
    m_groups.reserve(256);
}
void MobSystem::reset(uint64_t seed)
{
    m_seed = seed;
    m_mobs.clear();
    m_groups.clear();
    m_accumulator = m_spawnTimer = 0;
    m_dropped = 0;
    m_nextReplicationId = 1;
    m_nextObserver = 0;
}
static bool validSpecies(MobSpecies species)
{
    return static_cast<size_t>(species) < kMobSpeciesCount;
}
static bool validMobState(const Mob &m)
{
    return validSpecies(m.species) &&
           std::isfinite(m.body.position.x) && std::isfinite(m.body.position.y) && std::isfinite(m.body.position.z) &&
           std::isfinite(m.body.velocity.x) && std::isfinite(m.body.velocity.y) && std::isfinite(m.body.velocity.z) &&
           std::isfinite(m.body.size.x) && std::isfinite(m.body.size.y) && std::isfinite(m.body.size.z) &&
           m.body.size.x > 0.0 && m.body.size.y > 0.0 && m.body.size.z > 0.0 &&
           std::isfinite(m.yaw) && std::isfinite(m.targetYaw);
}
bool MobSystem::add(MobSpecies species, glm::dvec3 feet, uint64_t id, uint64_t origin,
                    const physics::VoxelCollisionWorld &world)
{
    if (m_mobs.size() >= MobSettings::capacity || !validSpecies(species) ||
        !std::isfinite(feet.x) || !std::isfinite(feet.y) || !std::isfinite(feet.z) ||
        m_nextReplicationId == UINT64_MAX)
        return false;
    // Issue #476: refuse non-finite feet positions before they reach the
    // physics solver's floor->int conversions (UB for NaN/inf).
    if (!std::isfinite(feet.x) || !std::isfinite(feet.y) || !std::isfinite(feet.z))
        return false;
    for (auto &m : m_mobs)
        if (m.id == id)
            return false;
    Mob m{};
    m.id = id;
    m.origin = origin;
    m.randomState = mix(id ^ m_seed);
    m.species = species;
    m.body.position = feet;
    m.body.size = speciesSettings[size_t(species)].size;
    if (!dry(world, m.body, m_queries))
        return false;
    auto support = physics::sweep(world, m.body.bounds(), {0, -0.05, 0}, m_queries);
    if (!support.solidGround)
        return false;
    for (auto &other : m_mobs)
        if (physics::overlaps(m.body.bounds(), other.body.bounds()))
            return false;
    m.body.grounded = true;
    m.previous = feet;
    m.yaw = m.previousYaw = m.targetYaw = random(m.randomState) * 6.283185307;
    m.timer = 2 + 4 * random(m.randomState);
    m.replicationId = m_nextReplicationId++;
    assert(size_t(m.species) < kMobSpeciesCount);
    m_mobs.push_back(m);
    return true;
}
void MobSystem::populate(const MobWorld &world, glm::dvec3 observer, double radius)
{
    // Issue #476: guard the float->int conversions before they happen.
    // A non-finite observer or radius would make ceil/floor -> int UB.
    if (!std::isfinite(observer.x) || !std::isfinite(observer.z) ||
        !std::isfinite(radius) || radius < 0.0)
        return;
    struct Candidate
    {
        int x, z;
        double distance;
    };
    std::array<Candidate, 256> candidates{};
    size_t count = 0;
    // Issue #476 (review findings 6+8): use the shared checked helpers with
    // TIGHT bounds, not bare int range. The scan loop below runs (2r+1)^2
    // iterations, so the previous int-range clamp (r up to ~2^30) allowed
    // ~2^61 iterations from a finite-huge radius. Cap the chunk radius at
    // 4096 and the center to the world-envelope chunk range; an absurd
    // value skips the scan for this tick (safe: spawn is best-effort).
    constexpr int kMaxPopulateChunkRadius = 4096;
    constexpr int kMinEnvelopeChunk = SHRT_MIN / CHUNK_SIZE;          // -2048
    constexpr int kMaxEnvelopeChunk = (SHRT_MAX - 1) / CHUNK_SIZE;    //  2047
    int r = 0, cx = 0, cz = 0;
    if (!checkedCeilToInt(radius / 16.0, 0, kMaxPopulateChunkRadius, r) ||
        !checkedFloorToInt(observer.x / 16.0, kMinEnvelopeChunk, kMaxEnvelopeChunk, cx) ||
        !checkedFloorToInt(observer.z / 16.0, kMinEnvelopeChunk, kMaxEnvelopeChunk, cz))
        return;
    for (int z = cz - r; z <= cz + r; ++z)
        for (int x = cx - r; x <= cx + r; ++x)
        {
            double d = distance2(observer, {x * 16.0 + 8, 0, z * 16.0 + 8});
            if (d > radius * radius || d < settings.spawnMin * settings.spawnMin ||
                count == candidates.size())
                continue;
            candidates[count++] = {x, z, d};
        }
    std::sort(candidates.begin(), candidates.begin() + count, [](const auto &a, const auto &b) {
        if (a.distance != b.distance)
            return a.distance < b.distance;
        return a.z != b.z ? a.z < b.z : a.x < b.x;
    });
    int attempts = 0;
    for (size_t i = 0; i < count && m_mobs.size() < MobSettings::capacity; ++i)
    {
        auto c = candidates[i];
        const uint64_t key = (uint64_t(uint32_t(c.x)) << 32) | uint32_t(c.z);
        uint64_t rng = mix(key ^ mix(m_seed));
        if (random(rng) > settings.spawnChance)
            continue;
        if (std::any_of(m_groups.begin(), m_groups.end(), [&](auto &g) { return g.key == key; }))
            continue;
        // Retry unpublished chunks on a later scan, without monopolizing the budget.
        if (!world.sample({c.x * 16 + 8, 128, c.z * 16 + 8}).available)
            continue;
        if (++attempts > int(settings.maxGroupAttemptsPerScan))
            break;
        const auto speciesIndex = size_t(random(rng) * double(kMobSpeciesCount));
        MobSpecies species = MobSpecies(std::min(speciesIndex, kMobSpeciesCount - 1));
        const int members =
            int(settings.minGroupSize) + int(random(rng) * double(settings.maxGroupSize - settings.minGroupSize + 1));
        bool spawned = false;
        for (int j = 0; j < members; ++j)
        {
            int x = c.x * 16 + 3 + int(random(rng) * 10), z = c.z * 16 + 3 + int(random(rng) * 10);
            auto feet = world.surface(x, z);
            if (!feet || distance2(*feet, observer) < settings.spawnMin * settings.spawnMin ||
                distance2(*feet, observer) > radius * radius)
                continue;
            spawned |= add(species, *feet, mix(key ^ mix(m_seed) ^ uint64_t(j + 1)), key, world);
        }
        // A processed group is not topped up after its members wander away.
        // Failed grass/clearance candidates are also stable until the area retires.
        (void)spawned;
        m_groups.push_back({key, {c.x * 16.0 + 8, c.z * 16.0 + 8}});
    }
}
bool MobSystem::callRam(glm::dvec3 feet, const physics::VoxelCollisionWorld &world)
{
    if (std::ranges::any_of(m_mobs, [](const Mob &mob) { return mob.ram; }) ||
        !add(MobSpecies::Sheep, feet, ~m_nextReplicationId, 0, world))
        return false;
    Mob &mob = m_mobs.back();
    mob.ram = true;
    mob.vitality = 5;
    mob.windup = 1.2;
    return true;
}

bool MobSystem::strike(EntityId incarnation, unsigned damage, glm::dvec3 direction)
{
    auto it = std::ranges::find(m_mobs, incarnation, &Mob::replicationId);
    if (it == m_mobs.end() || damage == 0)
        return false;
    if (damage >= it->vitality)
        m_mobs.erase(it);
    else
    {
        it->vitality -= static_cast<uint8_t>(damage);
        it->body.velocity.y = 3.0;
        it->targetYaw = std::atan2(direction.x, -direction.z);
        it->walking = true;
        it->timer = 2.0;
    }
    return true;
}

// Actual body contact only: a thin wall between the two precludes a hit.
// The existing player sweep resolves the kick, never a teleport.
bool MobSystem::repel(const physics::Body &player, glm::dvec3 &impulse)
{
    for (Mob &mob : m_mobs)
        if (mob.ram && mob.windup <= 0.0 && physics::overlaps(mob.body.bounds(), player.bounds()))
        {
            glm::dvec3 direction = player.position - mob.body.position;
            direction.y = 0.0;
            const double length = glm::length(direction);
            impulse = (length > 1e-6 ? direction / length : glm::dvec3(0, 0, 1)) * 10.0;
            impulse.y = 4.0;
            mob.windup = 1.4;
            return true;
        }
    return false;
}

void MobSystem::step(const MobWorld &world, glm::dvec3 observer)
{
    const double dt = settings.fixedStep;
    // Snapshot neighbors so separation does not depend on integration order.
    std::array<glm::dvec3, MobSettings::capacity> positions{};
    for (size_t i = 0; i < m_mobs.size(); ++i)
        positions[i] = m_mobs[i].body.position;
    for (auto &m : m_mobs)
    {
        if (m.ram)
        {
            const glm::dvec3 delta = observer - m.body.position;
            m.targetYaw = std::atan2(delta.x, -delta.z);
            m.windup = std::max(0.0, m.windup - dt);
            m.walking = m.windup <= 0.0;
            m.timer = 1.0; // keep the ambient wander timer out of pursuit
        }
        tickMob(m, world, dt, std::span(positions.data(), m_mobs.size()), m_queries);
    }
}
void tickMob(Mob &m, const physics::VoxelCollisionWorld &world, double dt,
             std::span<const glm::dvec3> neighbors, physics::QueryStats &queries)
{
    // dt validation (review §4.9): tickMob is documented reusable, and the
    // horizontal velocity below divides by dt — a zero/non-finite step must
    // not poison the body with NaN in Release either.
    assert(std::isfinite(dt) && dt > 0.0 && "tickMob requires a positive finite step");
    if (!std::isfinite(dt) || dt <= 0.0 || !validMobState(m))
        return;
    m.previous = m.body.position;
    m.previousYaw = m.yaw;
    m.previousGait = m.gait;
    m.previousStride = m.stride;
    m.previousAge = m.age;
    m.age += dt;
    m.timer -= dt;
    if (m.timer <= 0)
    {
        m.walking = !m.walking;
        m.timer = m.walking ? 3 + 5 * random(m.randomState) : 2 + 4 * random(m.randomState);
        m.targetYaw = m.yaw + (random(m.randomState) - 0.5) * 4.5;
    }
    m.yaw += std::clamp(angle(m.targetYaw - m.yaw), -2.0 * dt, 2.0 * dt);
    glm::dvec3 direction(std::sin(m.yaw), 0, -std::cos(m.yaw));
    for (size_t i = 0; i < neighbors.size(); ++i)
    {
        auto away = m.body.position - neighbors[i];
        away.y = 0;
        double d = glm::length(away);
        if (d > 0.001 && d < 1.5)
            direction += away / d * ((1.5 - d) * 0.4);
    }
    // Neighbor separation can cancel the walk direction exactly; normalizing a
    // zero vector would poison position/velocity/voxel queries with NaN.
    const double directionSq = glm::dot(direction, direction);
    if (directionSq > 1e-12)
        direction /= std::sqrt(directionSq);
    else
        direction = glm::dvec3{std::sin(m.yaw), 0.0, -std::cos(m.yaw)};
    auto immersion = physics::immersion(world, m.body.bounds(), queries);
    bool swimming = immersion.water + immersion.lava > 0.1;
    m.shoreTimer -= dt;
    if (swimming && m.shoreTimer <= 0)
    {
        m.shoreTimer = 0.5;
        bool found = false;
        for (double range : {1.5, 3.0, 5.0})
        {
            for (int i = 0; i < 8 && !found; ++i)
            {
                double a = m.yaw + i * 0.785398163;
                auto probe = m.body;
                probe.position += glm::dvec3(std::sin(a) * range, 1.1, -std::cos(a) * range);
                if (!dry(world, probe, queries))
                    continue;
                auto hit = physics::sweep(world, probe.bounds(), {0, -2.0, 0}, queries);
                if (hit.solidGround)
                {
                    probe.position.y -= hit.time * 2;
                    if (dry(world, probe, queries))
                    {
                        m.targetYaw = a;
                        found = true;
                    }
                }
            }
            if (found)
                break;
        }
    }
    double speed = m.walking ? speciesSettings[size_t(m.species)].speed : 0;
    if (m.ram && m.walking)
        speed = 3.5;
    if (swimming)
        speed = 0.7;
    glm::dvec3 horizontal = direction * speed * dt;
    if (!swimming && m.body.grounded && speed > 0)
    {
        physics::Body probe = m.body;
        // Probe a body-width ahead for cliffs/water, not just the next tiny tick.
        probe.position += direction * (0.35 + m.body.size.x * 0.5);
        auto supportProbe = probe;
        supportProbe.size.x = supportProbe.size.z = 0.05;
        auto ground = physics::sweep(world, supportProbe.bounds(), {0, -1.05, 0}, queries);
        if (!ground.solidGround || !dry(world, probe, queries))
        {
            // Try a full-block step, checking the entire vertical and horizontal sweep.
            auto up = physics::sweep(world, m.body.bounds(), {0, 1.01, 0}, queries);
            physics::Body raised = m.body;
            raised.position.y += 1.01;
            auto forward =
                physics::sweep(world, raised.bounds(), direction * (0.35 + m.body.size.x * 0.5), queries);
            auto ahead = raised;
            ahead.position += direction * (0.35 + m.body.size.x * 0.5);
            auto down = physics::sweep(world, ahead.bounds(), {0, -1.06, 0}, queries);
            if (!up.hit && !forward.hit && down.solidGround && dry(world, ahead, queries) && down.time < 0.5)
            {
                // Approach the riser before jumping: an early hop lands before
                // reaching the block, especially for slow chickens.
                auto riser =
                    physics::sweep(world, m.body.bounds(), direction * std::max(0.08, speed * dt), queries);
                if (riser.hit && !riser.unknown)
                    m.body.velocity.y = physics::constants::jumpSpeed;
            }
            else
            {
                horizontal = {0, 0, 0};
                m.targetYaw = m.yaw + 1.2 + random(m.randomState) * 1.5;
                m.timer = std::min(m.timer, 0.6);
            }
        }
    }
    m.body.velocity.x = horizontal.x / dt;
    m.body.velocity.z = horizontal.z / dt;
    if (swimming)
    {
        auto obstacle = physics::sweep(world, m.body.bounds(), direction * 0.35, queries);
        auto raised = m.body;
        raised.position.y += 1.05;
        if (obstacle.hit && !obstacle.unknown &&
            !physics::sweep(world, m.body.bounds(), {0, 1.05, 0}, queries).hit &&
            !physics::sweep(world, raised.bounds(), direction * 0.7, queries).hit)
            m.body.velocity.y = 5.0;
    }
    if (swimming)
        m.body.velocity.y += (12.0 * (immersion.water + immersion.lava) - 3.0 - m.body.velocity.y * 4) * dt;
    else
        m.body.velocity.y =
            std::max(m.body.velocity.y - physics::constants::gravity * dt,
                     m.species == MobSpecies::Chicken ? -3.0 : -30.0);
    physics::move(world, m.body, m.body.velocity * dt, queries);
    double travelled = std::sqrt(distance2(m.body.position, m.previous));
    m.gait += travelled * 7;
    m.stride += (std::clamp(travelled / dt, 0.0, 1.0) - m.stride) * std::min(1.0, 10 * dt);
    if (speed > 0 && travelled < 0.0001 && m.body.grounded && !m.body.waitingForTerrain)
        m.timer = std::min(m.timer, 0.25);
    // Any future AI producing NaN must trip here in Debug, not leak into AABB
    // voxel queries (where floor(NaN) casts are undefined behavior).
    assert(std::isfinite(m.body.position.x) && std::isfinite(m.body.position.y) &&
           std::isfinite(m.body.position.z));
    assert(std::isfinite(m.yaw) && std::isfinite(m.targetYaw));
}

void MobSystem::update(double dt, const MobWorld &world, glm::dvec3 observer, double availableRadius,
                       bool suspended)
{
    update(dt, world, std::span(&observer, 1), availableRadius, suspended);
}

void MobSystem::update(double dt, const MobWorld &world, std::span<const glm::dvec3> observers,
                       double availableRadius, bool suspended)
{
    validateSettings(settings);
    m_queries = {};
    // Issue #476: Release builds accept invalid settings (assert-only before);
    // bail out rather than divide by zero or convert huge floats to uint64.
    if (!settingsAreValid(settings))
    {
        m_accumulator = 0;
        return;
    }
    if (suspended)
    {
        m_accumulator = 0;
        for (auto &m : m_mobs)
        {
            m.previous = m.body.position;
            m.previousYaw = m.yaw;
            m.previousGait = m.gait;
            m.previousStride = m.stride;
            m.previousAge = m.age;
        }
        return;
    }
    const double retire = std::min(settings.retireDistance, std::max(0.0, availableRadius));
    const auto outsideAll = [&](glm::dvec3 position) {
        return std::ranges::none_of(observers, [&](glm::dvec3 observer) {
            return distance2(position, observer) <= retire * retire;
        });
    };
    std::erase_if(m_mobs, [&](auto &m) {
        // Non-finite positions are retired BEFORE the floor() cast (review
        // §4.9): floor(NaN) -> ivec3 is UB in Release; upstream guards make
        // this unreachable, the corruption is contained if it ever happens.
        if (!std::isfinite(m.body.position.x) || !std::isfinite(m.body.position.y) ||
            !std::isfinite(m.body.position.z))
            return true;
        return outsideAll(m.body.position) ||
               !world.sample(glm::ivec3(glm::floor(m.body.position))).available;
    });
    std::erase_if(m_groups, [&](auto &g) {
        return outsideAll({g.center.x, 0.0, g.center.y});
    });
    dt = std::isfinite(dt) ? std::max(dt, 0.0) : 0.0;
    m_spawnTimer -= dt;
    if (m_spawnTimer <= 0 && !observers.empty())
    {
        // Keep the existing global scan budget, cycling through owner-sorted observers.
        m_nextObserver %= observers.size();
        populate(world, observers[m_nextObserver++], std::min(settings.spawnMax, retire));
        m_spawnTimer = settings.spawnInterval;
    }
    m_accumulator += dt;
    uint32_t steps = 0;
    while (m_accumulator + 1e-12 >= settings.fixedStep && steps < settings.maxSteps)
    {
        step(world, observers.empty() ? glm::dvec3(0) : observers.front());
        m_accumulator -= settings.fixedStep;
        ++steps;
    }
    if (m_accumulator >= settings.fixedStep)
    {
        // Issue #476 (review finding 1): huge finite m_accumulator /
        // fixedStep -> uint64_t is UB. clampDoubleToUint64 saturates via
        // an exact 2^64 branch (see utils.hpp).
        const uint64_t dropped = clampDoubleToUint64(m_accumulator / settings.fixedStep,
                                                     std::numeric_limits<uint64_t>::max());
        m_dropped += dropped;
        m_accumulator = std::fmod(m_accumulator, settings.fixedStep);
    }
}
void MobSystem::renderStates(std::vector<MobRenderState> &out) const
{
    out.clear();
    const double a = std::clamp(m_accumulator / settings.fixedStep, 0.0, 1.0);
    for (auto &m : m_mobs)
    {
        // Cosmetic phases sample the same previous -> current timeline as the
        // interpolated pose, so they stay smooth at render rates above the
        // fixed step instead of quantizing to it.
        const double renderAge = std::lerp(m.previousAge, m.age, a);
        out.push_back({m.species, glm::vec3(glm::mix(m.previous, m.body.position, a)),
                       float(m.previousYaw + angle(m.yaw - m.previousYaw) * a),
                       float(m.previousGait + (m.gait - m.previousGait) * a),
                       float(std::sin(renderAge * 0.7 + double(m.id % 100)) * 0.25),
                       m.body.grounded ? 0.f : float(std::sin(renderAge * 25) * 0.7 + 0.8),
                       float(m.previousStride + (m.stride - m.previousStride) * a)});
    }
}
} // namespace entities
