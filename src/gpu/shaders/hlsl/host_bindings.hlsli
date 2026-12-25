#pragma once

#ifndef BINDLESS_TEXEL
#define BINDLESS_TEXEL float4
#endif

Texture2D<BINDLESS_TEXEL> g_Texture2DDescriptorHeap[] : register(t0, space0);
SamplerState g_SamplerDescriptorHeap[] : register(s0, space3);

// On Vulkan the block follows the constant buffer addresses.
#ifdef __spirv__
#define HOST_CONSTANTS_BEGIN [[vk::offset(24)]]
#else
#define HOST_CONSTANTS_BEGIN
#endif

#define HOST_CONSTANTS(Type) \
    [[vk::push_constant]] ConstantBuffer<Type> g_PushConstants : register(b3, space4)
