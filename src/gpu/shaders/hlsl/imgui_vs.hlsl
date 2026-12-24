#include "imgui_common.hlsli"

struct VS_IN {
  float2 pos : POSITION;
  float2 uv  : TEXCOORD0;
  float4 col : COLOR0;     // IA decodes R8G8B8A8_UNORM -> rgba (IM_COL32 order)
};

struct VS_OUT {
  float4 pos : SV_Position;
  float4 col : COLOR0;
  float2 uv  : TEXCOORD0;
};

VS_OUT main(VS_IN i) {
  VS_OUT o;
  o.pos = float4(i.pos * g_PushConstants.uScale + g_PushConstants.uTranslate, 0.0, 1.0);
  o.col = i.col;
  o.uv  = i.uv;
  return o;
}
