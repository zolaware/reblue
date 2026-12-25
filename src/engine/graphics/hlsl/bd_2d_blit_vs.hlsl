// Host DXIL substitute for the engine's 2D blit VS: it's built at runtime via
// hcgVertexShaderCreateByHlsl from HLSL text, so the shader cache does not
// hold it.
// Y-flipped (top-left origin).

#include "src/gpu/shaders/hlsl/bindless.hlsli"
#include "src/gpu/shaders/hlsl/vertex_input.hlsli"

#ifdef __spirv__
#define g_BlitHalfPixelOffset SHARED_CONSTANT(float2, 336)
#define g_VertexInputType(i) SHARED_CONSTANT(uint, 288 + (i) * 4)
#else
cbuffer SharedConstants : register(b2, space4)
{
    uint4 g_VertexInputTypesArr[3] : packoffset(c18);
    float2 g_BlitHalfPixelOffset : packoffset(c21.x);
};
#define g_VertexInputType(i) (g_VertexInputTypesArr[(i) / 4][(i) % 4])
#endif

// The locations of the [[vertex_input]] entries in config/shader_layout.toml.
struct VS_IN
{
    [[vk::location(0)]]  uint4 Position : POSITION;
    [[vk::location(7)]]  uint4 UV       : TEXCOORD0;
    [[vk::location(10)]] uint4 Color    : COLOR;
};

struct VS_OUT
{
    float4 Position : SV_Position;
    float4 Color    : COLOR0;
    float2 UV       : TEXCOORD0;
};

VS_OUT main(VS_IN In)
{
    const float2 position = decodeVertexInput(g_VertexInputType(0), In.Position, 0.0f).xy;

    VS_OUT Out;
    Out.Position.x =  (position.x * 2.0f - 1.0f);
    Out.Position.y = -(position.y * 2.0f - 1.0f);
    Out.Position.z = 0.0f;
    Out.Position.w = 1.0f;
    Out.Position.xy += g_BlitHalfPixelOffset;
    Out.Color = decodeVertexInput(g_VertexInputType(10), In.Color, 1.0f);
    Out.UV    = decodeVertexInput(g_VertexInputType(7), In.UV, 1.0f).xy;
    return Out;
}
