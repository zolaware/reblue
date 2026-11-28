// ImGui overlay vertex shader: pixel-space -> NDC via per-frame ortho root constant (b0, space2).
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

// The pipeline layout declares this block as a push-constant range, and dxc
// would otherwise map a plain cbuffer to a descriptor. vk::push_constant only
// attaches to a ConstantBuffer<T> struct, so the SPIR-V and DXIL branches
// differ.
#ifdef __spirv__
struct OrthoData {
  float2 uScale;
  float2 uTranslate;
};
[[vk::push_constant]] ConstantBuffer<OrthoData> gOrtho : register(b0, space2);
#define uScale gOrtho.uScale
#define uTranslate gOrtho.uTranslate
#else
cbuffer Ortho : register(b0, space2) {
  float2 uScale;
  float2 uTranslate;
};
#endif

VS_OUT main(VS_IN i) {
  VS_OUT o;
  o.pos = float4(i.pos * uScale + uTranslate, 0.0, 1.0);
  o.col = i.col;
  o.uv  = i.uv;
  return o;
}
