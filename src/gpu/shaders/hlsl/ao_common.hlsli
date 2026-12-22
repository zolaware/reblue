#pragma once

// Matches AOPushConstants in gpu/frame.h. Scalars only, so the D3D and the
// Vulkan layouts pack the same 16 dwords.
struct AOPushConstants
{
#ifdef __spirv__
    // Vulkan: block sits at [24,88) of the shared push range.
    [[vk::offset(24)]]
#endif
    uint  DepthDescriptorIndex;
    uint  OcclusionDescriptorIndex;
    float ProjectionM11;
    float ProjectionM22;
    float ProjectionM33;
    float ProjectionM43;
    float InverseDepthWidth;
    float InverseDepthHeight;
    float InverseOcclusionWidth;
    float InverseOcclusionHeight;
    float Radius;
    float Strength;
    float FadeStart;
    float FadeEnd;
    uint  Quality;
    uint  Flags;
};

[[vk::push_constant]] ConstantBuffer<AOPushConstants> g_PushConstants : register(b3, space4);

Texture2D<float> g_Texture2DDescriptorHeap[] : register(t0, space0);
SamplerState     g_SamplerDescriptorHeap[]   : register(s0, space3);

// AOPushConstants flags, as in gpu/frame.h.
static const uint  kFlagFullResolution = 1u;
static const uint  kFlagSecondBlur     = 2u;

static const uint  kPointSampler    = 1u;
static const float kFarDepth        = 0.999999;
static const float kWeightEpsilon   = 1e-4;
// Device depth error the filters allow for: four steps of a 24 bit depth buffer.
static const float kDepthError      = 4.0 / 16777216.0;
// Moves a uv on a texel edge into one texel before the floor.
static const float kTexelSnapBias   = 0.25;

// Both techniques use the same number of directions. GTAO pairs opposing
// directions into slices and marches once on each side.
uint AODirectionCount()
{
    const uint3 counts = uint3(4u, 6u, 8u);
    return counts[g_PushConstants.Quality];
}

uint AOStepCount()
{
    const uint3 counts = uint3(3u, 4u, 6u);
    return counts[g_PushConstants.Quality];
}

float InterleavedGradientNoise(float2 p)
{
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

static const float kBayer4x4[16] = { 0.0,  8.0,  2.0, 10.0,
                                     12.0,  4.0, 14.0,  6.0,
                                      3.0, 11.0,  1.0,  9.0,
                                     15.0,  7.0, 13.0,  5.0 };

// Offset of the march steps, in (0, 1) step lengths. With the same steps for
// every pixel, an occluder is found at the same few distances everywhere and
// its outline repeats once per step. The 16 pixels of a 4x4 tile take 16
// evenly spaced offsets, which the 4x4 blur averages as it does the rotation.
float StepJitter(float2 position)
{
    uint2 p = uint2(position) & 3u;
    return (kBayer4x4[p.y * 4u + p.x] + 0.5) / 16.0;
}

// A half size target's pixel centers sit on depth texel corners, where a point
// sample picks any of the four texels.
float2 DepthTexelCenter(float2 uv)
{
    float2 texel = float2(g_PushConstants.InverseDepthWidth, g_PushConstants.InverseDepthHeight);
    return (floor(uv / texel + kTexelSnapBias) + 0.5) * texel;
}

// The depth texel under a search position. Search positions land anywhere, so
// the corner bias above would only skew every search a quarter texel right and
// down.
float2 SearchTexelCenter(float2 uv)
{
    float2 texel = float2(g_PushConstants.InverseDepthWidth, g_PushConstants.InverseDepthHeight);
    return (floor(uv / texel) + 0.5) * texel;
}

float SampleDepth(float2 uv)
{
    return g_Texture2DDescriptorHeap[g_PushConstants.DepthDescriptorIndex]
        .SampleLevel(g_SamplerDescriptorHeap[kPointSampler], DepthTexelCenter(uv), 0.0);
}

float SampleOcclusion(float2 uv)
{
    return g_Texture2DDescriptorHeap[g_PushConstants.OcclusionDescriptorIndex]
        .SampleLevel(g_SamplerDescriptorHeap[kPointSampler], uv, 0.0);
}

// Positive distance along the view axis, near at d = 0 and far at d = 1.
float LinearDepth(float d)
{
    return g_PushConstants.ProjectionM43 / (d + g_PushConstants.ProjectionM33);
}

// texCoord.y runs down the screen, view space y runs up.
float3 ViewPosition(float2 uv, float z)
{
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    return float3(ndc.x / g_PushConstants.ProjectionM11 * z,
                  ndc.y / g_PushConstants.ProjectionM22 * z,
                  z);
}

float InverseDepthAt(float2 uv)
{
    return 1.0 / LinearDepth(SampleDepth(uv));
}

// Inverse view depth runs linearly across a plane on screen. Each axis takes
// its flatter side, so a center beside an edge keeps to its own surface. At the
// screen border only the inner side has a depth to compare with.
// Returns the change per uv unit.
float2 InverseDepthGradient(float2 uv, float w, float2 step)
{
    float left  = InverseDepthAt(uv - float2(step.x, 0.0));
    float right = InverseDepthAt(uv + float2(step.x, 0.0));
    float up    = InverseDepthAt(uv - float2(0.0, step.y));
    float down  = InverseDepthAt(uv + float2(0.0, step.y));
    bool2 outsideLow = uv - step < 0.0;
    bool2 outsideHigh = uv + step > 1.0;
    bool useRight = outsideLow.x || (!outsideHigh.x && abs(right - w) < abs(w - left));
    bool useDown = outsideLow.y || (!outsideHigh.y && abs(down - w) < abs(w - up));
    float gx = useRight ? right - w : w - left;
    float gy = useDown ? down - w : w - up;
    return float2(gx / step.x, gy / step.y);
}

// The width of one AO texel, or the depth error where that is larger.
float PlaneTolerance(float centerZ)
{
    float texelWidth = 2.0 * centerZ * g_PushConstants.InverseOcclusionWidth /
                       g_PushConstants.ProjectionM11;
    float depthError = centerZ * centerZ * kDepthError / abs(g_PushConstants.ProjectionM43);
    return max(texelWidth, depthError);
}

// How far depth z lies behind the plane through the center, along the view axis.
float PlaneOffset(float z, float2 uv, float2 centerUv, float centerW, float2 gradient)
{
    float predictedW = centerW + dot(uv - centerUv, gradient);
    // Past the plane's horizon no depth fits it.
    return z - 1.0 / max(predictedW, 1e-8);
}

// 1 for a tap on the center's surface, falling to 0 at PlaneTolerance off it. A
// plain depth difference would also reject a floor seen at a grazing angle. A
// tolerance in world units, or one that grows with the AO radius, blurs hair into
// the face right behind it.
float PlaneCloseness(float z, float2 uv, float2 centerUv, float centerW, float2 gradient)
{
    return saturate(1.0 - abs(PlaneOffset(z, uv, centerUv, centerW, gradient)) /
                          PlaneTolerance(1.0 / centerW));
}
