// Shared scaffolding for the bd_pe_ps_*_clamp posteff shaders. The bindings and
// the entry point signature match the game shaders these replace.

#pragma once

#include "src/gpu/shaders/hlsl/bindless.hlsli"

#ifdef __spirv__
#define g_ScreenTextureIndex SHARED_CONSTANT(uint, 0)
#define g_ScreenSamplerIndex SHARED_CONSTANT(uint, 192)
#else
cbuffer SharedConstants : register(b2, space4)
{
	uint g_ScreenTextureIndex : packoffset(c0.x);
	uint g_ScreenSamplerIndex : packoffset(c12.x);
};
#endif

float3 SampleScreen(float2 uv)
{
	Texture2D<float4> screen = g_Texture2DDescriptorHeap[g_ScreenTextureIndex];
	return screen.Sample(g_SamplerDescriptorHeap[g_ScreenSamplerIndex], uv).xyz;
}

#ifdef __spirv__
#define BD_PE_PS_FACE_TYPE bool
#else
#define BD_PE_PS_FACE_TYPE uint
#endif

// The full interpolator set, used or not.
#define BD_PE_PS_PARAMS \
	in float4 iPos : SV_Position, \
	in float4 iTexCoord0 : TEXCOORD0, \
	in float4 iTexCoord1 : TEXCOORD1, \
	in float4 iTexCoord2 : TEXCOORD2, \
	in float4 iTexCoord3 : TEXCOORD3, \
	in float4 iTexCoord4 : TEXCOORD4, \
	in float4 iTexCoord5 : TEXCOORD5, \
	in float4 iTexCoord6 : TEXCOORD6, \
	in float4 iTexCoord7 : TEXCOORD7, \
	in float4 iTexCoord8 : TEXCOORD8, \
	in float4 iTexCoord9 : TEXCOORD9, \
	in float4 iTexCoord10 : TEXCOORD10, \
	in float4 iTexCoord11 : TEXCOORD11, \
	in float4 iTexCoord12 : TEXCOORD12, \
	in float4 iTexCoord13 : TEXCOORD13, \
	in float4 iTexCoord14 : TEXCOORD14, \
	in float4 iTexCoord15 : TEXCOORD15, \
	in float4 iColor0 : COLOR0, \
	in float4 iColor1 : COLOR1, \
	in BD_PE_PS_FACE_TYPE iFace : SV_IsFrontFace, \
	out float4 oC0 : SV_Target0

// Xenos GPR file. r0 is seeded from TEXCOORD0 by both bd_pe_ps variants.
#define BD_PE_PS_REGISTERS \
	float4 r0 = iTexCoord0; \
	float4 r1 = 0.0; \
	float4 r2 = 0.0; \
	float4 r3 = 0.0; \
	float4 r4 = 0.0; \
	float4 r5 = 0.0; \
	float4 r6 = 0.0; \
	float4 r7 = 0.0; \
	float4 r8 = 0.0; \
	float4 r9 = 0.0; \
	float4 r10 = 0.0; \
	float4 r11 = 0.0; \
	float4 r12 = 0.0; \
	float4 r13 = 0.0; \
	float4 r14 = 0.0; \
	float4 r15 = 0.0; \
	float4 r16 = 0.0; \
	float4 r17 = 0.0; \
	float4 r18 = 0.0; \
	float4 r19 = 0.0; \
	float4 r20 = 0.0; \
	float4 r21 = 0.0; \
	float4 r22 = 0.0; \
	float4 r23 = 0.0; \
	float4 r24 = 0.0; \
	float4 r25 = 0.0; \
	float4 r26 = 0.0; \
	float4 r27 = 0.0; \
	float4 r28 = 0.0; \
	float4 r29 = 0.0; \
	float4 r30 = 0.0; \
	float4 r31 = 0.0; \
	int a0 = 0; \
	int aL = 0; \
	bool p0 = false; \
	float ps = 0.0
