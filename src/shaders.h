#pragma once
// Base espacial do FAS1 (processamento clássico de imagem, NÃO é IA).
static const char kShader[] = R"hlsl(
Texture2D tex : register(t0);
Texture2D<float4> aiY : register(t1);
SamplerState lin : register(s0);
cbuffer C : register(b0) { float2 size; float sharp; float quality; };
struct V { float4 p : SV_Position; float2 uv : UV; };

V VS(uint id : SV_VertexID) {
    V o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.p = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}
float3 Px(int2 q) { return tex.Load(int3(clamp(q, int2(0,0), int2(size) - 1), 0)).rgb; }
float4 W(float t) {   // pesos Catmull-Rom
    float t2 = t*t, t3 = t2*t;
    return float4(-0.5*t3 + t2 - 0.5*t, 1.5*t3 - 2.5*t2 + 1,
                  -1.5*t3 + 2*t2 + 0.5*t, 0.5*t3 - 0.5*t2);
}
float3 Bicubic(float2 uv) {
    float2 pos = uv * size - 0.5;
    int2 i = int2(floor(pos));
    float2 f = frac(pos);
    float4 wx = W(f.x), wy = W(f.y);
    float3 sum = 0;
    [unroll] for (int y = 0; y < 4; y++)
        [unroll] for (int x = 0; x < 4; x++)
            sum += Px(i + int2(x-1, y-1)) * wx[x] * wy[y];
    // anti-halo: limita ao intervalo dos 4 pixels centrais
    float3 a = Px(i), b = Px(i+int2(1,0)), c = Px(i+int2(0,1)), d = Px(i+int2(1,1));
    return clamp(sum, min(min(a,b), min(c,d)), max(max(a,b), max(c,d)));
}
float4 PS(V v) : SV_Target {
    float3 c = quality > 0.5 ? Bicubic(v.uv) : tex.SampleLevel(lin, v.uv, 0).rgb;
    if (quality > 1.5) c = saturate(c + aiY.SampleLevel(lin, v.uv, 0).x - dot(c, float3(.299,.587,.114)));
    float2 t = 1.0 / size;
    float3 n = tex.SampleLevel(lin, v.uv - float2(0, t.y), 0).rgb;
    float3 s = tex.SampleLevel(lin, v.uv + float2(0, t.y), 0).rgb;
    float3 w = tex.SampleLevel(lin, v.uv - float2(t.x, 0), 0).rgb;
    float3 e = tex.SampleLevel(lin, v.uv + float2(t.x, 0), 0).rgb;
    float3 mn = min(c, min(min(n,s), min(w,e)));
    float3 mx = max(c, max(max(n,s), max(w,e)));
    // nitidez adaptativa: menor onde o contraste já é alto
    float3 amp = sqrt(saturate(min(mn, 1-mx) / max(mx, 1e-4))) * sharp;
    c += (c - (n+s+w+e) * 0.25) * amp;
    return float4(clamp(c, mn, mx), 1);
}
)hlsl";
