#pragma once
#include "ai_weights.h"
#include <iterator>
// FSRCNN-small x2 em 5 passes de compute shader (luminância).
static const char kAi[] =
"Texture2D<float4> In[8] : register(t0); StructuredBuffer<float4> W : register(t8);\n"
"RWTexture2D<float4> Out[8] : register(u0); RWTexture2D<float> Big : register(u0);\n"
"cbuffer C : register(b0) { float2 size; float2 unused; };\n"
"int2 C2(int2 p) { return clamp(p, int2(0,0), int2(size)-1); }\n"
"float4 PR(float4 x, float4 a) { return max(x,0) + a*min(x,0); }\n"
"[numthreads(8,8,1)] void P1(uint3 id : SV_DispatchThreadID) { float4 v[8];\n"
" [unroll] for (int g=0; g<8; g++) v[g] = W[" AI_O1 "+g];\n"
" [unroll] for (int t=0; t<25; t++) { float y = dot(In[0].Load(int3(C2(int2(id.xy)+int2(t%5,t/5)-2),0)).rgb, float3(.299,.587,.114));\n"
"  [unroll] for (int g=0; g<8; g++) v[g] += y * W[" AI_O0 "+t*8+g]; }\n"
" [unroll] for (int g=0; g<8; g++) Out[g][id.xy] = PR(v[g], W[" AI_O2 "+g]); }\n"
"[numthreads(8,8,1)] void P2(uint3 id : SV_DispatchThreadID) { float4 in_[8];\n"
" [unroll] for (int i=0; i<8; i++) in_[i] = In[i].Load(int3(id.xy,0));\n"
" float v[8] = {0,0,0,0,0,0,0,0};\n"
" [unroll] for (int o=0; o<5; o++) { [unroll] for (int i=0; i<8; i++) v[o] += dot(in_[i], W[" AI_O3 "+o*8+i]); }\n"
" Out[0][id.xy] = PR(float4(v[0],v[1],v[2],v[3]) + W[" AI_O4 "], W[" AI_O5 "]);\n"
" Out[1][id.xy] = PR(float4(v[4],0,0,0) + W[" AI_O4 "+1], W[" AI_O5 "+1]); }\n"
"[numthreads(8,8,1)] void P3(uint3 id : SV_DispatchThreadID) { float v[8] = {0,0,0,0,0,0,0,0};\n"
" [unroll] for (int t=0; t<9; t++) { int3 p = int3(C2(int2(id.xy)+int2(t%3,t/3)-1),0);\n"
"  float4 a = In[0].Load(p); float x = In[1].Load(p).x;\n"
"  [unroll] for (int o=0; o<5; o++) v[o] += dot(a, W[" AI_O6 "+(t*5+o)*2]) + x * W[" AI_O6 "+(t*5+o)*2+1].x; }\n"
" Out[0][id.xy] = PR(float4(v[0],v[1],v[2],v[3]) + W[" AI_O7 "], W[" AI_O8 "]);\n"
" Out[1][id.xy] = PR(float4(v[4],0,0,0) + W[" AI_O7 "+1], W[" AI_O8 "+1]); }\n"
"[numthreads(8,8,1)] void P4(uint3 id : SV_DispatchThreadID) { float4 a = In[0].Load(int3(id.xy,0)); float x = In[1].Load(int3(id.xy,0)).x;\n"
" [unroll] for (int g=0; g<8; g++) { float4 v = W[" AI_O10 "+g] + a.x*W[" AI_O9 "+g*5] + a.y*W[" AI_O9 "+g*5+1]\n"
"  + a.z*W[" AI_O9 "+g*5+2] + a.w*W[" AI_O9 "+g*5+3] + x*W[" AI_O9 "+g*5+4]; Out[g][id.xy] = PR(v, W[" AI_O11 "+g]); } }\n"
"[numthreads(8,8,1)] void P5(uint3 id : SV_DispatchThreadID) { float4 in_[8];\n"
" [unroll] for (int i=0; i<8; i++) in_[i] = In[i].Load(int3(id.xy,0));\n"
" [unroll] for (int o=0; o<4; o++) { float v = W[" AI_O13 "].x;\n"
"  [unroll] for (int i=0; i<8; i++) v += dot(in_[i], W[" AI_O12 "+o*8+i]);\n"
"  Big[id.xy*2 + uint2(o%2, o/2)] = saturate(v); } }\n";

struct Ai {
    using V = winrt::com_ptr<ID3D11ShaderResourceView>;
    using U = winrt::com_ptr<ID3D11UnorderedAccessView>;
    winrt::com_ptr<ID3D11ComputeShader> cs[5];
    V weights, sa[8], sb[2], sc[2], sy; U ua[8], ub[2], uc[2], uy;
    winrt::com_ptr<ID3D11Query> dis, t0, t1;
    UINT w = 0, h = 0; bool pending = false; double ms = 0;

    static winrt::com_ptr<ID3DBlob> Compile(int i) {
        const char* names[] = {"P1","P2","P3","P4","P5"};
        winrt::com_ptr<ID3DBlob> code, err;
        winrt::check_hresult(D3DCompile(kAi, sizeof(kAi) - 1, nullptr, nullptr, nullptr, names[i],
            "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, code.put(), err.put()));
        return code;
    }
    static void Tex(ID3D11Device* d, UINT w, UINT h, DXGI_FORMAT f, V& s, U& u) {
        D3D11_TEXTURE2D_DESC t{};
        t.Width = w; t.Height = h; t.MipLevels = t.ArraySize = 1; t.Format = f; t.SampleDesc.Count = 1;
        t.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        winrt::com_ptr<ID3D11Texture2D> x;
        s = nullptr; u = nullptr;
        winrt::check_hresult(d->CreateTexture2D(&t, nullptr, x.put()));
        winrt::check_hresult(d->CreateShaderResourceView(x.get(), nullptr, s.put()));
        winrt::check_hresult(d->CreateUnorderedAccessView(x.get(), nullptr, u.put()));
    }
    void Init(ID3D11Device* d) {
        for (int i = 0; i < 5; i++) {
            auto b = Compile(i);
            winrt::check_hresult(d->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, cs[i].put()));
        }
        D3D11_BUFFER_DESC bd{sizeof(kWeights), D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0,
            D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16};
        D3D11_SUBRESOURCE_DATA init{kWeights};
        winrt::com_ptr<ID3D11Buffer> buf;
        winrt::check_hresult(d->CreateBuffer(&bd, &init, buf.put()));
        winrt::check_hresult(d->CreateShaderResourceView(buf.get(), nullptr, weights.put()));
        D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT};
        winrt::check_hresult(d->CreateQuery(&q, dis.put()));
        q.Query = D3D11_QUERY_TIMESTAMP;
        winrt::check_hresult(d->CreateQuery(&q, t0.put()));
        winrt::check_hresult(d->CreateQuery(&q, t1.put()));
    }
    ID3D11ShaderResourceView* Run(ID3D11Device* d, ID3D11DeviceContext* c, ID3D11ShaderResourceView* in,
                                  ID3D11Buffer* cb, UINT nw, UINT nh) {
        if (nw != w || nh != h) {
            w = nw; h = nh;
            for (int i = 0; i < 8; i++) Tex(d, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, sa[i], ua[i]);
            for (int i = 0; i < 2; i++) {
                Tex(d, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, sb[i], ub[i]);
                Tex(d, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, sc[i], uc[i]);
            }
            Tex(d, w * 2, h * 2, DXGI_FORMAT_R16_FLOAT, sy, uy);
        }
        // tempo de GPU sem bloquear: lê a medição anterior quando ficar pronta
        if (pending) {
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj; UINT64 a, b;
            if (c->GetData(dis.get(), &dj, sizeof(dj), 0) == S_OK && c->GetData(t0.get(), &a, 8, 0) == S_OK &&
                c->GetData(t1.get(), &b, 8, 0) == S_OK) {
                if (!dj.Disjoint) ms = (b - a) * 1000.0 / dj.Frequency;
                pending = false;
            }
        }
        bool measure = !pending;
        if (measure) { c->Begin(dis.get()); c->End(t0.get()); }
        ID3D11ShaderResourceView* ws = weights.get();
        c->CSSetShaderResources(8, 1, &ws);
        c->CSSetConstantBuffers(0, 1, &cb);
        auto pass = [&](int i, ID3D11ShaderResourceView* const* s, UINT ns, ID3D11UnorderedAccessView* const* u, UINT nu) {
            c->CSSetUnorderedAccessViews(0, nu, u, nullptr);
            c->CSSetShaderResources(0, ns, s);
            c->CSSetShader(cs[i].get(), nullptr, 0);
            c->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
            ID3D11ShaderResourceView* ns0[8]{}; ID3D11UnorderedAccessView* nu0[8]{};
            c->CSSetShaderResources(0, 8, ns0);
            c->CSSetUnorderedAccessViews(0, 8, nu0, nullptr);
        };
        ID3D11ShaderResourceView* s[8]; ID3D11UnorderedAccessView* u[8];
        for (int i = 0; i < 8; i++) { s[i] = sa[i].get(); u[i] = ua[i].get(); }
        ID3D11ShaderResourceView* b[] = {sb[0].get(), sb[1].get()}, *cc[] = {sc[0].get(), sc[1].get()};
        ID3D11UnorderedAccessView* bu[] = {ub[0].get(), ub[1].get()}, *cu[] = {uc[0].get(), uc[1].get()}, *yu = uy.get();
        pass(0, &in, 1, u, 8);
        pass(1, s, 8, bu, 2);
        pass(2, b, 2, cu, 2);
        pass(3, cc, 2, u, 8);
        pass(4, s, 8, &yu, 1);
        if (measure) { c->End(t1.get()); c->End(dis.get()); pending = true; }
        return sy.get();
    }
};
