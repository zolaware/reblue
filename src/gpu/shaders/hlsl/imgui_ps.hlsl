#include "imgui_common.hlsli"

struct PS_IN {
  float4 pos : SV_Position;
  float4 col : COLOR0;
  float2 uv  : TEXCOORD0;
};

float4 main(PS_IN i) : SV_Target {
  // uTexSlot/uSampSlot are uniform per draw, so no NonUniformResourceIndex.
  // LOD 0: ImGui textures are single-mip.
  float4 texel = g_Texture2DDescriptorHeap[g_PushConstants.uTexSlot]
                     .SampleLevel(g_SamplerDescriptorHeap[g_PushConstants.uSampSlot], i.uv, 0.0);
  return texel * i.col;
}
