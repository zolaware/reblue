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
    uint  FullResolution;
};

[[vk::push_constant]] ConstantBuffer<AOPushConstants> g_PushConstants : register(b3, space4);

Texture2D<float> g_Texture2DDescriptorHeap[] : register(t0, space0);
SamplerState     g_SamplerDescriptorHeap[]   : register(s0, space3);

static const uint  kLinearSampler   = 0u;
static const uint  kPointSampler    = 1u;
static const float kFarDepth        = 0.999999;
static const float kDepthTolerance  = 0.1;
static const float kWeightEpsilon   = 1e-4;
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

// A half size target's pixel centers sit on depth texel corners, where a point
// sample picks any of the four texels.
float2 DepthTexelCenter(float2 uv)
{
    float2 texel = float2(g_PushConstants.InverseDepthWidth, g_PushConstants.InverseDepthHeight);
    return (floor(uv / texel + kTexelSnapBias) + 0.5) * texel;
}

float SampleDepth(float2 uv)
{
    return g_Texture2DDescriptorHeap[g_PushConstants.DepthDescriptorIndex]
        .SampleLevel(g_SamplerDescriptorHeap[kPointSampler], DepthTexelCenter(uv), 0.0);
}

float SampleOcclusion(float2 uv, uint samplerIndex)
{
    return g_Texture2DDescriptorHeap[g_PushConstants.OcclusionDescriptorIndex]
        .SampleLevel(g_SamplerDescriptorHeap[samplerIndex], uv, 0.0);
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

float DepthCloseness(float z, float zCenter)
{
    return saturate(1.0 - abs(z - zCenter) / (kDepthTolerance * zCenter));
}
