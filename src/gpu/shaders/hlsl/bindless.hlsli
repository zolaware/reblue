// The descriptor heaps and constant buffer addresses of the main pipeline
// layout, for the host shaders that replace a game shader.

#ifndef BINDLESS_HLSLI
#define BINDLESS_HLSLI

#ifdef __spirv__

// The addresses are read as 32-bit pairs. Adreno drivers return the value at
// byte 16 for a 64-bit push constant at byte 8.
struct PushConstants
{
    uint2 VertexShaderConstants;
    uint2 PixelShaderConstants;
    uint2 SharedConstants;
};

[[vk::push_constant]] ConstantBuffer<PushConstants> g_PushConstants;

uint64_t MakeAddress(uint2 words)
{
    return (uint64_t(words.y) << 32) | uint64_t(words.x);
}

#define PIXEL_CONSTANT(type, offset) \
    vk::RawBufferLoad<type>(MakeAddress(g_PushConstants.PixelShaderConstants) + (offset), 0x10)
#define SHARED_CONSTANT(type, offset) \
    vk::RawBufferLoad<type>(MakeAddress(g_PushConstants.SharedConstants) + (offset))

#endif

Texture2D<float4> g_Texture2DDescriptorHeap[] : register(t0, space0);
SamplerState g_SamplerDescriptorHeap[] : register(s0, space3);

#endif
