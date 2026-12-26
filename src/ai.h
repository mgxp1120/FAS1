#pragma once
#include "ai_weights.h"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <string>
#include <winrt/base.h>

static_assert(sizeof(kWeights) > 0, "FSRCNN weights missing");
static_assert(sizeof(kWeights) % 16 == 0, "FSRCNN weights buffer must stay 16-byte aligned");

// FSRCNN-small x2 em 3 passes (operações fundidas) de compute shader.
static const char kAi[] =
"Texture2D<float4> In[8] : register(t0); StructuredBuffer<float4> W : register(t8);\n"
"RWTexture2D<float4> Out[8] : register(u0); RWTexture2D<float4> Big : register(u8);\n"
"cbuffer C : register(b0) { float2 size; float2 unused; };\n"
"int2 C2(int2 p) { return clamp(p, int2(0,0), int2(size) - 1); }\n"
"float4 PR(float4 x, float4 a) { return max(x,0) + a*min(x,0); }\n"
"[numthreads(8,8,1)] void P1(uint3 id : SV_DispatchThreadID) { if (id.x >= (uint)size.x || id.y >= (uint)size.y) return; float4 v[8];\n"
" [unroll] for (int g=0; g<8; g++) v[g] = W[" AI_O1 "+g];\n"
" [unroll] for (int t=0; t<25; t++) { float y = dot(In[0].Load(int3(C2(int2(id.xy)+int2(t%5,t/5)-2),0)).rgb, float3(.299,.587,.114));\n"
"  [unroll] for (int g=0; g<8; g++) v[g] += y * W[" AI_O0 "+t*8+g]; }\n"
" [unroll] for (int g=0; g<8; g++) v[g] = PR(v[g], W[" AI_O2 "+g]);\n"
" float r[8] = {0,0,0,0,0,0,0,0};\n"
" [unroll] for (int o=0; o<5; o++) { [unroll] for (int i=0; i<8; i++) r[o] += dot(v[i], W[" AI_O3 "+o*8+i]); }\n"
" Out[0][id.xy] = PR(float4(r[0],r[1],r[2],r[3]) + W[" AI_O4 "], W[" AI_O5 "]);\n"
" Out[1][id.xy] = PR(float4(r[4],0,0,0) + W[" AI_O4 "+1], W[" AI_O5 "+1]); }\n"
"[numthreads(8,8,1)] void P2(uint3 id : SV_DispatchThreadID) { if (id.x >= (uint)size.x || id.y >= (uint)size.y) return; float v[8] = {0,0,0,0,0,0,0,0};\n"
" [unroll] for (int t=0; t<9; t++) { int3 p = int3(C2(int2(id.xy)+int2(t%3,t/3)-1),0);\n"
"  float4 a = In[0].Load(p); float x = In[1].Load(p).x;\n"
"  [unroll] for (int o=0; o<5; o++) v[o] += dot(a, W[" AI_O6 "+(t*5+o)*2]) + x * W[" AI_O6 "+(t*5+o)*2+1].x; }\n"
" Out[0][id.xy] = PR(float4(v[0],v[1],v[2],v[3]) + W[" AI_O7 "], W[" AI_O8 "]);\n"
" Out[1][id.xy] = PR(float4(v[4],0,0,0) + W[" AI_O7 "+1], W[" AI_O8 "+1]); }\n"
"[numthreads(8,8,1)] void P3(uint3 id : SV_DispatchThreadID) { if (id.x >= (uint)size.x || id.y >= (uint)size.y) return; float4 a = In[0].Load(int3(id.xy,0)); float x = In[1].Load(int3(id.xy,0)).x;\n"
" float r[4]; [unroll] for (int o=0; o<4; o++) r[o] = W[" AI_O13 "].x;\n"
" [unroll] for (int g=0; g<8; g++) { float4 v = W[" AI_O10 "+g] + a.x*W[" AI_O9 "+g*5] + a.y*W[" AI_O9 "+g*5+1]\n"
"  + a.z*W[" AI_O9 "+g*5+2] + a.w*W[" AI_O9 "+g*5+3] + x*W[" AI_O9 "+g*5+4]; v = PR(v, W[" AI_O11 "+g]);\n"
"  [unroll] for (int o=0; o<4; o++) r[o] += dot(v, W[" AI_O12 "+o*8+g]); }\n"
" [unroll] for (int o=0; o<4; o++) Big[id.xy*2 + uint2(o%2, o/2)] = float4(saturate(r[o]), 0, 0, 1); }\n";

struct Ai {
    enum class State {
        Uninitialized,
        Initializing,
        Ready,
        Inactive,
        Incompatible,
        Error,
    };

    using V = winrt::com_ptr<ID3D11ShaderResourceView>;
    using U = winrt::com_ptr<ID3D11UnorderedAccessView>;

    State state = State::Uninitialized;
    std::wstring lastError;
    winrt::com_ptr<ID3D11Device> device;
    winrt::com_ptr<ID3D11ComputeShader> cs[3];
    V weights, sb[2], sc[2], sy;
    U ub[2], uc[2], uy;
    winrt::com_ptr<ID3D11Query> dis, t0, t1;
    UINT w = 0, h = 0;
    bool pending = false;
    double ms = 0;
    DXGI_FORMAT outputFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;

    static std::wstring Widen(const char* s) {
        if (!s) return {};
        std::wstring out;
        while (*s) out.push_back((wchar_t)(unsigned char)*s++);
        return out;
    }

    static winrt::com_ptr<ID3DBlob> Compile(int i) {
        const char* names[] = {"P1", "P2", "P3"};
        winrt::com_ptr<ID3DBlob> code, err;
        HRESULT hr = D3DCompile(kAi, sizeof(kAi) - 1, nullptr, nullptr, nullptr, names[i],
            "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, code.put(), err.put());
        if (FAILED(hr)) {
            std::wstring msg = L"Falha ao compilar compute shader ";
            msg += Widen(names[i]);
            msg += L" (cs_5_0), HRESULT=0x";
            wchar_t hex[16]; swprintf_s(hex, L"%08X", (unsigned)hr);
            msg += hex;
            if (err) {
                msg += L"\n";
                msg += Widen((const char*)err->GetBufferPointer());
            }
            throw winrt::hresult_error(hr, winrt::hstring(msg));
        }
        return code;
    }

    static bool HasFormatSupport(ID3D11Device* d, DXGI_FORMAT f, UINT required) {
        UINT support = 0;
        if (FAILED(d->CheckFormatSupport(f, &support))) return false;
        return (support & required) == required;
    }

    static void Tex(ID3D11Device* d, UINT w, UINT h, DXGI_FORMAT f, V& s, U& u) {
        if (!w || !h) throw winrt::hresult_error(E_INVALIDARG, winrt::hstring(L"Dimensões inválidas para textura da IA"));
        const UINT required = D3D11_FORMAT_SUPPORT_SHADER_LOAD | D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW;
        if (!HasFormatSupport(d, f, required)) {
            throw winrt::hresult_error(DXGI_ERROR_UNSUPPORTED, winrt::hstring(L"Formato de textura não suportado para SRV/UAV na IA"));
        }
        D3D11_TEXTURE2D_DESC t{};
        t.Width = w; t.Height = h; t.MipLevels = t.ArraySize = 1; t.Format = f; t.SampleDesc.Count = 1;
        t.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        winrt::com_ptr<ID3D11Texture2D> x;
        s = nullptr; u = nullptr;
        winrt::check_hresult(d->CreateTexture2D(&t, nullptr, x.put()));
        winrt::check_hresult(d->CreateShaderResourceView(x.get(), nullptr, s.put()));
        winrt::check_hresult(d->CreateUnorderedAccessView(x.get(), nullptr, u.put()));
    }

    void Reset() {
        for (auto& q : cs) q = nullptr;
        weights = nullptr; sb[0] = sb[1] = nullptr; sc[0] = sc[1] = nullptr; sy = nullptr;
        ub[0] = ub[1] = nullptr; uc[0] = uc[1] = nullptr; uy = nullptr;
        dis = nullptr; t0 = nullptr; t1 = nullptr;
        device = nullptr;
        w = h = 0;
        pending = false;
        ms = 0;
        outputFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
        if (state != State::Error && state != State::Incompatible) {
            state = State::Uninitialized;
        }
    }

    void Deactivate() {
        if (state == State::Ready) state = State::Inactive;
    }

    const wchar_t* StateName() const {
        switch (state) {
        case State::Uninitialized: return L"não inicializada";
        case State::Initializing: return L"inicializando";
        case State::Ready: return L"disponível";
        case State::Inactive: return L"inativa";
        case State::Incompatible: return L"incompatível";
        case State::Error: return L"erro";
        default: return L"desconhecida";
        }
    }

    bool Init(ID3D11Device* d) {
        if (!d) {
            state = State::Error;
            lastError = L"Dispositivo Direct3D ausente";
            return false;
        }
        if (state == State::Ready && device.get() == d) return true;
        Reset();
        state = State::Initializing;
        device.copy_from(d);
        try {
            if (HasFormatSupport(d, DXGI_FORMAT_R16_FLOAT, D3D11_FORMAT_SUPPORT_SHADER_LOAD | D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW)) {
                outputFormat = DXGI_FORMAT_R16_FLOAT;
            } else if (HasFormatSupport(d, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_FORMAT_SUPPORT_SHADER_LOAD | D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW)) {
                outputFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
            } else {
                state = State::Incompatible;
                lastError = L"A GPU não oferece suporte a formatos typed UAV compatíveis com a IA";
                Reset();
                state = State::Incompatible;
                return false;
            }
            for (int i = 0; i < 3; i++) {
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
            state = State::Ready;
            lastError.clear();
            return true;
        } catch (winrt::hresult_error const& e) {
            lastError = e.message().c_str();
            state = (e.code() == DXGI_ERROR_UNSUPPORTED || e.code() == E_INVALIDARG) ? State::Incompatible : State::Error;
            Reset();
            if (state == State::Incompatible) state = State::Incompatible;
            return false;
        }
    }

    ID3D11ShaderResourceView* Run(ID3D11Device* d, ID3D11DeviceContext* c, ID3D11ShaderResourceView* in,
                                  ID3D11Buffer* cb, UINT nw, UINT nh) {
        if (state == State::Incompatible || state == State::Error) return nullptr;
        if (state != State::Ready && !Init(d)) return nullptr;
        if (nw != w || nh != h) {
            w = nw; h = nh;
            for (int i = 0; i < 2; i++) {
                Tex(d, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, sb[i], ub[i]);
                Tex(d, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, sc[i], uc[i]);
            }
            Tex(d, w * 2, h * 2, outputFormat, sy, uy);
        }
        if (pending) {
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{}; UINT64 a = 0, b = 0;
            if (c->GetData(dis.get(), &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
                c->GetData(t0.get(), &a, sizeof(a), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
                c->GetData(t1.get(), &b, sizeof(b), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK) {
                if (!dj.Disjoint && dj.Frequency) ms = (b - a) * 1000.0 / dj.Frequency;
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
        ID3D11ShaderResourceView* b[] = {sb[0].get(), sb[1].get()}, *cc[] = {sc[0].get(), sc[1].get()};
        ID3D11UnorderedAccessView* bu[] = {ub[0].get(), ub[1].get()}, *cu[] = {uc[0].get(), uc[1].get()}, *yu = uy.get();
        pass(0, &in, 1, bu, 2);
        pass(1, b, 2, cu, 2);
        pass(2, cc, 2, &yu, 1);
        if (measure) { c->End(t1.get()); c->End(dis.get()); pending = true; }
        return sy.get();
    }
};
