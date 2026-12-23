#version 450
#extension GL_GOOGLE_include_directive : require
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

#include "post_look.inc.glsl"
#include "frame_ubo.inc.glsl"
#include "depth.inc.glsl"
#include "output_dither.inc.glsl"
#include "water_optics.inc.glsl"
#include "atmosphere_fog.inc.glsl"
#include "cloud_volume.inc.glsl"

// Set 0 = FrameUBO (view/projection, camera position, sun/moon, day cycle),
// bound for the camera-underwater medium transport (issue #144).
// Set 1 = composite sources; binding 5 is the live scene depth used by that
// transport, binding 6 the auto-exposure history (issue #140).
layout(set = 1, binding = 0) uniform sampler2D hdrBuffer;
layout(set = 1, binding = 1) uniform sampler2D bloomBuffer;
layout(set = 1, binding = 2) uniform sampler2D godRaysBuffer;
layout(set = 1, binding = 7) uniform sampler2D diffuseBuffer;
layout(set = 1, binding = 3) uniform sampler2D ssaoBuffer;     // FINAL upsampled AO (full-res R8, linear)
layout(set = 1, binding = 4) uniform sampler2D ssaoRawBuffer;  // RAW half-res SSAO RGBA (linear: r = raw AO, gb = encoded normal)
layout(set = 1, binding = 5) uniform sampler2D sceneDepthBuffer; // full-res D32 (nearest)

// Auto-exposure state (issue #140), written by exposure_adapt.frag into the
// single shared history buffer. Must match autoexposure::ExposureGpuState.
layout(set = 1, binding = 6) readonly buffer ExposureState
{
    float adaptedExposure; // linear exposure multiplier
    float targetExposure;  // clamped target exposure this frame (debug)
    float meteredLogLum;   // log2 of clipped geometric-mean luminance (debug)
    uint clampState;       // 0 in range, 1 min clamp, 2 max clamp (debug)
} uExposure;

layout(push_constant) uniform PC {
    vec4 p0; // x=manualExposure, y=bloomIntensity, z=gamma, w=toneMapper
    vec4 p1; // x=bloomOn, y=unused (FXAA moved to its own pass, issue #143), z=godRaysOn, w=postSaturation
    vec4 p2; // xy=texelSize, z=postContrast, w=ssaoOn
    vec4 p3; // x=ssaoIntensity, y=underwater, z=underwaterStrength, w=time
    vec4 p4; // x=filmGrain, y=vignette, z=encodeSrgb, w=ssaoDebugView (0=Off 1=FinalAO 2=RawAO 3=Normals)
    vec4 p5; // x=useAutoExposure, y=atmosphereDebug, z=finite probe, w=final 8-bit pass: dither
    vec4 p6; // x=waterSurfaceY (1e9 = unknown), y=causticTier (0=off 1=submerged 2=both sides 3=finer), zw unused (issue #144)
} pc;

// Tone mapping exposure: the GPU-adapted auto value, or the exact manual
// setting when auto exposure is disabled (deterministic path).
float resolveExposure()
{
    return pc.p5.x > 0.5 ? uExposure.adaptedExposure : pc.p0.x;
}

// Stable display-space grain. No temporal excitation at the AA threshold.
float filmNoise(vec2 uv)
{
    vec2 p = floor(uv / pc.p2.xy);
    return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

vec3 underwaterViewPos(vec2 uv, float depth)
{
    return viewPosAt(uv, viewDepth(depth, frame.projection), frame.projection);
}

// Joint bilateral upsample of the half-res indirect diffuse + vertex visibility
// payload, matching ssaoUpsample.frag.glsl's exact depth-aware shape plus the
// fp16 sign-bit surface-tag gate (+vis = diffuse, -vis = lava, 0 = sky/empty).
vec4 sampleIndirectDiffuse(vec2 uv, float surfaceTag, float zc, float distC)
{
    if (isSkyDepth(zc))
        return vec4(0.0, 0.0, 0.0, 1.0);
    ivec2 fullSize = textureSize(sceneDepthBuffer, 0);
    ivec2 halfSizeI = textureSize(diffuseBuffer, 0);
    float depthSigma = clamp(0.02 * abs(distC), 0.025, 0.15);
    float invSigma = 1.0 / depthSigma;

    vec2 halfSize = vec2(halfSizeI);
    vec2 pHalf = uv * halfSize - 0.5;
    ivec2 base = ivec2(floor(pHalf));
    vec2 f = fract(pHalf);

    vec4 acc = vec4(0.0);
    float wAcc = 0.0;
    for (int dy = 0; dy < 2; ++dy)
    {
        for (int dx = 0; dx < 2; ++dx)
        {
            ivec2 tc = clamp(base + ivec2(dx, dy), ivec2(0), halfSizeI - 1);
            vec4 dTap = texelFetch(diffuseBuffer, tc, 0);
            if (surfaceTag == kSurfaceDiffuse ? (dTap.a <= 0.0) : (dTap.a >= 0.0))
                continue;
            ivec2 pixel = halfDepthPixel(tc, fullSize);
            float td = texelFetch(sceneDepthBuffer, pixel, 0).r;
            if (isSkyDepth(td))
                continue;
            float depthDiff = abs(viewDepth(td, frame.projection) - distC);
            if (depthDiff >= 3.0 * depthSigma)
                continue;
            vec2 w2 = mix(vec2(1.0) - f, f, vec2(float(dx), float(dy)));
            float w = w2.x * w2.y * exp(-depthDiff * invSigma);
            acc += w * vec4(dTap.rgb, abs(dTap.a));
            wAcc += w;
        }
    }
    return wAcc > 1e-4 ? acc / wAcc : vec4(0.0, 0.0, 0.0, 1.0);
}

#ifdef FT_VOX_POST_FINITE_PROBE
// Diagnostic alpha survives UNORM/sRGB conversion: no attempt is made to
// infer finiteness from quantized RGB. Offscreen tests bypass FXAA (which
// deliberately writes alpha=1) and scan the exact masked pixels.
// Do not return early inside a quad: later texture() calls need derivatives.
bool invalidPost = false;
#define CHECK_POST(v) invalidPost = invalidPost || any(isnan(v)) || any(isinf(v))
void injectProbe(inout float value, int stage)
{
    if (int(pc.p5.z) == stage && all(equal(ivec2(gl_FragCoord.xy), ivec2(0))))
        value = uintBitsToFloat(stage == 2 ? 0x7f800000u : 0x7fc00000u);
}
#endif

// Shafts are half-size and store their ray length in alpha. Where the four
// samples around this pixel stop at different distances, keep those that
// match its own ray, so light cannot cross a silhouette (issue #578).
vec3 sampleShafts(vec2 uv)
{
    vec4 linearShaft = texture(godRaysBuffer, uv);
    vec4 paths = textureGather(godRaysBuffer, uv, 3);
    float nearest = min(min(paths.x, paths.y), min(paths.z, paths.w));
    float farthest = max(max(paths.x, paths.y), max(paths.z, paths.w));
    // Same surface: the linear filter also averages the 2x2 jitter.
    if (farthest - nearest < 0.5 + 0.1 * nearest)
        return linearShaft.rgb;

    float raw = texelFetch(sceneDepthBuffer, ivec2(gl_FragCoord.xy), 0).r;
    vec3 ray = normalize(viewPosAt(uv, 1.0, frame.projection));
    float limit = min(96.0, frame.cascadeSplits.z); // as in shafts.frag
    float path = isSkyDepth(raw) ? limit : min(limit, viewDepth(raw, frame.projection) / -ray.z);

    ivec2 size = textureSize(godRaysBuffer, 0);
    vec2 texel = uv * vec2(size) - 0.5;
    ivec2 base = ivec2(floor(texel));
    vec2 f = texel - vec2(base);
    vec4 similar = max(1.0 - abs(paths - path) / (0.5 + 0.25 * path), 0.0);
    // textureGather order: (0,1), (1,1), (1,0), (0,0).
    vec4 weights = similar * vec4((1.0 - f.x) * f.y, f.x * f.y, f.x * (1.0 - f.y), (1.0 - f.x) * (1.0 - f.y));
    float sum = dot(weights, vec4(1.0));
    if (sum < 0.02)
        return linearShaft.rgb;
    ivec2 last = size - 1;
    vec3 shaft = texelFetch(godRaysBuffer, clamp(base + ivec2(0, 1), ivec2(0), last), 0).rgb * weights.x
               + texelFetch(godRaysBuffer, clamp(base + ivec2(1, 1), ivec2(0), last), 0).rgb * weights.y
               + texelFetch(godRaysBuffer, clamp(base + ivec2(1, 0), ivec2(0), last), 0).rgb * weights.z
               + texelFetch(godRaysBuffer, clamp(base, ivec2(0), last), 0).rgb * weights.w;
    return shaft / sum;
}

void main()
{
    float exposure = resolveExposure();
    float bloomIntensity = pc.p0.y;
    float gamma = max(pc.p0.z, 0.001);
    int toneMapper = int(pc.p0.w + 0.5);
    bool bloomEnabled = pc.p1.x > 0.5;
    bool godRaysEnabled = pc.p1.z > 0.5;
    bool ssaoEnabled = pc.p2.w > 0.5;
    float ssaoIntensity = pc.p3.x;
    bool underwater = pc.p3.y > 0.5;
    float underwaterStrength = pc.p3.z;
    float time = pc.p3.w;
    float grainStrength = max(pc.p4.x, 0.0);
    float vignetteStrength = clamp(pc.p4.y, 0.0, 1.0);

    // SSAO debug views (Graphics panel): bypass tonemap/grade entirely —
    // intended for diagnostics only. The swapchain output-transfer contract
    // (linearToSrgb on UNORM + SRGB_NONLINEAR, pc.p4.z) still applies so
    // debug views read consistently with the rest of the composite.
    float dbg = pc.p4.w;
    bool debugView = false;
    vec3 debugOut = vec3(0.0);
    if (dbg > 0.5 && dbg < 1.5)
    {
        debugOut = vec3(texture(ssaoBuffer, vUV).r); // final upsampled AO
        debugView = true;
    }
    else if (dbg > 1.5 && dbg < 2.5)
    {
        debugOut = vec3(texture(ssaoRawBuffer, vUV).r); // raw half-res AO
        debugView = true;
    }
    else if (dbg > 2.5)
    {
        // Encoded view-space normal from the raw half-res target:
        // gb = xy, a = z (the z sign is stored, not reconstructed).
        vec4 nb = texture(ssaoRawBuffer, vUV);
        debugOut = clamp(nb.gba, 0.0, 1.0);
        debugView = true;
    }
    if (debugView)
    {
        if (pc.p4.z > 0.5)
            debugOut = linearToSrgb(debugOut);
        outColor = vec4(clamp(debugOut, 0.0, 1.0), 1.0);
        return;
    }

    // Anti-aliasing note (issue #143): the former in-composite FXAA
    // approximation (which sampled linear HDR pre-tonemap) is gone. When the
    // spatial AA toggle is on, this pass writes tone-mapped, sRGB-encoded LDR
    // into the full-res ldrColor target and fxaa.frag.glsl (FXAA 3.11) renders
    // the swapchain from it; with AA off this pass targets the swapchain
    // directly. The C++ side picks the pipeline/target and sets p4.z.
    ivec2 fragPixel = ivec2(gl_FragCoord.xy);
    vec4 surface = texelFetch(hdrBuffer, fragPixel, 0);
    vec3 hdrColor = surface.rgb;
    float surfaceTag = floor(surface.a);
    bool isOpaqueSurface = (surfaceTag == kSurfaceDiffuse || surfaceTag == kSurfaceLava);

    // Fetch center depth once and reuse across indirect-diffuse upsample,
    // aerial perspective fog, and above-cloud volume clipping.
    float rawDepth = 1.0;
    float linearDepth = 0.0;
    bool depthLoaded = false;
    if (isOpaqueSurface && (ssaoEnabled || !underwater))
    {
        rawDepth = texelFetch(sceneDepthBuffer, fragPixel, 0).r;
        linearDepth = viewDepth(rawDepth, frame.projection);
        depthLoaded = true;
    }

    if (ssaoEnabled)
    {
        // Cap intensity (matches lighting::clampSsaoIntensity)
        float ao = texture(ssaoBuffer, vUV).r;
        float intens = clamp(ssaoIntensity, 0.0, 0.85);
        ao = mix(1.0, ao, intens);
        // Safety-only clamp — the horizon-based estimator no longer needs a
        // high global floor. Must match lighting::kSsaoAoFloor (Lighting.hpp).
        ao = max(ao, 0.10);
        if (isOpaqueSurface && ao < 0.999)
        {
            vec4 diffuse = sampleIndirectDiffuse(vUV, surfaceTag, rawDepth, linearDepth);
            // The strongest visibility constraint wins on diffuse irradiance.
            // Applying both masks multiplicatively would double-darken it.
            float remaining = min(1.0, ao / max(diffuse.a, 0.001));
            hdrColor = max(vec3(0.0), hdrColor - diffuse.rgb * (1.0 - remaining));
        }
    }

    // Water already composed its column and air. Only tagged opaque
    // surfaces receive camera air here, after diffuse-only occlusion.
    float haze = 0.0;
    if (!underwater && isOpaqueSurface)
    {
        vec3 position = frame.viewPos.xyz + transpose(mat3(frame.view)) * viewPosAt(vUV, linearDepth, frame.projection);
        AtmosphereFog fog = evaluateAtmosphereFog(position, unpackSurfaceFactor(surface.a));
#ifdef FT_VOX_POST_FINITE_PROBE
        injectProbe(fog.amount, 1);
        CHECK_POST(vec4(fog.color, fog.amount));
        CHECK_POST(vec2(fog.desaturation));
#endif
        hdrColor = applyAtmosphereFog(hdrColor, fog);
        haze = fog.amount;
    }
    else if (!underwater && surfaceTag == kSurfaceWater)
        haze = unpackSurfaceFactor(surface.a); // air is already part of water radiance
    if (pc.p5.y > 0.5)
    {
        vec3 diagnostic = pc.p5.y < 1.5 ? vec3(haze) : sampleShafts(vUV) * 4.0;
#ifdef FT_VOX_POST_FINITE_PROBE
        CHECK_POST(diagnostic);
        if (invalidPost) { outColor = vec4(0.0); return; }
#endif
        outColor = vec4(pc.p4.z > 0.5 ? linearToSrgb(diagnostic) : diagnostic, 1.0);
        return;
    }

    if (bloomEnabled)
        hdrColor += texture(bloomBuffer, vUV).rgb * bloomIntensity * (1.0 - haze);
    // The depth-tested sky still owns clear pixels. For a camera in/above
    // the layer, admit cloud radiance over actual scene hits only, clipping
    // at the frontmost opaque/water depth. Ordinary below-cloud views,
    // underwater transport and the parallel overview keep their old path.
    if (!underwater && frame.viewPos.y >= cloudLayerBottom && !orthographic(frame.projection))
    {
        float raw = depthLoaded ? rawDepth : texelFetch(sceneDepthBuffer, fragPixel, 0).r;
        if (!isSkyDepth(raw))
        {
            vec3 viewHit = depthLoaded ? viewPosAt(vUV, linearDepth, frame.projection) : underwaterViewPos(vUV, raw);
            vec3 offset = transpose(mat3(frame.view)) * viewHit;
            // Do not enter the walker if a foreground peak stopped the ray
            // above the slab. The volume handles rays starting within it.
            if (min(frame.viewPos.y, frame.viewPos.y + offset.y) < cloudLayerTop)
            {
                float distanceToHit = length(viewHit);
                vec3 ray = offset / max(distanceToHit, 1e-4);
                CloudVolume clouds = traceCloudVolume(frame.viewPos.xyz, ray, distanceToHit);
                hdrColor = clouds.radiance + clouds.transmission * hdrColor;
            }
        }
    }

    if (godRaysEnabled)
#ifdef FT_VOX_POST_FINITE_PROBE
    {
        vec3 shaft = sampleShafts(vUV);
        injectProbe(shaft.r, 2);
        CHECK_POST(shaft);
        hdrColor += shaft * 0.85;
    }
#else
        hdrColor += sampleShafts(vUV) * 0.85;
#endif

    // Camera-underwater medium transport (issue #144): depth-aware
    // Beer-Lambert extinction + in-scatter + world-anchored caustics,
    // applied to linear HDR before exposure so tonemapping stays consistent.
    // Responsibilities stay separated from auto exposure (issue #140): the
    // metering pass reads the raw HDR buffer before this block, so the
    // medium never feeds back into its own exposure.
    if (underwater)
    {
        // Submersion blends the medium in over roughly the first half metre
        // below the local surface; 1e9 sentinel = unknown surface (debug
        // toggles) -> fully submerged.
        float surfaceY = pc.p6.x;
        float submersion = surfaceY > 1e8 ? 1.0
                                          : clamp((surfaceY - frame.viewPos.y) * 2.0, 0.0, 1.0);
        float s = clamp(underwaterStrength, 0.0, 1.0) * submersion;
        if (s > 0.001)
        {
            ivec2 depthSize = ivec2(vec2(textureSize(sceneDepthBuffer, 0)));
            ivec2 texel = clamp(ivec2(vUV * vec2(depthSize)), ivec2(0), depthSize - 1);
            float depth = texelFetch(sceneDepthBuffer, texel, 0).r;
            bool skyPixel = isSkyDepth(depth);
            vec3 viewPos = underwaterViewPos(vUV, depth);
            float sceneLength = max(length(viewPos), 1e-4);
            // sceneDistance locates the reconstructed geometry; waterDistance
            // is the optical path through the medium. An upward ray leaves the
            // water at the local surface plane, so its extinction path ends
            // there — true for geometry hits and for sky seen through the
            // surface (the 28 m sky cap only bounds the reconstructed point).
            float sceneDistance = skyPixel ? WATER_SKY_COLUMN : sceneLength;
            float waterDistance = sceneDistance;
            vec3 worldDir = transpose(mat3(frame.view)) * (viewPos / sceneLength);
            vec3 worldPos = frame.viewPos.xyz + worldDir * sceneDistance;
            // The water pass writes its surface into the depth buffer, so an
            // upward ray's first depth hit is the water boundary itself: the
            // extinction path ends there and such pixels are the surface
            // (sky seen through the boundary), not floor to caustic-light.
            // Detection keys on the reconstructed point sitting on the local
            // surface plane (robust to surface-scan block/plane convention).
            bool hitSurface = surfaceY < 1e8 && worldPos.y > surfaceY - 0.5;
            if (surfaceY < 1e8 && worldDir.y > 1e-4)
            {
                float surfaceDistance = (surfaceY - frame.viewPos.y) / worldDir.y;
                if (surfaceDistance > 0.0)
                    waterDistance = min(waterDistance, surfaceDistance);
            }

            float column = clamp(waterDistance, 0.0, 64.0);
            float surfaceTag = skyPixel ? kSurfaceNone : fetchSurfaceTag(hdrBuffer, vUV);
            float skyReach = frame.waterSurfaceParams.z;
            WaterMedium medium = mediumAt(waterRegion(frame.viewPos.xz), skyReach);
            float ambient = mix(0.03, waterScatterAmbient(frame.skyParams.y, frame.skyParams.z, 1.0), skyReach);
            vec3 caustics = vec3(0.0);

            // The camera-to-floor attenuation is shared between both sides
            // of the interface. The live depth/normal excludes the surface
            // itself. Packed skylight, local AO and cloud shade are available
            // here; this pass does not bind the directional shadow maps.
            float causticTier = pc.p6.y;
            float depthBelow = surfaceY - worldPos.y;
            if (causticTier > 0.5 && surfaceY < 1e8 && !hitSurface &&
                surfaceTag == kSurfaceDiffuse && skyReach > 0.0 && frame.sunDir.y > 0.02 &&
                depthBelow > 0.05 && depthBelow < 32.0)
            {
                float up = floorFacing(sceneDepthBuffer, texel, depth);
                float reach = unpackSurfaceFactor(texelFetch(hdrBuffer, texel, 0).a);
                if (up * reach > 0.0)
                {
                    float ao = clamp(textureLod(ssaoBuffer, vUV, 0.0).r, 0.0, 1.0);
                    caustics = sunCaustics(worldPos, depthBelow, time, causticTier,
                        up * skyReach * reach * cloudSunlight(worldPos) * mix(0.35, 1.0, ao));
                }
            }
            vec3 underwaterColor = waterColumnRadiance(hdrColor, caustics, column, surfaceTag, medium,
                                                       vec3(ambient));
            hdrColor = mix(hdrColor, underwaterColor, s);
        }
    }

#ifdef FT_VOX_POST_FINITE_PROBE
    CHECK_POST(hdrColor * exposure);
#endif
    vec3 mapped = mapPostLook(max(hdrColor * exposure, vec3(0.0)), toneMapper);
    mapped = creativePostLook(mapped, toneMapper, gamma, max(pc.p2.z, 0.01), max(pc.p1.w, 0.0));

    // Global vignette (subtle edge darkening)
    if (vignetteStrength > 0.001)
    {
        float d = length(vUV - vec2(0.5));
        float vig = 1.0 - smoothstep(0.28, 0.92, d);
        mapped *= mix(1.0, vig, vignetteStrength);
    }

    // Film grain (after grade so it stays visible) — multiplicative, so the
    // absolute noise scales down with value and near-black night sky stays clean
    if (grainStrength > 0.0005)
    {
        float n = filmNoise(vUV);
        mapped *= 1.0 + (n - 0.5) * grainStrength;
    }

#ifdef FT_VOX_POST_FINITE_PROBE
    injectProbe(mapped.r, 3);
    CHECK_POST(mapped);
#endif
    mapped = finishPostLook(mapped, toneMapper);

    // Format-dependent output transfer (decided CPU-side from the
    // {VkFormat, VkColorSpaceKHR} pair — see colorspace::classifyOutputTransfer;
    // issue #143 adds a second encode case: when the spatial AA pass is on,
    // this pass always targets the UNORM ldrColor AA-source intermediate, whose
    // stored values must be perceptual (encoded) for FXAA):
    // If the output image is sRGB and AA is off (pc.p4.z <= 0.5), we output
    // display-linear values; the sRGB framebuffer write performs hardware
    // linear->sRGB conversion.
    // If the output is UNORM + SRGB_NONLINEAR without AA, or the AA source
    // intermediate with AA on (pc.p4.z > 0.5), encode explicitly.
    // The LDR intermediate has 10 bits per channel, so only the pass that
    // writes the final image dithers (issue #568).
    mapped = clamp(mapped, 0.0, 1.0);
    bool encodeOut = pc.p4.z > 0.5;
    if (pc.p5.w > 0.5)
    {
        mapped = ditherOutput(linearToSrgb(mapped));
        if (!encodeOut)
            mapped = srgbToLinear(mapped);
    }
    else if (encodeOut)
        mapped = linearToSrgb(mapped);

#ifdef FT_VOX_POST_FINITE_PROBE
    CHECK_POST(mapped);
    if (invalidPost) { outColor = vec4(0.0); return; }
#endif
    outColor = vec4(clamp(mapped, 0.0, 1.0), 1.0);
}
