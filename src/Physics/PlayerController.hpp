#pragma once
#include "VoxelCollision.hpp"
#include <utils.hpp>
#include <optional>

namespace physics
{
struct PlayerSettings
{
    // Ground movement speeds (blocks/s)
    double walkSpeed{4.6}, sprintSpeed{7.2}, crouchSpeed{1.8};
    // Ground acceleration, braking, counter-strafe turn acceleration (blocks/s^2) and friction (1/s)
    double acceleration{55.0}, braking{55.0}, turnAcceleration{105.0}, groundFriction{5.0};
    // Air control (blocks/s^2), passive air drag (1/s), and sprint-jump horizontal boost (blocks/s)
    double airAcceleration{26.0}, airBrakeAcceleration{32.0}, airDrag{1.2};
    double sprintJumpBoost{1.1};
    // Asymmetric 3-zone vertical gravity (blocks/s^2) and jump/fall speeds (blocks/s)
    double gravity{31.0}, apexGravity{23.0}, fallGravity{40.0}, apexSpeedThreshold{1.6};
    double jumpSpeed{9.0}, terminalSpeed{54.0};
    // Liquid movement
    double swimSpeed{2.8}, waterGravity{4.5}, waterDrag{5.0};
    // Jump forgiveness and held-space cadence (seconds)
    double coyoteTime{0.11}, jumpBuffer{0.12}, autoJumpCooldown{0.06};
    // Body/eye heights and crouch edge-safety (blocks / seconds)
    double standingHeight{1.80}, crouchHeight{1.50};
    double eyeHeight{1.62}, crouchEyeHeight{1.28}, crouchTransitionTime{0.09};
    double edgeDropThreshold{0.6};
};
struct PlayerInput
{
    glm::dvec2 move{0}; // world X/Z, length <= 1
    bool sprint{false}, jumpPressed{false}, swimUp{false}, swimDown{false};
    bool jumpHeld{false}, crouch{false};
};
struct PhysicsMetrics
{
    QueryStats queries{};
    unsigned steps{0};
    uint64_t droppedSteps{0};
};
class PlayerController
{
public:
    static constexpr double fixedStep = 1.0 / 120.0;
    static constexpr unsigned maxSteps = 8;
    static constexpr double swimJumpDuration = 0.25;
    struct Timers
    {
        double bufferedJump{}, coyote{}, swimJump{}, autoJumpCooldown{};
    };
    Body body{};
    PlayerSettings settings{};
    PhysicsMetrics metrics{};
    Immersion submerged{};
    bool crouching{false};

    void reset(glm::dvec3 feet)
    {
        body.position = previous = feet;
        body.velocity = glm::dvec3(0);
        body.size.y = settings.standingHeight;
        body.grounded = body.waitingForTerrain = false;
        crouching = false;
        eyeOffset = previousEyeOffset = settings.eyeHeight;
        suspend();
        submerged = {};
    }
    Timers timers() const { return {bufferedJump, coyote, swimJump, autoJumpCooldown}; }
    // The wire carries no eye height. A caller that remembers the height it
    // had at this tick passes it, so a restore does not skip the transition.
    void restoreTick(const Body &state, Timers timers, bool isCrouching = false,
                     std::optional<double> eyeHeight = std::nullopt)
    {
        reset(state.position);
        body = state;
        crouching = isCrouching;
        body.size.y = crouching ? settings.crouchHeight : settings.standingHeight;
        eyeOffset = previousEyeOffset =
            eyeHeight.value_or(crouching ? settings.crouchEyeHeight : settings.eyeHeight);
        bufferedJump = timers.bufferedJump;
        coyote = timers.coyote;
        swimJump = timers.swimJump;
        autoJumpCooldown = timers.autoJumpCooldown;
    }
    // Pause/focus transitions must never replay accumulated time or input.
    void suspend()
    {
        accumulator = bufferedJump = coyote = swimJump = autoJumpCooldown = 0;
        previous = body.position;
        previousEyeOffset = eyeOffset;
        metrics.steps = 0;
        metrics.queries = {};
    }
    void clearInput() { bufferedJump = 0; }
    double currentEyeHeight() const { return eyeOffset; }
    double renderEyeHeight() const
    {
        return glm::mix(previousEyeOffset, eyeOffset, accumulator / fixedStep);
    }
    glm::dvec3 eye() const { return body.position + glm::dvec3(0, eyeOffset, 0); }
    glm::dvec3 previousFeet() const { return previous; }
    glm::dvec3 renderEye() const
    {
        return glm::mix(previous, body.position, accumulator / fixedStep) +
               glm::dvec3(0, renderEyeHeight(), 0);
    }
    void advance(double dt, const PlayerInput &input, const VoxelCollisionWorld &world)
    {
        advanceWithPolicy(dt, input, world, [] {});
    }
    // A solo ruleset can derive motion modifiers from support at each
    // executed physics tick, not once per render frame (or dropped step).
    template <class BeforeTick>
    void advanceWithPolicy(double dt, const PlayerInput &input, const VoxelCollisionWorld &world,
                           BeforeTick beforeTick)
    {
        metrics.steps = 0;
        metrics.queries = {};
        if (!std::isfinite(dt) || dt < 0) return;
        if (input.jumpPressed) bufferedJump = settings.jumpBuffer;
        // No unbounded integer conversion even after a suspended process.
        accumulator += std::min(dt, 60.0);
        while (accumulator + 1e-12 >= fixedStep && metrics.steps < maxSteps)
        {
            beforeTick();
            previous = body.position;
            previousEyeOffset = eyeOffset;
            tick(input, world);
            accumulator = std::max(0.0, accumulator - fixedStep);
            ++metrics.steps;
        }
        if (accumulator + 1e-12 >= fixedStep)
        {
            // Issue #476 (review finding 1): the double->uint64_t conversion
            // is UB for huge finite values. clampDoubleToUint64 saturates
            // via an exact 2^64 branch (see utils.hpp).
            const uint64_t dropped = clampDoubleToUint64((accumulator + 1e-12) / fixedStep,
                                                         std::numeric_limits<uint64_t>::max());
            metrics.droppedSteps += dropped;
            accumulator = std::max(0.0, accumulator - dropped * fixedStep);
        }
    }
private:
    glm::dvec3 previous{};
    double accumulator{0}, bufferedJump{0}, coyote{0}, swimJump{0}, autoJumpCooldown{0};
    double eyeOffset{1.62}, previousEyeOffset{1.62};

    bool hasEdgeSupport(const VoxelCollisionWorld &world, glm::dvec2 offsetXZ, double inset = 0.0)
    {
        Aabb shifted = body.bounds();
        shifted.min.x += offsetXZ.x + inset;
        shifted.max.x += offsetXZ.x - inset;
        shifted.min.z += offsetXZ.y + inset;
        shifted.max.z += offsetXZ.y - inset;
        if (shifted.min.x >= shifted.max.x || shifted.min.z >= shifted.max.z)
            return false;
        const Hit hit = sweep(world, shifted, {0.0, -settings.edgeDropThreshold, 0.0}, metrics.queries);
        return hit.hit && hit.solidGround;
    }

    double clampAxisToEdge(const VoxelCollisionWorld &world, glm::dvec2 baseOffset, glm::dvec2 stepOffset, double inset)
    {
        double lo = 0.0, hi = 1.0;
        for (int i = 0; i < 6; ++i)
        {
            const double mid = 0.5 * (lo + hi);
            if (hasEdgeSupport(world, baseOffset + stepOffset * mid, inset))
                lo = mid;
            else
                hi = mid;
        }
        return lo;
    }

    void clampCrouchEdge(const VoxelCollisionWorld &world, glm::dvec3 &delta)
    {
        // Only clamp while supported; if the floor disappeared beneath the player, let gravity act.
        if (!hasEdgeSupport(world, {0.0, 0.0}, 0.0))
            return;
        // Keep a small 2*skin support margin on stepped probes so FP rounding or wall skin
        // pushback cannot nudge a crouched player off a razor-thin edge whisker.
        constexpr double kEdgeInset = 2.0 * skin;
        if (delta.x != 0.0 && !hasEdgeSupport(world, {delta.x, 0.0}, kEdgeInset))
        {
            delta.x *= clampAxisToEdge(world, {0.0, 0.0}, {delta.x, 0.0}, kEdgeInset);
            body.velocity.x = 0.0;
        }
        if (delta.z != 0.0 && !hasEdgeSupport(world, {delta.x, delta.z}, kEdgeInset))
        {
            delta.z *= clampAxisToEdge(world, {delta.x, 0.0}, {0.0, delta.z}, kEdgeInset);
            body.velocity.z = 0.0;
        }
        if ((delta.x != 0.0 || delta.z != 0.0) && !hasEdgeSupport(world, {delta.x, delta.z}, kEdgeInset))
        {
            const double t = clampAxisToEdge(world, {0.0, 0.0}, {delta.x, delta.z}, kEdgeInset);
            delta.x *= t;
            delta.z *= t;
            body.velocity.x = 0.0;
            body.velocity.z = 0.0;
        }
    }

    double verticalGravity(double vy) const
    {
        const double threshold = std::max(settings.apexSpeedThreshold, 1e-6);
        const double t = std::clamp(std::abs(vy) / threshold, 0.0, 1.0);
        const double smooth = t * t * (3.0 - 2.0 * t);
        const double outer = vy >= 0.0 ? settings.gravity : settings.fallGravity;
        return glm::mix(settings.apexGravity, outer, smooth);
    }

    void tick(const PlayerInput &input, const VoxelCollisionWorld &world)
    {
        body.waitingForTerrain = false;
        if (!recover(world, body, metrics.queries))
        {
            body.grounded = false;
            bufferedJump = coyote = autoJumpCooldown = 0;
            previous = body.position;
            previousEyeOffset = eyeOffset;
            return;
        }
        // Revalidate support each tick: deleting a floor must not leave a stale
        // grounded flag, but still permits the intentional coyote interval.
        const Hit support = sweep(world, body.bounds(), {0, -skin * 2, 0}, metrics.queries);
        body.grounded = body.velocity.y <= 0 && support.hit && support.solidGround;
        coyote = body.grounded ? settings.coyoteTime : std::max(0.0, coyote - fixedStep);
        autoJumpCooldown = body.grounded ? std::max(0.0, autoJumpCooldown - fixedStep)
                                         : settings.autoJumpCooldown;
        submerged = immersion(world, body.bounds(), metrics.queries);
        const double wet = std::clamp(submerged.water + submerged.lava, 0.0, 1.0);

        // Crouch state and stand-up clearance check.
        // Measure the liquid limit on the standing body: a crouched body has a
        // larger immersed fraction, so its own value would undo the crouch and
        // flip the stance every tick at the edge of shallow water.
        double standingWet = wet;
        if (input.crouch && crouching && wet > 0.0)
        {
            Body standing = body;
            standing.size.y = settings.standingHeight;
            const Immersion upright = immersion(world, standing.bounds(), metrics.queries);
            standingWet = upright.water + upright.lava;
        }
        const bool wantsCrouch = input.crouch && standingWet < 0.5;
        if (wantsCrouch)
        {
            crouching = true;
            body.size.y = settings.crouchHeight;
        }
        else if (crouching)
        {
            Body standing = body;
            standing.size.y = settings.standingHeight;
            if (clear(world, standing.bounds(), metrics.queries))
            {
                crouching = false;
                body.size.y = settings.standingHeight;
            }
        }
        const double targetEye = crouching ? settings.crouchEyeHeight : settings.eyeHeight;
        const double eyeRate = std::abs(settings.eyeHeight - settings.crouchEyeHeight) /
                               std::max(settings.crouchTransitionTime, fixedStep);
        eyeOffset += std::clamp(targetEye - eyeOffset, -eyeRate * fixedStep, eyeRate * fixedStep);

        const double liquidSpeed = settings.swimSpeed * (submerged.lava > 0 ? 0.5 : 1.0);
        glm::dvec2 direction = input.move;
        double len = glm::length(direction);
        if (len > 1.0)
        {
            direction /= len;
            len = 1.0; // later divisions by len must keep a unit direction
        }
        const bool effectiveSprint = input.sprint && !crouching;
        const double drySpeed = crouching ? settings.crouchSpeed
                                          : (effectiveSprint ? settings.sprintSpeed : settings.walkSpeed);
        const double maxSpeed = glm::mix(drySpeed, liquidSpeed, wet);
        const glm::dvec2 target = direction * maxSpeed;
        glm::dvec2 horizontal(body.velocity.x, body.velocity.z);

        if (wet > 0.0)
        {
            const glm::dvec2 difference = target - horizontal;
            const double distance = glm::length(difference);
            const double baseAccel = body.grounded ? (len > 0.0 ? settings.acceleration : settings.braking)
                                                   : settings.airAcceleration;
            const double acceleration = glm::mix(baseAccel, settings.acceleration, wet);
            if (distance > 0.0)
                horizontal += difference * std::min(1.0, acceleration * fixedStep / distance);
        }
        else if (body.grounded)
        {
            if (len <= 1e-6)
            {
                horizontal *= std::exp(-settings.groundFriction * fixedStep);
                const double speed = glm::length(horizontal);
                if (speed > 0.0)
                    horizontal *= std::max(0.0, 1.0 - settings.braking * fixedStep / speed);
            }
            else
            {
                const double speed = glm::length(horizontal);
                double acceleration = settings.acceleration;
                if (speed > 1e-6)
                {
                    const double align = glm::dot(horizontal / speed, direction / len);
                    const double turnWeight = std::clamp(-align, 0.0, 1.0);
                    acceleration = glm::mix(settings.acceleration, settings.turnAcceleration, turnWeight);
                }
                const glm::dvec2 difference = target - horizontal;
                const double distance = glm::length(difference);
                if (distance > 0.0)
                    horizontal += difference * std::min(1.0, acceleration * fixedStep / distance);
            }
        }
        else
        {
            if (len <= 1e-6)
            {
                horizontal *= std::exp(-settings.airDrag * fixedStep);
            }
            else
            {
                const glm::dvec2 inputDir = direction / len;
                const double desiredSpeed = maxSpeed * len;
                const double alongSpeed = glm::dot(horizontal, inputDir);
                if (alongSpeed > desiredSpeed)
                {
                    const glm::dvec2 along = inputDir * alongSpeed;
                    const glm::dvec2 perp = horizontal - along;
                    const double dampedAlong =
                        std::max(desiredSpeed, alongSpeed * std::exp(-settings.airDrag * fixedStep));
                    const double perpLen = glm::length(perp);
                    glm::dvec2 newPerp = perp;
                    if (perpLen > 0.0)
                        newPerp -= perp * std::min(1.0, settings.airAcceleration * fixedStep / perpLen);
                    horizontal = inputDir * dampedAlong + newPerp;
                }
                else
                {
                    const double speed = glm::length(horizontal);
                    double acceleration = settings.airAcceleration;
                    if (speed > 1e-6)
                    {
                        const double align = glm::dot(horizontal / speed, inputDir);
                        const double brakeWeight = std::clamp(-align, 0.0, 1.0);
                        acceleration = glm::mix(settings.airAcceleration, settings.airBrakeAcceleration, brakeWeight);
                    }
                    const glm::dvec2 difference = target - horizontal;
                    const double distance = glm::length(difference);
                    if (distance > 0.0)
                        horizontal += difference * std::min(1.0, acceleration * fixedStep / distance);
                }
            }
        }
        body.velocity.x = horizontal.x;
        body.velocity.z = horizontal.y;

        swimJump = std::max(0.0, swimJump - fixedStep);
        // Upward swimming settles with roughly 80% of the body immersed.
        // The surface-jump band must include that equilibrium, not require
        // a body already lifted unnaturally far out of the water.
        const bool surfaceJump = submerged.water > 0.0 && wet < 0.9;
        const bool bufferedGroundJump = bufferedJump > 0.0 && coyote > 0.0;
        const bool heldGroundJump = input.jumpHeld && body.grounded && wet == 0.0 && autoJumpCooldown <= 0.0;
        const bool bufferedSurfaceJump = bufferedJump > 0.0 && surfaceJump;
        if (bufferedGroundJump || heldGroundJump || bufferedSurfaceJump)
        {
            body.velocity.y = settings.jumpSpeed;
            body.grounded = false;
            const bool groundJump = bufferedGroundJump || heldGroundJump;
            coyote = bufferedJump = 0.0;
            if (groundJump)
            {
                autoJumpCooldown = settings.autoJumpCooldown;
                if (effectiveSprint && len > 1e-6 && wet == 0.0)
                {
                    const glm::dvec2 inputDir = direction / len;
                    const double maxSprintJumpSpeed = settings.sprintSpeed + settings.sprintJumpBoost;
                    glm::dvec2 h(body.velocity.x, body.velocity.z);
                    const double currentAlong = glm::dot(h, inputDir);
                    const double boost =
                        std::clamp(maxSprintJumpSpeed - currentAlong, 0.0, settings.sprintJumpBoost);
                    h += inputDir * boost;
                    body.velocity.x = h.x;
                    body.velocity.z = h.y;
                }
            }
            // Also when the jump starts from the bottom of shallow water.
            if (surfaceJump)
            {
                swimJump = swimJumpDuration;
            }
        }
        else
        {
            bufferedJump = std::max(0.0, bufferedJump - fixedStep);
        }

        const double dryGravity = verticalGravity(body.velocity.y);
        body.velocity.y -= glm::mix(dryGravity, settings.waterGravity, wet) * fixedStep;
        if (wet > 0.0 && swimJump <= 0.0)
        {
            const double verticalTarget = (int(input.swimUp) - int(input.swimDown)) * liquidSpeed;
            body.velocity.y = glm::mix(body.velocity.y, verticalTarget,
                1.0 - std::exp(-settings.waterDrag * wet * fixedStep));
        }
        body.velocity.y = std::max(body.velocity.y, -settings.terminalSpeed);

        glm::dvec3 delta = body.velocity * fixedStep;
        if (crouching && body.grounded && wet == 0.0 && (delta.x != 0.0 || delta.z != 0.0))
            clampCrouchEdge(world, delta);

        const auto recovered = body.position;
        // body was already recovered at the top of tick() (issue #504).
        moveRecovered(world, body, delta, metrics.queries);
        // Recovery is a discontinuity, not a path through solid geometry.
        if (recovered != previous) previous = body.position;
    }
};
} // namespace physics
