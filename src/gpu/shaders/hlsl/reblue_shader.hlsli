#ifndef REBLUE_SHADER_HLSLI
#define REBLUE_SHADER_HLSLI

#include "rexglue_shader.hlsli"
#include "vertex_input.hlsli"

#ifdef __spirv__
#define g_VertexInputType(i) (g_VertexInputTypes((i) / 4)[(i) % 4])
#else
#define g_VertexInputType(i) (g_VertexInputTypes[(i) / 4][(i) % 4])
#endif

// The sun shadow map is on texture slot 6 in every shader that reads it.
#define SHADOW_TEXTURE_SLOT 6

#ifdef __spirv__
[[vk::binding(1, 4)]]
#endif
SamplerComparisonState g_ShadowSampler : register(s0, space4);

// One shadow compare, filtered over the four nearest texels.
// comparisonSlots has a bit for each slot the comparison sampler can read.
float reblueShadowCompare(uint index, float2 uv, float reference, uint comparisonSlots)
{
    Texture2D<float4> map = g_Texture2DDescriptorHeap[index];
    // The sampler compares with LESS, the same test as depth > reference.
    [branch] if ((comparisonSlots & (1u << SHADOW_TEXTURE_SLOT)) != 0)
        return map.SampleCmpLevelZero(g_ShadowSampler, uv, reference);

    uint width, height, levels;
    map.GetDimensions(0, width, height, levels);
    int2 size = int2(width, height);
    float2 texel = uv * size - 0.5;
    float2 weights = frac(texel);
    int2 base = int2(floor(texel));
    int2 c0 = clamp(base, 0, size - 1);
    int2 c1 = clamp(base + 1, 0, size - 1);
    float4 lit = float4(
        map.Load(int3(c0, 0)).x,
        map.Load(int3(c1.x, c0.y, 0)).x,
        map.Load(int3(c0.x, c1.y, 0)).x,
        map.Load(int3(c1, 0)).x) > reference;
    return lerp(lerp(lit.x, lit.y, weights.x), lerp(lit.z, lit.w, weights.x), weights.y);
}

// One tap of the sun shadow kernel, blended into the same tap on the near map
// where the center of the kernel is inside it. The tap keeps its offset from
// the center, so the kernel covers as many texels as on the far map.
float reblueShadowTap(uint index, float2 uv, float2 center, float reference, uint comparisonSlots, uint nearIndex, float nearBand, float4 nearUV, float2 nearDepth)
{
    float2 nearCenter = center * nearUV.xy + nearUV.zw;
    float2 edge = min(nearCenter, 1.0 - nearCenter);
    float nearWeight = nearBand > 0.0 ? saturate(min(edge.x, edge.y) / nearBand) : 0.0;

    float farValue = 0.0;
    [branch] if (nearWeight < 1.0)
        farValue = reblueShadowCompare(index, uv, reference, comparisonSlots);
    [branch] if (nearWeight <= 0.0)
        return farValue;
    float nearValue = reblueShadowCompare(nearIndex, uv + (nearCenter - center), reference * nearDepth.x + nearDepth.y, comparisonSlots);
    return lerp(farValue, nearValue, nearWeight);
}

// The compare of config/shader_layout.toml.
#define REBLUE_SHADOW_TAP(texture, uv, center, reference) \
    reblueShadowTap(texture, uv, center, reference, g_ShadowComparisonSlots, g_ShadowNearIndex, g_ShadowNearBand, g_ShadowNearUV, g_ShadowNearDepth)

// Scales a tap offset k that the shader stores as 0.5 + k or 1.0 + k.
float reblueShadowOffset(float value, float scale)
{
    float base = value < 0.75 ? 0.5 : 1.0;
    precise float offset = base + (value - base) * scale;
    return offset;
}

#define REBLUE_SHADOW_OFFSET(value) reblueShadowOffset(value, g_ShadowPcfScale)

// The coordinate of a cube fetch is the result of the cube instruction: the face
// coordinates from 1 to 2 and the face.
float3 reblueCubeDirection(float3 face)
{
    float2 st = face.xy * 2.0 - 3.0;
    uint index = (uint)face.z;
    float side = (index & 1u) != 0u ? -1.0 : 1.0;
    if (index < 2u)
        return float3(side, -st.y, -st.x * side);
    if (index < 4u)
        return float3(st.x, side, st.y * side);
    return float3(st.x * side, -st.y, side);
}

// Every fetch in the game has a normalized coordinate, no offset and the LOD of
// the quad, and the sampler holds the clamp modes and filters. The shaders read
// no fetch constant.
#define tfetch2D(index, samplerIndex, fetch, uv, ...) g_Texture2DDescriptorHeap[index].Sample(g_SamplerDescriptorHeap[samplerIndex], uv)
#define tfetch3D(index, samplerIndex, fetch, uvw, ...) g_Texture3DDescriptorHeap[index].Sample(g_SamplerDescriptorHeap[samplerIndex], uvw)
#define tfetchCube(index, samplerIndex, fetch, face, ...) g_TextureCubeDescriptorHeap[index].Sample(g_SamplerDescriptorHeap[samplerIndex], reblueCubeDirection(face))
#define rexGetHostGradients(coordinate) ((rexGradients)0)
#define rexGetHostCubeGradients(...) ((rexGradients)0)

// Finite results of rcp, rsq, log and exp make a plain multiply by zero give
// zero.
#define rexReduceFloatPrecision(value) clamp(value, -REX_FLT_MAX, REX_FLT_MAX)
#define rexRsq(value) clamp(rsqrt(value), -REX_FLT_MAX, REX_FLT_MAX)
#define rexMul(a, b) ((a) * (b))
#define rexMulK(a, k) ((a) * (k))
#define rexMax(a, b) max(a, b)
#define rexMin(a, b) min(a, b)

// Vertex shaders keep precise math, which gives two passes over one mesh the
// same position.
#ifndef __SHADER_TARGET_STAGE
#error The shader compiler does not define __SHADER_TARGET_STAGE
#endif
#if __SHADER_TARGET_STAGE == __SHADER_STAGE_PIXEL
#define precise
#endif

#endif
