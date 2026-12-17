#pragma once

// The High Trail: opt-in solo rules. All durable results are regular stacks,
// item entities or block edits. No new item ordinal, save file or wire field.
#include <Items/Inventory.hpp>
#include <Entities/MobTypes.hpp>
#include <array>
#include <cstdint>
#include <optional>

namespace sim::trail
{
enum class Recipe : uint8_t { Brick, Call, Spring, Planks, Road, Wing, Count };
enum class Material : uint8_t { None, Earth, Brick, Reed, Log, Rock, Sand };
struct Cost
{
    Material material{};
    uint16_t count{};
};
struct Pattern
{
    Cost first, second;
    items::ItemStack product; // empty = a call, not an item
};

inline constexpr std::array<Pattern, size_t(Recipe::Count)> book{{
    {{Material::Earth, 2}, {}, {items::ItemId::Bricks, 1}},
    {{Material::Brick, 1}, {}, {}},
    {{Material::Reed, 2}, {Material::Brick, 1}, {items::ItemId::BambooBlock, 1}},
    {{Material::Log, 1}, {}, {items::ItemId::OakPlanks, 4}},
    {{Material::Rock, 2}, {}, {items::ItemId::StoneBricks, 2}},
    {{Material::Reed, 1}, {Material::Sand, 1}, {items::ItemId::Glass, 1}},
}};

enum class Result : uint8_t
{
    None, Inactive, Missing, Full, Crafted, AimGround, NoRoom, AlreadyCalled, Called,
    Miss, TooFar, Recovering, Hit, Loot, RamLoot, Mining, Placed, Blocked, Knocked, Launch, Landed
};
enum class Action : uint8_t { Next, Make, Primary, Place };

struct State
{
    bool enabled{};
    Recipe page{};
    Result notice{};
    double noticeTime{}, cooldown{};
    std::optional<glm::dvec2> takeoff{};
    double best{}, last{};
    uint32_t motionReset{};
    bool onPad{}, onRoad{}, gliding{};

    Result notify(Result result)
    {
        notice = result;
        noticeTime = 1.8;
        return result;
    }
};

struct Focus
{
    entities::EntityId actor{}; // incarnation id, not a procedural group id
    entities::MobSpecies species{};
    uint8_t health{};
    bool ram{}, windingUp{}, inReach{};
    glm::ivec3 cell{}, adjacent{};
    bool terrain{}, hasFace{};
};

unsigned available(const items::Inventory &bag, Material material);
// Stage all withdrawals and output on a copy. Success on Call only reserves
// the cost: the simulation still has to find a valid spawn before committing.
Result prepare(items::Inventory &staged, Recipe page);
} // namespace sim::trail
