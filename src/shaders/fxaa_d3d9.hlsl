// FXAA-style post-process anti-aliasing for Direct3D 9 (shader model 3),
// written for OPPW3Fix (not NVIDIA's FXAA source). Runs after SMAA on the
// same scene texture (AntiAliasing = SMAA+FXAA) and catches what SMAA leaves:
// shading and specular aliasing, thin cut-out detail.
//
// Per pixel: find the local luma contrast; skip flat areas. Decide whether
// the edge runs horizontally or vertically, walk along it both ways to its
// ends, and move the sample towards the edge by how far the pixel sits from
// the nearer end (long, shallow edges get a gradient). Single-pixel detail
// gets a sub-pixel blend instead.
//
// FxaaAlphaPS is for layers drawn over a transparent background (the 3D
// models in comic scenes): it measures edges on the average of luma and
// alpha, so a black outline next to the cleared background (no luma change,
// but alpha does) is smoothed too.
//
// Registers (set by smaa.cpp):
//   c0  float4(1/width, 1/height, width, height)
//   s0  colour (gamma space, linear filtering)

float4 g_metrics : register(c0);
sampler2D s0 : register(s0);

#define EDGE_THRESHOLD     0.125  // contrast, relative to the brightest neighbour
#define EDGE_THRESHOLD_MIN 0.0312 // absolute contrast below which nothing happens
#define SUBPIXEL_AMOUNT    0.75   // 0 = off, 1 = soft
#define SEARCH_STEPS       10

static const float kStride[SEARCH_STEPS] = { 1.0, 1.0, 1.0, 1.5, 2.0, 2.0, 2.0, 4.0, 8.0, 12.0 };

float4 Tap(float2 uv) { return tex2Dlod(s0, float4(uv, 0.0, 0.0)); }
// The value edges are measured on: luma, or luma and alpha averaged.
float Luma(float4 c, bool alpha) {
    float l = dot(c.rgb, float3(0.299, 0.587, 0.114));
    return alpha ? 0.5 * (l + c.a) : l;
}
#define LumaAt(uv) Luma(Tap(uv), alpha)

void FxaaVS(inout float4 position : POSITION, inout float2 texcoord : TEXCOORD0) {}

float4 Fxaa(float2 uv, bool alpha) {
    const float2 px = g_metrics.xy;
    float4 centre = Tap(uv);
    float m = Luma(centre, alpha);
    float n = LumaAt(uv + float2(0, -px.y));
    float s = LumaAt(uv + float2(0, px.y));
    float w = LumaAt(uv + float2(-px.x, 0));
    float e = LumaAt(uv + float2(px.x, 0));

    float lo = min(m, min(min(n, s), min(w, e)));
    float hi = max(m, max(max(n, s), max(w, e)));
    float range = hi - lo;
    if (range < max(EDGE_THRESHOLD_MIN, hi * EDGE_THRESHOLD))
        return centre;

    float nw = LumaAt(uv + float2(-px.x, -px.y));
    float ne = LumaAt(uv + float2(px.x, -px.y));
    float sw = LumaAt(uv + float2(-px.x, px.y));
    float se = LumaAt(uv + float2(px.x, px.y));

    // Sub-pixel: how much the centre stands out from its 3x3 neighbourhood.
    float around = (2.0 * (n + s + w + e) + nw + ne + sw + se) / 12.0;
    float sub = saturate(abs(around - m) / range);
    sub = smoothstep(0.0, 1.0, sub);
    sub = sub * sub * SUBPIXEL_AMOUNT;

    // Orientation: second differences across rows vs across columns.
    float acrossRows = abs(nw - 2.0 * w + sw) + 2.0 * abs(n - 2.0 * m + s) + abs(ne - 2.0 * e + se);
    float acrossCols = abs(nw - 2.0 * n + ne) + 2.0 * abs(w - 2.0 * m + e) + abs(sw - 2.0 * s + se);
    bool horizontal = acrossCols >= acrossRows; // the edge runs along x

    // The two neighbours across the edge; step towards the steeper one.
    float before = horizontal ? n : w;
    float after = horizontal ? s : e;
    float gBefore = abs(before - m), gAfter = abs(after - m);
    float stepLen = horizontal ? px.y : px.x;
    float sideLuma;
    if (gBefore >= gAfter) { stepLen = -stepLen; sideLuma = before; }
    else sideLuma = after;
    float edgeLuma = 0.5 * (m + sideLuma);
    float threshold = 0.25 * max(gBefore, gAfter);

    // Walk along the edge, half a pixel over, in both directions.
    float2 edgeUV = uv;
    if (horizontal) edgeUV.y += 0.5 * stepLen; else edgeUV.x += 0.5 * stepLen;
    float2 along = horizontal ? float2(px.x, 0) : float2(0, px.y);

    float2 uvNeg = edgeUV, uvPos = edgeUV;
    float dNeg = 0.0, dPos = 0.0, lNeg = edgeLuma, lPos = edgeLuma;
    bool doneNeg = false, donePos = false;
    [unroll] for (int i = 0; i < SEARCH_STEPS; ++i) {
        if (!doneNeg) {
            uvNeg -= along * kStride[i];
            lNeg = LumaAt(uvNeg) - edgeLuma;
            doneNeg = abs(lNeg) >= threshold;
        }
        if (!donePos) {
            uvPos += along * kStride[i];
            lPos = LumaAt(uvPos) - edgeLuma;
            donePos = abs(lPos) >= threshold;
        }
    }
    dNeg = horizontal ? uv.x - uvNeg.x : uv.y - uvNeg.y;
    dPos = horizontal ? uvPos.x - uv.x : uvPos.y - uv.y;

    // Only move if the nearer end really leaves the edge on our side.
    bool negCloser = dNeg < dPos;
    float endLuma = negCloser ? lNeg : lPos;
    bool centreDarker = m < edgeLuma;
    float offset = ((endLuma < 0.0) != centreDarker) ? 0.5 - min(dNeg, dPos) / (dNeg + dPos) : 0.0;
    offset = max(offset, sub);

    float2 finalUV = uv;
    if (horizontal) finalUV.y += offset * stepLen; else finalUV.x += offset * stepLen;
    return Tap(finalUV);
}

float4 FxaaPS(float2 uv : TEXCOORD0) : COLOR { return Fxaa(uv, false); }
float4 FxaaAlphaPS(float2 uv : TEXCOORD0) : COLOR { return Fxaa(uv, true); }
