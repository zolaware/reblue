// ImGui overlay pixel shader (bindless). reblue_compile_shader passes -all-resources-bound
// + HV 2021 so the unbounded arrays compile under SM6.0.
Texture2D    gTextures[] : register(t0, space0);
SamplerState gSamplers[] : register(s0, space3);

// Same block as imgui_vs.hlsl and OverlayConstants.
struct PushConstants {
#ifdef __spirv__
  // Vulkan: the host block follows the constant buffer addresses.
  [[vk::offset(24)]]
#endif
  float2 uScale;
  float2 uTranslate;
  uint uTexSlot;
  uint uSampSlot;
};
[[vk::push_constant]] ConstantBuffer<PushConstants> g_PushConstants : register(b3, space4);

struct PS_IN {
  float4 pos : SV_Position;
  float4 col : COLOR0;
  float2 uv  : TEXCOORD0;
};

float4 main(PS_IN i) : SV_Target {
  // uTexSlot/uSampSlot are uniform per draw, so no NonUniformResourceIndex.
  // LOD 0: ImGui textures are single-mip.
  float4 texel = gTextures[g_PushConstants.uTexSlot].SampleLevel(gSamplers[g_PushConstants.uSampSlot], i.uv, 0.0);
  return texel * i.col;
}
