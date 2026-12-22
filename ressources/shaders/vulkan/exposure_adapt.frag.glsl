#version 450

// Exposure adaptation, final metering stage (issue #140). Averages the 4x4
// log-luminance texture with an exact 16-texel texelFetch (no filtering
// involved), derives the target exposure (middle grey + EV compensation,
// clamped to [minEv, maxEv] EV) and moves the shared adaptation history
// toward it with a frame-rate independent exponential
// (alpha = 1 - exp(-speed * dt)).
//
// Asymmetric speeds: the eye stops down fast when the scene brightens and
// dilates slower when it darkens. dt <= 0 leaves the exposure strictly
// unchanged (paused frames), and the exact-settle rule fires only when the
// adapted value is already within 1e-4 EV of the target - never on step
// size, so tiny steps can never snap the exposure to the target.
//
// When useSeed is set (mode change, startup) the history restarts from the
// current manual exposure instead of the stale value, so re-engaging auto
// mode has no hidden jump.
//
// Binding 1 is the ONE shared adaptation history (the temporal state is a
// single logical value; ordering across frames-in-flight is provided by a
// barrier plus same-queue in-order execution). Binding 2 is this frame
// slot's CPU-visible snapshot for the debug UI, read after the slot fence
// has been waited. Formulas are mirrored (and unit-tested) in
// Renderer/AutoExposure.hpp.

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D srcTexture; // 4x4 log-lum chain
layout(set = 0, binding = 1) buffer ExposureHistory
{
    float adaptedExposure; // linear exposure multiplier (composite input)
    float targetExposure;  // clamped target exposure this frame (debug)
    float meteredLogLum;   // log2 of clipped geometric-mean luminance (debug)
    uint clampState;       // 0 in range, 1 min clamp, 2 max clamp (debug)
} history;
layout(set = 0, binding = 2) buffer ExposureSnapshot
{
    float adaptedExposure;
    float targetExposure;
    float meteredLogLum;
    uint clampState;
} snapshot;

layout(push_constant) uniform PC
{
    vec4 p0; // x=dt (s, clamped CPU-side), y=speedUp, z=speedDown, w=useSeed
    vec4 p1; // x=seedExposure, y=target pre-tonemap luminance, z=compensationEv, w=minEv
    vec4 p2; // x=maxEv, y=probeOnly (1.0 leaves persistent history untouched), zw unused
} pc;

const float kMinMeteredLogLum = -8.0; // autoexposure::kMinMeteredLogLum
const float kMinLuminanceEps = 1e-4;  // autoexposure::kMinLuminanceEps

bool isFiniteFloat(float v)
{
    return !isnan(v) && !isinf(v);
}

void main()
{
    const bool isProbe = pc.p2.y > 0.5;

    // Sanitize existing history before use so prior corruption cannot linger.
    float prevHistoryExp = history.adaptedExposure;
    float safeSeedExp = isFiniteFloat(pc.p1.x) ? max(pc.p1.x, kMinLuminanceEps) : 1.0;
    if (!isFiniteFloat(prevHistoryExp) || prevHistoryExp < kMinLuminanceEps)
        prevHistoryExp = safeSeedExp;

    // Exact average of valid finite texels from the 4x4 log-luminance texture.
    float sum = 0.0;
    float validCount = 0.0;
    for (int y = 0; y < 4; ++y)
    {
        for (int x = 0; x < 4; ++x)
        {
            // m_lum[*] is R32F: invalid blocks carry an out-of-range sentinel in .r.
            vec4 tex = texelFetch(srcTexture, ivec2(x, y), 0);
            if (isFiniteFloat(tex.r) && tex.r >= (kMinMeteredLogLum - 1.0))
            {
                sum += tex.r;
                validCount += 1.0;
            }
        }
    }

    float curLogEv = (!isProbe && pc.p0.w > 0.5)
                         ? log2(safeSeedExp) // re-engage from manual exposure
                         : log2(prevHistoryExp);

    bool meterValid = validCount > 0.0 && isFiniteFloat(sum);
    float meteredLogLum = meterValid ? (sum / validCount) : history.meteredLogLum;
    if (!isFiniteFloat(meteredLogLum))
        meteredLogLum = 0.0;

    float targetLogEv = curLogEv;
    uint clampState = history.clampState;
    if (meterValid)
    {
        float rawTarget = log2(max(pc.p1.y, kMinLuminanceEps)) - meteredLogLum + pc.p1.z;
        if (isFiniteFloat(rawTarget))
        {
            clampState = 0;
            if (rawTarget <= pc.p1.w)
                clampState = 1;
            else if (rawTarget >= pc.p2.x)
                clampState = 2;
            targetLogEv = clamp(rawTarget, pc.p1.w, pc.p2.x);
        }
        else
        {
            meterValid = false;
        }
    }

    float newLogEv = curLogEv;
    if (!isProbe && meterValid && pc.p0.x > 0.0) // dt <= 0 or invalid meter: leave adapted exposure unchanged
    {
        float speed = targetLogEv < curLogEv ? pc.p0.y : pc.p0.z;
        float alpha = 1.0 - exp(-speed * pc.p0.x);
        newLogEv = mix(curLogEv, targetLogEv, alpha);
        if (abs(targetLogEv - newLogEv) < 1e-4)
            newLogEv = targetLogEv; // arrived: settle exactly, no micro-drift
    }

    float finalAdapted = isFiniteFloat(newLogEv) ? exp2(newLogEv) : prevHistoryExp;
    float finalTarget = isFiniteFloat(targetLogEv) ? exp2(targetLogEv) : finalAdapted;

    if (!isProbe)
    {
        history.adaptedExposure = finalAdapted;
        history.targetExposure = finalTarget;
        history.meteredLogLum = meteredLogLum;
        history.clampState = clampState;
    }
    snapshot.adaptedExposure = finalAdapted;
    snapshot.targetExposure = finalTarget;
    snapshot.meteredLogLum = meteredLogLum;
    snapshot.clampState = clampState;

    outColor = vec4(finalAdapted, finalTarget, meteredLogLum, 1.0);
}
