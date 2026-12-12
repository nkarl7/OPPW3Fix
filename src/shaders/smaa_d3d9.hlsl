// SMAA 1x for Direct3D 9 (shader model 3), built with fxc at build time.
// SMAA itself comes from https://github.com/iryoku/smaa (MIT), see
// THIRD_PARTY_LICENSES.txt. Entry points follow the DX9 demo (SMAA.fx).
//
// Registers (set by smaa.cpp):
//   c0  float4(1/width, 1/height, width, height)  (vertex and pixel shaders)
//   s0  colour (game's final scene texture), or edges in the weight pass
//   s1  blend weights (neighbourhood pass) / area texture (weight pass)
//   s2  search texture (weight pass)
float4 g_metrics : register(c0);
#define SMAA_RT_METRICS g_metrics
#define SMAA_HLSL_3
#define SMAA_PRESET_HIGH
#include "SMAA.hlsl"

sampler2D s0 : register(s0);
sampler2D s1 : register(s1);
sampler2D s2 : register(s2);

// ---- 1. Luma edge detection -------------------------------------------------
void EdgeVS(inout float4 position : POSITION, inout float2 texcoord : TEXCOORD0,
            out float4 offset[3] : TEXCOORD1) {
    SMAAEdgeDetectionVS(texcoord, offset);
}
float4 EdgePS(float4 position : VPOS, float2 texcoord : TEXCOORD0,
              float4 offset[3] : TEXCOORD1) : COLOR {
    return float4(SMAALumaEdgeDetectionPS(texcoord, offset, s0), 0.0, 0.0);
}

// ---- 2. Blending weight calculation -----------------------------------------
void WeightVS(inout float4 position : POSITION, inout float2 texcoord : TEXCOORD0,
              out float2 pixcoord : TEXCOORD1, out float4 offset[3] : TEXCOORD2) {
    SMAABlendingWeightCalculationVS(texcoord, pixcoord, offset);
}
float4 WeightPS(float4 position : VPOS, float2 texcoord : TEXCOORD0, float2 pixcoord : TEXCOORD1,
                float4 offset[3] : TEXCOORD2) : COLOR {
    return SMAABlendingWeightCalculationPS(texcoord, pixcoord, offset, s0, s1, s2, 0.0);
}

// ---- 3. Neighbourhood blending ----------------------------------------------
void BlendVS(inout float4 position : POSITION, inout float2 texcoord : TEXCOORD0,
             out float4 offset : TEXCOORD1) {
    SMAANeighborhoodBlendingVS(texcoord, offset);
}
float4 BlendPS(float4 position : VPOS, float2 texcoord : TEXCOORD0, float4 offset : TEXCOORD1) : COLOR {
    return SMAANeighborhoodBlendingPS(texcoord, offset, s0, s1);
}
