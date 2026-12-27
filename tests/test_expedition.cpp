// The High Trail: same action and 120/60 Hz motion paths as the solo host,
// no Vulkan, synthetic key injection or camera. Build a high test deck on
// real terrain so biome changes cannot silently turn a positive case empty.
#include <Sim/GameSimulation.hpp>
#include <Engine/ExpeditionHud.hpp>
#include <World/WorldCollisionView.hpp>
#include "TestMain.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>

namespace
{
using namespace sim::trail;
using items::ItemId;
using Game = sim::GameSimulation;
constexpr glm::dvec3 east{1, 0, 0};
constexpr glm::dvec3 floorAhead{3, -1.621, 0};
constexpr glm::dvec3 start{5.5, 225.001, 8.5};

void run(Game &game, int ticks, physics::PlayerInput input = {})
{
    for (int i = 0; i < ticks; ++i)
    {
        constexpr double dt = physics::PlayerController::fixedStep;
        game.advancePlayer(dt, input, false);
        game.advanceMobs(dt, game.playerEye(), 16, false);
        game.advanceItems(dt, false);
        input.jumpPressed = false;
    }
}

void deck(Game &game, bool enabled = true)
{
    Game::Config cfg;
    cfg.seed = 42;
    cfg.expedition = enabled;
    const auto centre = game.initialize(cfg, {0, 90, 0});
    game.bootstrapTerrain(centre);
    game.finalizePlayerSpawn(centre);
    CHECK(!game.playerFlight(), "seed 42 starts on foot");
    for (int x = 1; x <= 27; ++x)
        for (int z = 6; z <= 10; ++z)
            CHECK(game.placeVoxel({x + 0.5f, 224.5f, z + 0.5f}, STONE).accepted, "dry test deck");
    CHECK(game.setPlayerFlight(false, start), "clear test actor");
    run(game, 4);
}

void costs()
{
    items::Inventory bag;
    bag.addStack({ItemId::Dirt, 1});
    bag.addStack({ItemId::Gravel, 1});
    CHECK(prepare(bag, Recipe::Brick) == Result::Crafted, "combine two different materials");
    CHECK(bag.totalCount(ItemId::Bricks) == 1, "one brick");
    bag.addStack({ItemId::BambooStalk, 2});
    const auto before = bag.slots();
    CHECK(prepare(bag, Recipe::Wing) == Result::Missing && before == bag.slots(), "no partial cost");
    bag.addStack({ItemId::RedSand, 1});
    CHECK(prepare(bag, Recipe::Wing) == Result::Crafted && bag.totalCount(ItemId::Glass) == 1,
          "red sand works too");
    bag.addStack({ItemId::Cobblestone, 2});
    CHECK(prepare(bag, Recipe::Road) == Result::Crafted && bag.totalCount(ItemId::StoneBricks) == 2,
          "two pavers");
    bag.clear();
    bag.addStack({ItemId::CherryLog, 2});
    bag.addStack({ItemId::OakPlanks, 63});
    bag.addStack({ItemId::Dirt, 34 * 64});
    const auto full = bag.slots();
    CHECK(prepare(bag, Recipe::Planks) == Result::Full && bag.slots() == full, "partial output rolls back");
    bag.removeCount(0, 1);
    CHECK(prepare(bag, Recipe::Planks) == Result::Crafted && bag.totalCount(ItemId::OakPlanks) == 67,
          "last log frees space for the other three planks");

    gameui::TrailText text;
    gameui::HudView hud;
    State state;
    for (size_t i = 0; i < book.size(); ++i)
    {
        state.page = Recipe(i);
        text.present(hud, state, bag, {});
        CHECK(hud.activity.find('/') != std::string_view::npos && hud.actionHint.find("F make") != std::string_view::npos,
              "each card exposes cost, availability and action");
    }
}

void loop(ThreadPool &pool)
{
    Game game(&pool);
    deck(game);
    CHECK(game.onTrail(), "solo opt-in");
    // No grants: gather four blocks with actual drops and pickup delay.
    for (const auto offset : {east, -east, glm::dvec3(0, 0, 1), glm::dvec3(0, 0, -1)})
    {
        const auto centre = start + offset + glm::dvec3(0, 0.5, 0);
        CHECK(game.placeVoxel(centre, DIRT).accepted, "earth fixture");
        WorldEditResult edit;
        CHECK(game.trailAction(Action::Primary, centre - game.playerEye(), &edit) == Result::Mining && edit.accepted,
              "mining publishes a real edit");
        CHECK(game.itemEntities().size() == 1, "drop before pickup");
        run(game, 72);
    }
    CHECK(game.inventory().totalCount(ItemId::Dirt) == 4, "four actual pickups");
    for (int i = 0; i < 2; ++i)
        CHECK(game.trailAction(Action::Make, east) == Result::Crafted, "press a brick");
    game.trailAction(Action::Next, east);
    CHECK(game.trailAction(Action::Make, east) == Result::AimGround, "no summon into air");
    CHECK(game.trailAction(Action::Make, {0, -1, 0}) == Result::AimGround, "no summon underfoot");
    CHECK(game.inventory().totalCount(ItemId::Bricks) == 2, "failed summon refunds cost");
    CHECK(game.trailAction(Action::Make, floorAhead) == Result::Called, "ring for a ram");
    CHECK(game.trailAction(Action::Make, floorAhead) == Result::AlreadyCalled, "only one ram");
    CHECK(game.inventory().totalCount(ItemId::Bricks) == 1, "exact call cost");
    if (game.mobs().mobs().empty())
        return;
    auto aim = [&] {
        return game.mobs().mobs().front().body.position + glm::dvec3(0, 0.65, 0) - game.playerEye();
    };
    CHECK(game.trailFocus(aim()).health == 5, "reticle sees the marked ram");
    CHECK(!game.trailFocus({NAN, 1, 0}).actor && !game.trailFocus({0, 0, 0}).actor, "bad aim closed");
    CHECK(game.placeVoxel({6.5f, 226.5f, 8.5f}, STONE).accepted, "occluder");
    CHECK(!game.trailFocus(aim()).actor, "solid wall before mob");
    CHECK(game.deleteVoxel({6.5f, 226.5f, 8.5f}).accepted, "remove occluder");
    CHECK(game.inventory().selectedStack().item == ItemId::Bricks,
          "calling the ram keeps the crafted brick equipped");
    CHECK(game.trailAction(Action::Primary, aim()) == Result::Hit, "brick strike");
    CHECK(game.trailFocus(aim()).health == 3, "held brick deals two");
    game.advancePlayer(1, {}, true);
    CHECK(game.trailAction(Action::Primary, aim()) == Result::Recovering, "pause cannot skip cooldown");
    run(game, 42);
    CHECK(game.trailAction(Action::Primary, aim()) == Result::Hit, "second strike");
    run(game, 42);
    WorldEditResult edit;
    CHECK(game.trailAction(Action::Primary, aim(), &edit) == Result::RamLoot && !edit.accepted,
          "finisher is not also a mining action");
    CHECK(game.mobs().mobs().empty() && game.itemEntities().size() == 1, "one death, one loot stack");
    run(game, 79, {.move = {1, 0}});
    run(game, 22);
    CHECK(game.inventory().totalCount(ItemId::BambooStalk) == 2, "walk over both reeds");
    game.trailAction(Action::Next, east);
    CHECK(game.trailAction(Action::Make, east) == Result::Crafted, "weave a pad");
    CHECK(game.inventory().totalCount(ItemId::BambooStalk) == 0 &&
          game.inventory().totalCount(ItemId::Bricks) == 0, "paid both costs");
    CHECK(game.inventory().selectedStack().item == ItemId::BambooBlock,
          "weaving equips the springboard in the real hotbar");
    const glm::dvec3 nearFloor{2, -1.621, 0};
    const auto target = game.trailFocus(nearFloor);
    CHECK(game.trailAction(Action::Place, nearFloor, &edit) == Result::Placed && edit.accepted,
          "place with the real inventory edit");
    CHECK(game.inventory().totalCount(ItemId::BambooBlock) == 0, "place consumes the pad");
    // Jump onto the pad under regular movement, then charge forward.
    run(game, 58, {.move = {1, 0}, .jumpPressed = true});
    run(game, 49);
    std::cout << "pad x=" << target.adjacent.x << " feet=" << game.playerFeet().x << "," << game.playerFeet().y << "\n";
    CHECK(game.expedition().onPad, "standing on the pad");
    run(game, 15, {.move = {1, 0}, .sprint = true});
    run(game, 190, {.move = {1, 0}, .sprint = true, .jumpPressed = true});
    std::cout << "landing=" << game.expedition().last << " best=" << game.expedition().best << "\n";
    CHECK(game.expedition().best >= 8.0 && game.playerSnapshot().grounded, "cross eight metres and land");
    CHECK(game.playerSettings().jumpSpeed == physics::PlayerSettings{}.jumpSpeed, "base settings preserved");
    CHECK(game.reload(42) && game.expedition().best == 0 && game.expedition().page == Recipe::Brick,
          "fresh run clears score and recipe");
}

void traversal(ThreadPool &pool)
{
    Game game(&pool);
    deck(game);
    for (int x = 4; x <= 19; ++x)
        CHECK(game.placeVoxel({x + 0.5f, 225.5f, 8.5f}, STONE_BRICKS).accepted, "paved road");
    game.setPlayerPosition({5.5, 226.001, 8.5});
    run(game, 4);
    run(game, 60, {.move = {1, 0}, .sprint = true});
    CHECK(game.expedition().onRoad && game.playerSnapshot().velocity.x > 10, "pavers accelerate sprint");
    game.grantItems(ItemId::Glass, 1);
    game.setPlayerPosition({5.5, 238, 8.5});
    run(game, 60, {.swimUp = true});
    CHECK(game.expedition().gliding && game.playerSnapshot().velocity.y == -3, "glass brakes descent");
    game.selectHotbarSlot(1);
    run(game, 15, {.swimUp = true});
    CHECK(!game.expedition().gliding && game.playerSnapshot().velocity.y < -5, "unequipping ends glide");
    CHECK(game.playerSettings().terminalSpeed == physics::PlayerSettings{}.terminalSpeed, "glider leaves no persistent physics override");
}

void checkpoint(ThreadPool &pool)
{
    namespace fs = std::filesystem;
    Game::Config cfg;
    cfg.seed = 42;
    cfg.expedition = true;
    cfg.worldName = "trail";
    cfg.savesRoot = fs::temp_directory_path() /
        ("ftv-trail-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!fs::create_directory(cfg.savesRoot))
    {
        CHECK(false, "isolated temporary save");
        return;
    }
    {
        Game game(&pool);
        const auto centre = game.initialize(cfg, {0, 90, 0});
        game.bootstrapTerrain(centre);
        game.finalizePlayerSpawn(centre);
        game.grantItems(ItemId::Dirt, 4);
        for (int i = 0; i < 2; ++i)
            CHECK(game.trailAction(Action::Make, east) == Result::Crafted, "craft before checkpoint");
        game.trailAction(Action::Next, east);
        game.trailAction(Action::Next, east);
        game.grantItems(ItemId::BambooStalk, 2);
        CHECK(game.trailAction(Action::Make, east) == Result::Crafted, "make a real pad");
        CHECK(game.inventory().selectedStack().item == ItemId::BambooBlock, "equip crafted pad on bar");
        CHECK(game.placeSelectedBlock({6, 224, 8}) == sim::PlaceResult::Ok, "place before save");
        CHECK(game.savePlayerState(0, 0), "checkpoint");
        game.shutdown();
    }
    {
        Game game(&pool);
        const auto centre = game.initialize(cfg, {0, 90, 0});
        game.bootstrapTerrain(centre);
        CHECK(game.finalizePlayerSpawn(centre).restored, "resume");
        CHECK(game.inventory().totalCount(ItemId::Bricks) == 1, "crafted brick survives");
        TextureType tile = AIR;
        WorldCollisionView(*game.world()).sampleWithType({6, 224, 8}, &tile);
        CHECK(tile == BAMBOO_BLOCK && game.inventory().totalCount(ItemId::BambooBlock) == 0,
              "pad in world only, no duplicate");
        CHECK(game.expedition().page == Recipe::Brick && game.expedition().notice == Result::None,
              "field notebook resets");
        game.shutdown();
    }
    fs::remove_all(cfg.savesRoot);
}

void isolation(ThreadPool &pool)
{
    Game game(&pool);
    deck(game, false);
    game.grantItems(ItemId::Dirt, 4);
    CHECK(game.trailAction(Action::Make, east) == Result::Inactive &&
          game.inventory().totalCount(ItemId::Dirt) == 4, "ordinary game cannot craft");
    CHECK(game.placeVoxel({7.5f, 225.5f, 8.5f}, BAMBOO_BLOCK).accepted, "normal bamboo");
    game.setPlayerPosition({7.5, 226.001, 8.5});
    run(game, 5);
    run(game, 1, {.jumpPressed = true});
    CHECK(game.playerSnapshot().velocity.y > 8.0 &&
          game.playerSnapshot().velocity.y < physics::PlayerSettings{}.jumpSpeed,
          "ordinary jump even on bamboo");
    deck(game);
    game.grantItems(ItemId::Bricks, 1);
    game.trailAction(Action::Next, east);
    CHECK(game.trailAction(Action::Make, {5, -1.621, 0}) == Result::Called, "distant ram");
    CHECK(game.trailAction(Action::Primary, {5, -1, 0}) == Result::TooFar, "no long-range punch");
    run(game, 480);
    CHECK(game.playerFeet().x < start.x - 0.5, "ignored ram pushes the player back");
    game.setPlayerFlight(true, start);
    CHECK(game.trailAction(Action::Primary, floorAhead) == Result::Inactive, "creative isolated");
}
} // namespace

int main()
{
    ThreadPool pool(2);
    costs();
    loop(pool);
    isolation(pool);
    traversal(pool);
    checkpoint(pool);
    std::cout << testmain::checks << " checks, " << testmain::fails << " failures\n";
    return testmain::exitCode();
}
