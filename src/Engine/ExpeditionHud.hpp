#pragma once

#include <Engine/PlayerHud.hpp>
#include <Sim/Expedition.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace gameui
{
// Host-owned text outlives the copied HudView. Reuse the native scrims,
// clipping, reticle priority, font scaling and inventory instead of ImGui.
struct TrailText
{
    char title[80]{}, card[128]{}, detail[96]{};

    void present(HudView &hud, const sim::trail::State &state, const items::Inventory &bag,
                 const sim::trail::Focus &focus)
    {
        using namespace sim::trail;
        const auto page = size_t(state.page);
        if (page >= book.size())
            return;
        const auto pattern = book[page];
        const unsigned a = available(bag, pattern.first.material);
        const unsigned b = available(bag, pattern.second.material);
        const bool funded = a >= pattern.first.count && b >= pattern.second.count;
        const double record = std::floor(state.best * 10.0) / 10.0;
        std::snprintf(title, sizeof(title), "High Trail  |  %s %.1f m  |  %zu/%zu",
                      state.best >= 8.0 ? "Cleared!" : "Best", record, page + 1, book.size());
        hud.status = title;
        hud.statusKind = funded ? style::Status::Ok : style::Status::Info;
        switch (state.page)
        {
        case Recipe::Brick:
            std::snprintf(card, sizeof(card), "Bricks x1  |  Earth %u/2 (dirt, gravel, sand or cobble). Hold for double damage.", a);
            break;
        case Recipe::Call:
            std::snprintf(card, sizeof(card), "Call a ram  |  Bricks %u/1. Aim at open ground 2-7 m away. Dodge its charge!", a);
            break;
        case Recipe::Spring:
            std::snprintf(card, sizeof(card), "Bamboo Block x1  |  Stalks %u/2 + Bricks %u/1. Jump from it. Land 8 m away!", a, b);
            break;
        case Recipe::Planks:
            std::snprintf(card, sizeof(card), "Oak Planks x4  |  Any log %u/1. Build a bridge or a landing deck.", a);
            break;
        case Recipe::Road:
            std::snprintf(card, sizeof(card), "Stone Bricks x2  |  Cobblestone %u/2. Sprint on them with Shift.", a);
            break;
        case Recipe::Wing:
            std::snprintf(card, sizeof(card), "Glass x1  |  Stalks %u/1 + Sand %u/1. Hold glass and Space to glide.", a, b);
            break;
        case Recipe::Count: return;
        }
        hud.activity = card;
        hud.actionHint = "R recipe  |  F make  |  LMB hit/mine  |  RMB build";
        hud.recovery = feedback(state.notice);
        if (state.notice == Result::Landed)
        {
            std::snprintf(detail, sizeof(detail), "Landing: %.1f m  |  %s",
                          std::floor(state.last * 10.0) / 10.0, state.last >= 8.0 ? "Trail cleared!" : "Try a run-up");
            hud.recovery = detail;
        }
        else if (focus.actor && hud.aim && (state.notice == Result::None || state.notice == Result::Hit ||
                                           state.notice == Result::Recovering || state.notice == Result::Called))
        {
            constexpr const char *names[] = {"Cow", "Pig", "Sheep", "Chicken"};
            static_assert(std::size(names) == entities::kMobSpeciesCount);
            const char *label = focus.ram ? "Ram" : names[size_t(focus.species)];
            const char *tip = !focus.inReach ? "Move closer" : state.cooldown > 0 ? "Recovering" :
                              focus.windingUp ? "Winding up! LMB hit" : "LMB hit";
            std::snprintf(detail, sizeof(detail), "%s  |  %u HP  |  %s", label, unsigned(focus.health), tip);
            hud.recovery = detail;
        }
        else if (state.notice == Result::None)
        {
            if (state.gliding) hud.recovery = "Gliding  |  Release Space to dive";
            else if (state.onPad) hud.recovery = "Space to launch  |  Sprint for distance";
            else if (state.onRoad) hud.recovery = "Fast road  |  Hold Shift to sprint";
            else if (state.page == Recipe::Spring) hud.recovery = "Get stalks from wildlife or wild bamboo";
            else if (state.page == Recipe::Brick) hud.recovery = "Make 2 bricks: call a ram and keep one";
            else hud.recovery = "1-9 / wheel select  |  E inventory  |  Q drop";
        }
    }

    static const char *feedback(sim::trail::Result notice)
    {
        using enum sim::trail::Result;
        switch (notice)
        {
        case None: return "";
        case Inactive: return "Enable mobs to call a ram";
        case Missing: return "Gather the missing ingredients first";
        case Full: return "No room for output or loot";
        case Crafted: return "Crafted  |  Select with 1-9 or move with E";
        case AimGround: return "Aim at a clear top face, at least 2 m away";
        case NoRoom: return "No room for a ram  |  Try flat open ground";
        case AlreadyCalled: return "A ram is already nearby";
        case Called: return "Ram called! Aim and click LMB to hit";
        case Miss: return "No target";
        case TooFar: return "Get within 3.25 m to strike";
        case Recovering: return "Recovering...";
        case Hit: return "Hit!";
        case Loot: return "Bamboo Stalk x1  |  Walk over the drop";
        case RamLoot: return "Bamboo Stalk x2  |  Walk over the drop";
        case Mining: return "Mined  |  Walk over the drop";
        case Placed: return "Built";
        case Blocked: return "Check the target and your selected slot";
        case Knocked: return "Ram hit! Sidestep the next charge";
        case Launch: return "Launch! Aim for 8 m";
        case Landed: return "";
        }
        return "";
    }
};
} // namespace gameui
