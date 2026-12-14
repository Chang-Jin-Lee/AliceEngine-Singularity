// SPDX-License-Identifier: MIT
// Render/Renderer.cpp — D3D11 로 Play::Frame 을 그린다. 설계는 Renderer.h 머리말.
//
// 화면 구성:
//   1. 4x MSAA 색 + 깊이 대상에 기본 도형을 그린다 (반램버트 + 반구 앰비언트 + 거리 안개)
//   2. 백버퍼로 해상(resolve)
//   3. HUD 글자: GDI 로 문자열을 통째로 래스터해 텍스처로 캐시하고 화면 사각형으로 그린다.
//      글리프 아틀라스보다 단순하고, 한글 조합·커닝을 OS 가 해 준다. 문자열이 자주 바뀌는
//      숫자 HUD 는 캐시가 늘어나므로 오래 안 쓴 항목을 버린다.
#include "Render/Renderer.h"

#include "Asset/Gltf.h"
#include "Asset/Pose.h"

#include "Foundation/Log.h"
#include "Foundation/StringUtil.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <unordered_map>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace alice::render {
namespace {

using math::Mat4;
using math::Vec3;
using math::Vec4;

constexpr UINT kMsaa = 4;

struct Vertex {
    float px, py, pz;
    float nx, ny, nz;
};

struct MeshData {
    std::vector<Vertex> vertices;
    std::vector<u32> indices;
};

// ── 단위 도형 (1m). 원기둥·원뿔은 높이 1, 가운데가 원점 ────────────────────
void AddQuad(MeshData& m, Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec3 n) {
    const u32 base = static_cast<u32>(m.vertices.size());
    for (const Vec3& p : {a, b, c, d}) m.vertices.push_back({p.x, p.y, p.z, n.x, n.y, n.z});
    m.indices.insert(m.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
}

MeshData MakeCube() {
    MeshData m;
    const float h = 0.5f;
    // 왼손 좌표계, 시계 방향이 앞면.
    AddQuad(m, {-h, -h, -h}, {-h, h, -h}, {h, h, -h}, {h, -h, -h}, {0, 0, -1});   // -Z
    AddQuad(m, {h, -h, h}, {h, h, h}, {-h, h, h}, {-h, -h, h}, {0, 0, 1});       // +Z
    AddQuad(m, {-h, -h, h}, {-h, h, h}, {-h, h, -h}, {-h, -h, -h}, {-1, 0, 0});  // -X
    AddQuad(m, {h, -h, -h}, {h, h, -h}, {h, h, h}, {h, -h, h}, {1, 0, 0});       // +X
    AddQuad(m, {-h, h, -h}, {-h, h, h}, {h, h, h}, {h, h, -h}, {0, 1, 0});       // +Y
    AddQuad(m, {-h, -h, h}, {-h, -h, -h}, {h, -h, -h}, {h, -h, h}, {0, -1, 0});  // -Y
    return m;
}

MeshData MakePlane() {
    MeshData m;
    AddQuad(m, {-0.5f, 0, -0.5f}, {-0.5f, 0, 0.5f}, {0.5f, 0, 0.5f}, {0.5f, 0, -0.5f}, {0, 1, 0});
    return m;
}

MeshData MakeSphere(int slices = 32, int stacks = 20) {
    MeshData m;
    for (int i = 0; i <= stacks; ++i) {
        const float phi = math::kPi * static_cast<float>(i) / static_cast<float>(stacks);
        for (int j = 0; j <= slices; ++j) {
            const float th = 2 * math::kPi * static_cast<float>(j) / static_cast<float>(slices);
            const Vec3 n{std::sin(phi) * std::cos(th), std::cos(phi), std::sin(phi) * std::sin(th)};
            m.vertices.push_back({n.x * 0.5f, n.y * 0.5f, n.z * 0.5f, n.x, n.y, n.z});
        }
    }
    for (int i = 0; i < stacks; ++i) {
        for (int j = 0; j < slices; ++j) {
            const u32 a = static_cast<u32>(i * (slices + 1) + j), b = a + static_cast<u32>(slices + 1);
            m.indices.insert(m.indices.end(), {a, a + 1, b, a + 1, b + 1, b});
        }
    }
    return m;
}

MeshData MakeCylinder(float topRadius, int slices = 40) {
    MeshData m;
    const float r0 = 0.5f, r1 = topRadius;
    const float slope = r0 - r1;   // 원뿔이면 옆면 법선이 위로 기운다
    for (int j = 0; j <= slices; ++j) {
        const float th = 2 * math::kPi * static_cast<float>(j) / static_cast<float>(slices);
        const float c = std::cos(th), s = std::sin(th);
        const Vec3 n = math::Normalize({c, slope, s});
        m.vertices.push_back({c * r0, -0.5f, s * r0, n.x, n.y, n.z});
        m.vertices.push_back({c * r1, 0.5f, s * r1, n.x, n.y, n.z});
    }
    for (int j = 0; j < slices; ++j) {
        const u32 a = static_cast<u32>(j * 2);
        m.indices.insert(m.indices.end(), {a, a + 1, a + 2, a + 1, a + 3, a + 2});
    }
    auto cap = [&](float y, float r, float ny) {
        if (r <= 0) return;
        const u32 center = static_cast<u32>(m.vertices.size());
        m.vertices.push_back({0, y, 0, 0, ny, 0});
        for (int j = 0; j <= slices; ++j) {
            const float th = 2 * math::kPi * static_cast<float>(j) / static_cast<float>(slices);
            m.vertices.push_back({std::cos(th) * r, y, std::sin(th) * r, 0, ny, 0});
        }
        for (int j = 0; j < slices; ++j) {
            const u32 a = center + 1 + static_cast<u32>(j);
            if (ny > 0) m.indices.insert(m.indices.end(), {center, a + 1, a});
            else m.indices.insert(m.indices.end(), {center, a, a + 1});
        }
    };
    cap(0.5f, r1, 1);
    cap(-0.5f, r0, -1);
    return m;
}

const char* kSceneHlsl = R"(
cbuffer Frame : register(b0) {
    row_major float4x4 viewProj;
    float4 lightDir;      // xyz: 빛이 가는 방향
    float4 lightColor;    // rgb * intensity
    float4 ambient;
    float4 cameraPos;
    float4 fog;           // x: start, y: end, rgb in fogColor
    float4 fogColor;
};
cbuffer Object : register(b1) {
    row_major float4x4 world;
    float4 color;
};
struct VSIn { float3 pos : POSITION; float3 nrm : NORMAL; };
struct VSOut { float4 pos : SV_Position; float3 wpos : TEXCOORD0; float3 nrm : TEXCOORD1; };
VSOut VSMain(VSIn i) {
    VSOut o;
    float4 w = mul(float4(i.pos, 1), world);
    o.wpos = w.xyz;
    o.pos = mul(w, viewProj);
    // 비균등 스케일에서도 법선이 맞도록 역전치 대신 근사: 스케일 축으로 나눈 뒤 정규화.
    float3 sx = world[0].xyz, sy = world[1].xyz, sz = world[2].xyz;
    float3 n = i.nrm.x * sx / max(dot(sx, sx), 1e-6) + i.nrm.y * sy / max(dot(sy, sy), 1e-6)
             + i.nrm.z * sz / max(dot(sz, sz), 1e-6);
    o.nrm = normalize(n);
    return o;
}
float3 ToLinear(float3 c) { return pow(max(c, 0), 2.2); }
float4 PSMain(VSOut i) : SV_Target {
    float3 n = normalize(i.nrm);
    float3 L = normalize(-lightDir.xyz);
    float ndl = dot(n, L);
    float diffuse = saturate(ndl * 0.5 + 0.5);    // 반램버트: 그림자 쪽도 형태가 읽힌다
    diffuse = diffuse * diffuse;
    float3 albedo = ToLinear(color.rgb);
    float hemi = n.y * 0.5 + 0.5;
    float3 amb = ToLinear(ambient.rgb) * lerp(0.55, 1.0, hemi);
    float3 V = normalize(cameraPos.xyz - i.wpos);
    float3 H = normalize(L + V);
    float spec = pow(saturate(dot(n, H)), 48) * 0.18 * saturate(ndl * 4);
    float rim = pow(1 - saturate(dot(n, V)), 3) * 0.12;
    float3 lit = albedo * (amb + ToLinear(lightColor.rgb) * diffuse) + spec + rim * albedo;
    float d = length(cameraPos.xyz - i.wpos);
    float f = saturate((d - fog.x) / max(fog.y - fog.x, 1e-3));
    lit = lerp(lit, ToLinear(fogColor.rgb), f);
    return float4(pow(lit, 1.0 / 2.2), color.a);
}
)";

const char* kTextHlsl = R"(
cbuffer Quad : register(b0) {
    float4 rect;     // x, y, w, h  (NDC)
    float4 tint;
};
Texture2D tex : register(t0);
SamplerState samp : register(s0);
struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
VSOut VSMain(uint id : SV_VertexID) {
    float2 uv = float2(id & 1, id >> 1);
    VSOut o;
    o.pos = float4(rect.x + uv.x * rect.z, rect.y - uv.y * rect.w, 0, 1);
    o.uv = uv;
    return o;
}
float4 PSMain(VSOut i) : SV_Target {
    float a = tex.Sample(samp, i.uv).r * tint.a;
    return float4(tint.rgb * a, a);   // 미리 곱한 알파
}
)";

struct FrameCB {
    Mat4 viewProj;
    Vec4 lightDir, lightColor, ambient, cameraPos, fog, fogColor;
};
struct ObjectCB {
    Mat4 world;
    Vec4 color;
};

// 모델(glTF/VRM): 텍스처 × 기본색 × 틴트. 조명은 기본 도형과 같은 반램버트 + 반구 앰비언트에
// 캐릭터가 납작해 보이지 않게 그림자 쪽을 덜 어둡게(툰 쪽으로) 눌렀다.
const char* kMeshHlsl = R"(
cbuffer Frame : register(b0) {
    row_major float4x4 viewProj;
    float4 lightDir;
    float4 lightColor;
    float4 ambient;
    float4 cameraPos;
    float4 fog;
    float4 fogColor;
};
cbuffer Object : register(b1) {
    row_major float4x4 world;
    float4 color;
    float4 params;   // x: 0 불투명 1 마스크 2 반투명, y: 컷오프, z: 텍스처 있음
};
Texture2D tex : register(t0);
SamplerState samp : register(s0);
struct VSIn { float3 pos : POSITION; float3 nrm : NORMAL; float2 uv : TEXCOORD0; };
struct VSOut { float4 pos : SV_Position; float3 wpos : TEXCOORD0; float3 nrm : TEXCOORD1; float2 uv : TEXCOORD2; };
VSOut VSMain(VSIn i) {
    VSOut o;
    float4 w = mul(float4(i.pos, 1), world);
    o.wpos = w.xyz;
    o.pos = mul(w, viewProj);
    float3 sx = world[0].xyz, sy = world[1].xyz, sz = world[2].xyz;
    o.nrm = normalize(i.nrm.x * sx / max(dot(sx, sx), 1e-6) + i.nrm.y * sy / max(dot(sy, sy), 1e-6)
                    + i.nrm.z * sz / max(dot(sz, sz), 1e-6));
    o.uv = i.uv;
    return o;
}
float3 ToLinear(float3 c) { return pow(max(c, 0), 2.2); }
float4 PSMain(VSOut i, bool front : SV_IsFrontFace) : SV_Target {
    float4 albedo = color;
    if (params.z > 0.5) albedo *= tex.Sample(samp, i.uv);
    if (params.x > 0.5 && params.x < 1.5) clip(albedo.a - params.y);
    float3 n = normalize(i.nrm) * (front ? 1 : -1);
    float3 L = normalize(-lightDir.xyz);
    float ndl = dot(n, L);
    float diffuse = smoothstep(-0.25, 0.35, ndl) * 0.55 + 0.45;   // 툰 쪽 계단 — 얼굴이 얼룩지지 않게
    float hemi = n.y * 0.5 + 0.5;
    float3 amb = ToLinear(ambient.rgb) * lerp(0.7, 1.0, hemi);
    float3 lit = ToLinear(albedo.rgb) * (amb * 0.6 + ToLinear(lightColor.rgb) * diffuse * 0.75);
    float d = length(cameraPos.xyz - i.wpos);
    lit = lerp(lit, ToLinear(fogColor.rgb), saturate((d - fog.x) / max(fog.y - fog.x, 1e-3)));
    float a = params.x > 1.5 ? albedo.a : 1;
    return float4(pow(lit, 1.0 / 2.2) * a, a);   // 미리 곱한 알파
}
)";

struct MeshCB {
    Mat4 world;
    Vec4 color;
    Vec4 params;
};

struct GpuModel {
    struct Part {
        ComPtr<ID3D11Buffer> vb, ib;
        UINT indexCount = 0;
        UINT vertexCount = 0;
        i32 material = -1;
        usize primitive = 0;   ///< asset::Model::primitives 의 인덱스(빈 프리미티브는 건너뛰므로 part 순서와 다르다)
    };
    /// 스킨 모델만: 매 프레임 다시 스키닝하려고 CPU 쪽 모델(바인드 정점·스켈레톤)을 들고 있다.
    /// 비스킨 모델은 비어 있고 정점 버퍼는 IMMUTABLE 이다.
    std::shared_ptr<const asset::Model> cpu;
    /// 정점 버퍼에 지금 포즈 결과가 들어 있는가. 같은 모델을 포즈 없이 그릴 때 구운 정점으로 되돌린다.
    bool posed = false;
    struct Material {
        ComPtr<ID3D11ShaderResourceView> srv;
        Vec4 baseColor{1, 1, 1, 1};
        asset::AlphaMode alpha = asset::AlphaMode::Opaque;
        float cutoff = 0.5f;
    };
    std::vector<Part> parts;
    std::vector<Material> materials;
    bool failed = false;
};

struct QuadCB {
    Vec4 rect, tint;
};

struct GpuMesh {
    ComPtr<ID3D11Buffer> vb, ib;
    UINT indexCount = 0;
};

struct TextEntry {
    ComPtr<ID3D11ShaderResourceView> srv;
    int w = 0, h = 0;
    u64 lastUsed = 0;
};

std::wstring Widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<usize>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

Diagnostic HrError(const char* what, HRESULT hr) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "0x%08lX", static_cast<unsigned long>(hr));
    return MakeError("render.d3d11.failed", Fmt("{} 실패 (HRESULT {})", what, buf),
                     "그래픽 드라이버를 업데이트하거나, 원격 데스크톱이면 로컬 세션에서 실행하라. "
                     "그래도 안 되면 alice play 로 헤드리스 판정은 할 수 있다");
}

} // namespace

struct Renderer::Impl {
    HWND hwnd = nullptr;
    int width = 0, height = 0;
    bool vsync = true;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<IDXGISwapChain1> swap;          // 오프스크린이면 비어 있다
    ComPtr<ID3D11Texture2D> offscreen;     // 오프스크린 백버퍼
    ComPtr<ID3D11Texture2D> msaaColor, depth;
    ComPtr<ID3D11RenderTargetView> msaaRtv, backRtv;
    ComPtr<ID3D11DepthStencilView> dsv;

    ComPtr<ID3D11VertexShader> sceneVs, textVs;
    ComPtr<ID3D11PixelShader> scenePs, textPs;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11Buffer> frameCb, objectCb, quadCb;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11DepthStencilState> depthOn, depthOff;
    ComPtr<ID3D11BlendState> opaque, premul;
    ComPtr<ID3D11SamplerState> sampler;
    std::map<std::string, GpuMesh, std::less<>> meshes;
    std::map<std::string, GpuModel, std::less<>> models;
    std::vector<std::vector<std::vector<asset::ModelVertex>>> poseScratch;   ///< DrawMesh 별 → 프리미티브 별 정점. 프레임 사이에 용량을 재사용한다
    std::vector<char> poseReady;
    std::set<std::string, std::less<>> warnedPoses;
    ComPtr<ID3D11VertexShader> meshVs;
    ComPtr<ID3D11PixelShader> meshPs;
    ComPtr<ID3D11InputLayout> meshLayout;
    ComPtr<ID3D11Buffer> meshCb;
    ComPtr<ID3D11SamplerState> samplerWrap;
    ComPtr<ID3D11DepthStencilState> depthRead;
    ComPtr<IWICImagingFactory> wic;

    std::unordered_map<std::string, TextEntry> textCache;
    u64 frameIndex = 0;

    HDC textDc = nullptr;
    std::map<int, HFONT> fonts;

    RendererStats stats;

    ~Impl() {
        for (auto& [_, f] : fonts) DeleteObject(f);
        if (textDc) DeleteDC(textDc);
    }

    Status Init() {
        UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, 3,
                                       D3D11_SDK_VERSION, &device, nullptr, &ctx);
        if (FAILED(hr)) {
            // 하드웨어가 없으면(가상 머신·원격) WARP 소프트웨어 래스터로라도 띄운다.
            hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, 3,
                                   D3D11_SDK_VERSION, &device, nullptr, &ctx);
            if (FAILED(hr)) return HrError("D3D11CreateDevice", hr);
            ALICE_LOG_WARN("render", "render.device.warp").Msg("하드웨어 장치가 없어 WARP 로 그린다");
        }
        if (!hwnd) {
            if (Status s = CreateTargets(); !s) return s;
            if (Status s = CreatePipelines(); !s) return s;
            CreateMeshesAndText();
            return Status::Ok();
        }
        ComPtr<IDXGIDevice> dxgiDevice;
        device.As(&dxgiDevice);
        ComPtr<IDXGIAdapter> adapter;
        dxgiDevice->GetAdapter(&adapter);
        ComPtr<IDXGIFactory2> factory;
        adapter->GetParent(IID_PPV_ARGS(&factory));

        DXGI_SWAP_CHAIN_DESC1 sd{};
        sd.Width = static_cast<UINT>(width);
        sd.Height = static_cast<UINT>(height);
        sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 2;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        hr = factory->CreateSwapChainForHwnd(device.Get(), hwnd, &sd, nullptr, nullptr, &swap);
        if (FAILED(hr)) return HrError("CreateSwapChainForHwnd", hr);
        factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);

        if (Status s = CreateTargets(); !s) return s;
        if (Status s = CreatePipelines(); !s) return s;
        CreateMeshesAndText();
        return Status::Ok();
    }

    void CreateMeshesAndText() {
        meshes["cube"] = Upload(MakeCube());
        meshes["plane"] = Upload(MakePlane());
        meshes["sphere"] = Upload(MakeSphere());
        meshes["cylinder"] = Upload(MakeCylinder(0.5f));
        meshes["cone"] = Upload(MakeCylinder(0.0f));

        textDc = CreateCompatibleDC(nullptr);
    }

    ComPtr<ID3D11Texture2D> BackBuffer() {
        if (!swap) return offscreen;
        ComPtr<ID3D11Texture2D> back;
        swap->GetBuffer(0, IID_PPV_ARGS(&back));
        return back;
    }

    Status CreateTargets() {
        backRtv.Reset(); msaaRtv.Reset(); dsv.Reset(); msaaColor.Reset(); depth.Reset();
        HRESULT hr = S_OK;
        if (!swap) {
            D3D11_TEXTURE2D_DESC od{};
            od.Width = static_cast<UINT>(width);
            od.Height = static_cast<UINT>(height);
            od.MipLevels = 1;
            od.ArraySize = 1;
            od.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            od.SampleDesc.Count = 1;
            od.Usage = D3D11_USAGE_DEFAULT;
            od.BindFlags = D3D11_BIND_RENDER_TARGET;
            offscreen.Reset();
            hr = device->CreateTexture2D(&od, nullptr, &offscreen);
            if (FAILED(hr)) return HrError("오프스크린 백버퍼", hr);
        }
        ComPtr<ID3D11Texture2D> back = BackBuffer();
        if (!back) return HrError("GetBuffer", E_FAIL);
        hr = device->CreateRenderTargetView(back.Get(), nullptr, &backRtv);
        if (FAILED(hr)) return HrError("백버퍼 RTV", hr);

        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(width);
        td.Height = static_cast<UINT>(height);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = kMsaa;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET;
        hr = device->CreateTexture2D(&td, nullptr, &msaaColor);
        if (FAILED(hr)) return HrError("MSAA 색 버퍼", hr);
        device->CreateRenderTargetView(msaaColor.Get(), nullptr, &msaaRtv);

        td.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        hr = device->CreateTexture2D(&td, nullptr, &depth);
        if (FAILED(hr)) return HrError("깊이 버퍼", hr);
        device->CreateDepthStencilView(depth.Get(), nullptr, &dsv);
        return Status::Ok();
    }

    Status Compile(const char* src, const char* entry, const char* target, ComPtr<ID3DBlob>& out) {
        ComPtr<ID3DBlob> errors;
        const HRESULT hr = D3DCompile(src, std::strlen(src), "alice", nullptr, nullptr, entry, target,
                                      D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &out, &errors);
        if (FAILED(hr)) {
            std::string msg = errors ? std::string(static_cast<const char*>(errors->GetBufferPointer()),
                                                   errors->GetBufferSize())
                                     : std::string("?");
            return MakeError("render.shader.compile", Fmt("셰이더 {} 컴파일 실패: {}", entry, msg),
                             "Engine/Render/Renderer.cpp 의 HLSL 을 고쳐라");
        }
        return Status::Ok();
    }

    ComPtr<ID3D11Buffer> MakeCb(UINT size) {
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = (size + 15) & ~15u;
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        ComPtr<ID3D11Buffer> b;
        device->CreateBuffer(&bd, nullptr, &b);
        return b;
    }

    Status CreatePipelines() {
        ComPtr<ID3DBlob> vs, ps, tvs, tps;
        if (Status s = Compile(kSceneHlsl, "VSMain", "vs_5_0", vs); !s) return s;
        if (Status s = Compile(kSceneHlsl, "PSMain", "ps_5_0", ps); !s) return s;
        if (Status s = Compile(kTextHlsl, "VSMain", "vs_5_0", tvs); !s) return s;
        if (Status s = Compile(kTextHlsl, "PSMain", "ps_5_0", tps); !s) return s;
        ComPtr<ID3DBlob> mvs, mps;
        if (Status s = Compile(kMeshHlsl, "VSMain", "vs_5_0", mvs); !s) return s;
        if (Status s = Compile(kMeshHlsl, "PSMain", "ps_5_0", mps); !s) return s;
        device->CreateVertexShader(mvs->GetBufferPointer(), mvs->GetBufferSize(), nullptr, &meshVs);
        device->CreatePixelShader(mps->GetBufferPointer(), mps->GetBufferSize(), nullptr, &meshPs);
        const D3D11_INPUT_ELEMENT_DESC mil[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        device->CreateInputLayout(mil, 3, mvs->GetBufferPointer(), mvs->GetBufferSize(), &meshLayout);
        meshCb = MakeCb(sizeof(MeshCB));
        device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &sceneVs);
        device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &scenePs);
        device->CreateVertexShader(tvs->GetBufferPointer(), tvs->GetBufferSize(), nullptr, &textVs);
        device->CreatePixelShader(tps->GetBufferPointer(), tps->GetBufferSize(), nullptr, &textPs);
        const D3D11_INPUT_ELEMENT_DESC il[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        device->CreateInputLayout(il, 2, vs->GetBufferPointer(), vs->GetBufferSize(), &layout);
        frameCb = MakeCb(sizeof(FrameCB));
        objectCb = MakeCb(sizeof(ObjectCB));
        quadCb = MakeCb(sizeof(QuadCB));

        D3D11_RASTERIZER_DESC rd{};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;   // 음수 스케일·평면을 양면으로 — 기본 도형 수가 적어 비용이 작다
        rd.DepthClipEnable = TRUE;
        rd.MultisampleEnable = TRUE;
        device->CreateRasterizerState(&rd, &raster);

        D3D11_DEPTH_STENCIL_DESC dd{};
        dd.DepthEnable = TRUE;
        dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        dd.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
        device->CreateDepthStencilState(&dd, &depthOn);
        dd.DepthEnable = FALSE;
        dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        device->CreateDepthStencilState(&dd, &depthOff);

        D3D11_BLEND_DESC bd{};
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        device->CreateBlendState(&bd, &opaque);
        bd.RenderTarget[0].BlendEnable = TRUE;
        bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
        bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        device->CreateBlendState(&bd, &premul);

        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        device->CreateSamplerState(&sd, &sampler);
        sd.Filter = D3D11_FILTER_ANISOTROPIC;
        sd.MaxAnisotropy = 8;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        device->CreateSamplerState(&sd, &samplerWrap);
        D3D11_DEPTH_STENCIL_DESC rd2{};
        rd2.DepthEnable = TRUE;
        rd2.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        rd2.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
        device->CreateDepthStencilState(&rd2, &depthRead);
        return Status::Ok();
    }

    GpuMesh Upload(const MeshData& m) {
        GpuMesh g;
        D3D11_BUFFER_DESC bd{};
        bd.Usage = D3D11_USAGE_IMMUTABLE;
        bd.ByteWidth = static_cast<UINT>(m.vertices.size() * sizeof(Vertex));
        bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA init{m.vertices.data(), 0, 0};
        device->CreateBuffer(&bd, &init, &g.vb);
        bd.ByteWidth = static_cast<UINT>(m.indices.size() * sizeof(u32));
        bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
        init.pSysMem = m.indices.data();
        device->CreateBuffer(&bd, &init, &g.ib);
        g.indexCount = static_cast<UINT>(m.indices.size());
        return g;
    }

    template <typename T>
    void Upload(ID3D11Buffer* b, const T& data) {
        D3D11_MAPPED_SUBRESOURCE ms;
        if (SUCCEEDED(ctx->Map(b, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
            std::memcpy(ms.pData, &data, sizeof(T));
            ctx->Unmap(b, 0);
        }
    }

    HFONT Font(int px) {
        auto it = fonts.find(px);
        if (it != fonts.end()) return it->second;
        HFONT f = CreateFontW(-px, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Malgun Gothic");
        fonts[px] = f;
        return f;
    }

    const TextEntry* TextTexture(const std::string& text, int px) {
        const std::string key = text + "\x1f" + std::to_string(px);
        auto it = textCache.find(key);
        if (it != textCache.end()) {
            it->second.lastUsed = frameIndex;
            return &it->second;
        }
        const std::wstring w = Widen(text);
        SelectObject(textDc, Font(px));
        SIZE size{};
        GetTextExtentPoint32W(textDc, w.c_str(), static_cast<int>(w.size()), &size);
        const int tw = std::max(1, static_cast<int>(size.cx) + 4), th = std::max(1, static_cast<int>(size.cy) + 4);

        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = tw;
        bi.bmiHeader.biHeight = -th;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        HBITMAP bmp = CreateDIBSection(textDc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bmp) return nullptr;
        HGDIOBJ old = SelectObject(textDc, bmp);
        std::memset(bits, 0, static_cast<usize>(tw) * static_cast<usize>(th) * 4);
        SetBkMode(textDc, TRANSPARENT);
        SetTextColor(textDc, RGB(255, 255, 255));
        TextOutW(textDc, 2, 2, w.c_str(), static_cast<int>(w.size()));
        GdiFlush();

        std::vector<u8> alpha(static_cast<usize>(tw) * static_cast<usize>(th));
        const u8* src = static_cast<const u8*>(bits);
        for (usize i = 0; i < alpha.size(); ++i) {
            alpha[i] = std::max({src[i * 4], src[i * 4 + 1], src[i * 4 + 2]});
        }
        SelectObject(textDc, old);
        DeleteObject(bmp);

        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(tw);
        td.Height = static_cast<UINT>(th);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init{alpha.data(), static_cast<UINT>(tw), 0};
        ComPtr<ID3D11Texture2D> tex;
        if (FAILED(device->CreateTexture2D(&td, &init, &tex))) return nullptr;
        TextEntry e;
        device->CreateShaderResourceView(tex.Get(), nullptr, &e.srv);
        e.w = tw;
        e.h = th;
        e.lastUsed = frameIndex;
        return &(textCache[key] = std::move(e));
    }

    void EvictText() {
        if (textCache.size() < 256) return;
        for (auto it = textCache.begin(); it != textCache.end();) {
            if (frameIndex - it->second.lastUsed > 120) it = textCache.erase(it);
            else ++it;
        }
    }

    void DrawQuad(const TextEntry& e, float x, float y, Vec4 tint) {
        QuadCB q;
        q.rect = {x / static_cast<float>(width) * 2 - 1, 1 - y / static_cast<float>(height) * 2,
                  static_cast<float>(e.w) / static_cast<float>(width) * 2,
                  static_cast<float>(e.h) / static_cast<float>(height) * 2};
        q.tint = tint;
        Upload(quadCb.Get(), q);
        ctx->PSSetShaderResources(0, 1, e.srv.GetAddressOf());
        ctx->Draw(4, 0);
        ++stats.textQuads;
    }

    /// PNG/JPEG 바이트 → 밉맵이 있는 RGBA 텍스처. WIC(Windows 기본)로 디코드한다.
    ComPtr<ID3D11ShaderResourceView> LoadTexture(const asset::ModelImage& img) {
        if (img.bytes.empty()) return nullptr;
        if (!wic) {
            CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return nullptr;
        }
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> conv;
        if (FAILED(wic->CreateStream(&stream))) return nullptr;
        if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(img.bytes.data()), static_cast<DWORD>(img.bytes.size())))) return nullptr;
        if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder))) return nullptr;
        if (FAILED(decoder->GetFrame(0, &frame))) return nullptr;
        if (FAILED(wic->CreateFormatConverter(&conv))) return nullptr;
        if (FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0,
                                    WICBitmapPaletteTypeCustom))) return nullptr;
        UINT w = 0, h = 0;
        conv->GetSize(&w, &h);
        if (!w || !h || w > 16384 || h > 16384) return nullptr;
        std::vector<u8> pixels(static_cast<usize>(w) * h * 4);
        if (FAILED(conv->CopyPixels(nullptr, w * 4, static_cast<UINT>(pixels.size()), pixels.data()))) return nullptr;

        D3D11_TEXTURE2D_DESC td{};
        td.Width = w;
        td.Height = h;
        td.MipLevels = 0;   // 전체 밉 체인 — 화면에서 작게 보일 때 반짝임을 막는다
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        ComPtr<ID3D11Texture2D> tex;
        if (FAILED(device->CreateTexture2D(&td, nullptr, &tex))) return nullptr;
        ctx->UpdateSubresource(tex.Get(), 0, nullptr, pixels.data(), w * 4, 0);
        ComPtr<ID3D11ShaderResourceView> srv;
        if (FAILED(device->CreateShaderResourceView(tex.Get(), nullptr, &srv))) return nullptr;
        ctx->GenerateMips(srv.Get());
        return srv;
    }

    GpuModel& Model(const std::string& path) {
        auto it = models.find(path);
        if (it != models.end()) return it->second;
        GpuModel& gm = models[path];
        auto r = asset::LoadModel(path);
        if (!r) {
            gm.failed = true;
            ALICE_LOG_ERROR("render", "render.model.load_failed")
                .Msg(r.Error().message)
                .F("path", path)
                .F("code", r.Error().code);
            return gm;
        }
        const asset::Model& m = r.Value();
        std::vector<ComPtr<ID3D11ShaderResourceView>> images(m.images.size());
        for (const asset::ModelMaterial& mat : m.materials) {
            GpuModel::Material g;
            g.baseColor = mat.baseColor;
            g.alpha = mat.alpha;
            g.cutoff = mat.alphaCutoff;
            if (mat.image >= 0 && static_cast<usize>(mat.image) < images.size()) {
                auto& slot = images[static_cast<usize>(mat.image)];
                if (!slot) slot = LoadTexture(m.images[static_cast<usize>(mat.image)]);
                g.srv = slot;
            }
            gm.materials.push_back(std::move(g));
        }
        // 스킨 모델은 매 프레임 포즈로 다시 스키닝해 올리므로 정점 버퍼를 DYNAMIC 으로 만든다(MON-09 설계 6).
        // 처음 내용은 로드 때 구운 정점이라 포즈 없이 그리면 MON-08 과 같다.
        const bool skinned = !m.skeleton.joints.empty();
        for (usize pi = 0; pi < m.primitives.size(); ++pi) {
            const asset::ModelPrimitive& p = m.primitives[pi];
            if (p.vertices.empty() || p.indices.empty()) continue;
            GpuModel::Part part;
            D3D11_BUFFER_DESC bd{};
            bd.Usage = skinned ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_IMMUTABLE;
            bd.CPUAccessFlags = skinned ? D3D11_CPU_ACCESS_WRITE : 0;
            bd.ByteWidth = static_cast<UINT>(p.vertices.size() * sizeof(asset::ModelVertex));
            bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            D3D11_SUBRESOURCE_DATA init{p.vertices.data(), 0, 0};
            device->CreateBuffer(&bd, &init, &part.vb);
            bd.Usage = D3D11_USAGE_IMMUTABLE;
            bd.CPUAccessFlags = 0;
            bd.ByteWidth = static_cast<UINT>(p.indices.size() * sizeof(u32));
            bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
            init.pSysMem = p.indices.data();
            device->CreateBuffer(&bd, &init, &part.ib);
            part.indexCount = static_cast<UINT>(p.indices.size());
            part.vertexCount = static_cast<UINT>(p.vertices.size());
            part.material = p.material;
            part.primitive = pi;
            gm.parts.push_back(std::move(part));
        }
        ALICE_LOG_INFO("render", "render.model.loaded")
            .Msg("모델을 읽었다")
            .F("path", path)
            .F("triangles", static_cast<u64>(m.triangleCount))
            .F("parts", static_cast<u64>(gm.parts.size()))
            .F("joints", static_cast<u64>(m.skeleton.joints.size()));
        if (skinned) gm.cpu = std::make_shared<const asset::Model>(std::move(r.Value()));
        return gm;
    }

    /// 정점 버퍼 하나를 통째로 덮어쓴다. WRITE_DISCARD 라 앞서 같은 버퍼로 낸 그리기는 옛 내용을 그대로 쓴다
    /// (드라이버가 새 메모리를 준다) — 그래서 같은 모델을 쓰는 두 액터가 한 프레임에 다른 포즈를 가질 수 있다.
    void WriteVertices(ID3D11Buffer* vb, const std::vector<asset::ModelVertex>& src, UINT capacity) {
        D3D11_MAPPED_SUBRESOURCE ms;
        if (FAILED(ctx->Map(vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) return;
        const usize n = std::min<usize>(src.size(), capacity);
        std::memcpy(ms.pData, src.data(), n * sizeof(asset::ModelVertex));
        ctx->Unmap(vb, 0);
    }

    /// 스킨 모델의 정점 버퍼를 이 DrawMesh 의 내용으로 맞춘다. posed 가 null 이면 로드 때 구운 정적 정점.
    void PrepareSkinned(GpuModel& gm, const std::vector<std::vector<asset::ModelVertex>>* posed) {
        if (!gm.cpu) return;
        if (!posed && !gm.posed) return;   // 이미 정적 정점이 들어 있다
        for (const GpuModel::Part& part : gm.parts) {
            const std::vector<asset::ModelVertex>& src =
                posed && part.primitive < posed->size() ? (*posed)[part.primitive]
                                                        : gm.cpu->primitives[part.primitive].vertices;
            WriteVertices(part.vb.Get(), src, part.vertexCount);
        }
        gm.posed = posed != nullptr;
    }

    /// 프레임마다 DrawMesh 하나당 한 번 포즈를 계산해 둔다. 두 패스(불투명·반투명)가 같은 결과를 쓴다.
    /// 이 프레임의 i 번째 DrawMesh 에 포즈가 있으면 poseReady[i] 가 참이고 정점은 poseScratch[i] 다.
    void ComputePoses(const play::Frame& f) {
        poseScratch.resize(f.meshes.size());
        poseReady.assign(f.meshes.size(), 0);
        for (usize i = 0; i < f.meshes.size(); ++i) {
            const play::DrawMesh& dm = f.meshes[i];
            if (dm.pose.empty()) continue;
            GpuModel& gm = Model(dm.asset);
            if (gm.failed || !gm.cpu) continue;   // 비스킨 모델에는 포즈가 의미 없다 → 정적
            const std::vector<Vec4> rot = asset::ProceduralPose(gm.cpu->skeleton, dm.pose, dm.poseTime);
            if (rot.empty()) {
                if (warnedPoses.insert(dm.pose).second) {
                    ALICE_LOG_WARN("render", "render.pose.unknown")
                        .Msg("알 수 없는 포즈 이름이라 정적으로 그린다 (idle | walk | wave)")
                        .F("pose", dm.pose)
                        .F("path", dm.asset);
                }
                continue;
            }
            asset::SkinPose(*gm.cpu, rot, poseScratch[i]);
            poseReady[i] = 1;
        }
    }

    /// 모델 그리기: 불투명·마스크를 먼저(깊이 씀), 반투명을 나중에(깊이 읽기만, 미리 곱한 알파).
    void DrawModels(const play::Frame& f) {
        if (f.meshes.empty()) return;
        ctx->IASetInputLayout(meshLayout.Get());
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(meshVs.Get(), nullptr, 0);
        ctx->PSSetShader(meshPs.Get(), nullptr, 0);
        ID3D11Buffer* cbs[2] = {frameCb.Get(), meshCb.Get()};
        ctx->VSSetConstantBuffers(0, 2, cbs);
        ctx->PSSetConstantBuffers(0, 2, cbs);
        ctx->PSSetSamplers(0, 1, samplerWrap.GetAddressOf());
        ComputePoses(f);
        for (int pass = 0; pass < 2; ++pass) {
            ctx->OMSetDepthStencilState(pass == 0 ? depthOn.Get() : depthRead.Get(), 0);
            ctx->OMSetBlendState(pass == 0 ? opaque.Get() : premul.Get(), nullptr, 0xffffffff);
            for (usize di = 0; di < f.meshes.size(); ++di) {
                const play::DrawMesh& dm = f.meshes[di];
                GpuModel& gm = Model(dm.asset);
                if (gm.failed) continue;
                bool prepared = false;   // 이 패스에서 그릴 파트가 있을 때만 올린다
                for (const GpuModel::Part& part : gm.parts) {
                    const GpuModel::Material* mat =
                        part.material >= 0 && static_cast<usize>(part.material) < gm.materials.size()
                            ? &gm.materials[static_cast<usize>(part.material)] : nullptr;
                    const asset::AlphaMode mode = mat ? mat->alpha : asset::AlphaMode::Opaque;
                    if ((mode == asset::AlphaMode::Blend) != (pass == 1)) continue;
                    if (!prepared) {
                        PrepareSkinned(gm, poseReady[di] ? &poseScratch[di] : nullptr);
                        prepared = true;
                    }
                    MeshCB cb;
                    cb.world = dm.world;
                    const Vec4 base = mat ? mat->baseColor : Vec4{1, 1, 1, 1};
                    cb.color = {base.x * dm.tint.x, base.y * dm.tint.y, base.z * dm.tint.z, base.w * dm.tint.w};
                    cb.params = {static_cast<float>(mode), mat ? mat->cutoff : 0.5f, mat && mat->srv ? 1.0f : 0.0f, 0};
                    Upload(meshCb.Get(), cb);
                    ID3D11ShaderResourceView* srv = mat ? mat->srv.Get() : nullptr;
                    ctx->PSSetShaderResources(0, 1, &srv);
                    const UINT stride = sizeof(asset::ModelVertex), offset = 0;
                    ctx->IASetVertexBuffers(0, 1, part.vb.GetAddressOf(), &stride, &offset);
                    ctx->IASetIndexBuffer(part.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
                    ctx->DrawIndexed(part.indexCount, 0, 0);
                    ++stats.drawCalls;
                }
            }
        }
        ID3D11ShaderResourceView* none = nullptr;
        ctx->PSSetShaderResources(0, 1, &none);
    }

    void Draw(const play::Frame& f) {
        ++frameIndex;
        stats = {};
        const D3D11_VIEWPORT vp{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
        ctx->RSSetViewports(1, &vp);
        const float clear[4] = {f.camera.clear.x, f.camera.clear.y, f.camera.clear.z, 1};
        ctx->ClearRenderTargetView(msaaRtv.Get(), clear);
        ctx->ClearDepthStencilView(dsv.Get(), D3D11_CLEAR_DEPTH, 1, 0);
        ctx->OMSetRenderTargets(1, msaaRtv.GetAddressOf(), dsv.Get());

        FrameCB fc;
        const float aspect = static_cast<float>(width) / static_cast<float>(std::max(1, height));
        // 화각(fov)은 16:9 기준의 세로 화각이다. 더 좁은 창에서는 가로 화각을 지키고 세로를 넓힌다(Hor+/Vert-)
        // — 아니면 좁은 창에서 양옆의 카트·손님이 잘린다.
        float fov = f.camera.fov;
        constexpr float kDesignAspect = 16.0f / 9.0f;
        if (aspect < kDesignAspect) {
            const float halfV = fov * 0.5f * math::kPi / 180.0f;
            const float halfH = std::atan(std::tan(halfV) * kDesignAspect);
            fov = std::min(150.0f, 2.0f * std::atan(std::tan(halfH) / aspect) * 180.0f / math::kPi);
        }
        fc.viewProj = Mat4::LookAtLH(f.camera.position, f.camera.target, {0, 1, 0}) *
                      Mat4::PerspectiveLH(fov, aspect, f.camera.nearZ, f.camera.farZ);
        const Vec3 ld = math::Normalize(f.light.direction);
        fc.lightDir = {ld.x, ld.y, ld.z, 0};
        fc.lightColor = {f.light.color.x * f.light.intensity, f.light.color.y * f.light.intensity,
                         f.light.color.z * f.light.intensity, 1};
        fc.ambient = f.light.ambient;
        fc.cameraPos = {f.camera.position.x, f.camera.position.y, f.camera.position.z, 1};
        fc.fog = {25, 80, 0, 0};
        fc.fogColor = f.camera.clear;
        Upload(frameCb.Get(), fc);

        ctx->IASetInputLayout(layout.Get());
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(sceneVs.Get(), nullptr, 0);
        ctx->PSSetShader(scenePs.Get(), nullptr, 0);
        ID3D11Buffer* cbs[2] = {frameCb.Get(), objectCb.Get()};
        ctx->VSSetConstantBuffers(0, 2, cbs);
        ctx->PSSetConstantBuffers(0, 2, cbs);
        ctx->RSSetState(raster.Get());
        ctx->OMSetDepthStencilState(depthOn.Get(), 0);
        ctx->OMSetBlendState(opaque.Get(), nullptr, 0xffffffff);

        for (const play::DrawPrimitive& p : f.primitives) {
            auto it = meshes.find(p.shape);
            if (it == meshes.end()) continue;
            ObjectCB oc{p.world, p.color};
            Upload(objectCb.Get(), oc);
            const UINT stride = sizeof(Vertex), offset = 0;
            ctx->IASetVertexBuffers(0, 1, it->second.vb.GetAddressOf(), &stride, &offset);
            ctx->IASetIndexBuffer(it->second.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
            ctx->DrawIndexed(it->second.indexCount, 0, 0);
            ++stats.drawCalls;
        }

        DrawModels(f);

        // 해상 후 백버퍼에 글자를 얹는다.
        ComPtr<ID3D11Texture2D> back = BackBuffer();
        ctx->ResolveSubresource(back.Get(), 0, msaaColor.Get(), 0, DXGI_FORMAT_B8G8R8A8_UNORM);
        ctx->OMSetRenderTargets(1, backRtv.GetAddressOf(), nullptr);
        ctx->OMSetDepthStencilState(depthOff.Get(), 0);
        ctx->OMSetBlendState(premul.Get(), nullptr, 0xffffffff);
        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        ctx->VSSetShader(textVs.Get(), nullptr, 0);
        ctx->PSSetShader(textPs.Get(), nullptr, 0);
        ctx->VSSetConstantBuffers(0, 1, quadCb.GetAddressOf());
        ctx->PSSetConstantBuffers(0, 1, quadCb.GetAddressOf());
        ctx->PSSetSamplers(0, 1, sampler.GetAddressOf());

        // 글자 크기·여백은 1920×1080 가상 화면 기준이다. 배율은 작은 쪽으로 잡아(16:9 보다 좁은 창에서도
        // 넘치지 않게) 크기에만 쓰고, 위치는 실제 창의 가장자리(anchor)에 붙인다. 세로 기준 배율에 가로를
        // 가운데 정렬하던 처음 방식은 좁은 창에서 오른쪽 HUD 가 화면 밖으로 나갔다(PR #8 리뷰).
        const float scale = std::min(static_cast<float>(width) / 1920.0f, static_cast<float>(height) / 1080.0f);
        for (const play::DrawLabel& t : f.texts) {
            const int px = std::max(8, static_cast<int>(std::lround(t.size * scale)));
            const TextEntry* e = TextTexture(t.text, px);
            if (!e) continue;
            float x = t.anchorX * static_cast<float>(width) + t.offsetX * scale;
            const float y = t.anchorY * static_cast<float>(height) + t.offsetY * scale - static_cast<float>(e->h) * 0.5f;
            if (t.align == 0) x -= static_cast<float>(e->w) * 0.5f;
            else if (t.align == 1) x -= static_cast<float>(e->w);
            if (t.shadow) {
                const float o = std::max(1.0f, static_cast<float>(px) * 0.06f);
                DrawQuad(*e, x + o, y + o, {1, 1, 1, 0.45f * t.color.w});
            }
            DrawQuad(*e, x, y, t.color);
        }
        stats.textCacheEntries = static_cast<u32>(textCache.size());
        EvictText();
    }

    Status Screenshot(const std::string& path) {
        ComPtr<ID3D11Texture2D> back = BackBuffer();
        D3D11_TEXTURE2D_DESC td;
        back->GetDesc(&td);
        td.Usage = D3D11_USAGE_STAGING;
        td.BindFlags = 0;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        td.MiscFlags = 0;
        ComPtr<ID3D11Texture2D> staging;
        HRESULT hr = device->CreateTexture2D(&td, nullptr, &staging);
        if (FAILED(hr)) return HrError("스크린샷 스테이징", hr);
        ctx->CopyResource(staging.Get(), back.Get());
        D3D11_MAPPED_SUBRESOURCE ms;
        hr = ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &ms);
        if (FAILED(hr)) return HrError("스크린샷 Map", hr);

        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapEncoder> enc;
        ComPtr<IWICBitmapFrameEncode> frame;
        hr = wic ? S_OK : CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
        if (SUCCEEDED(hr)) hr = wic->CreateStream(&stream);
        if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(Widen(path).c_str(), GENERIC_WRITE);
        if (SUCCEEDED(hr)) hr = wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc);
        if (SUCCEEDED(hr)) hr = enc->Initialize(stream.Get(), WICBitmapEncoderNoCache);
        if (SUCCEEDED(hr)) hr = enc->CreateNewFrame(&frame, nullptr);
        if (SUCCEEDED(hr)) hr = frame->Initialize(nullptr);
        if (SUCCEEDED(hr)) hr = frame->SetSize(td.Width, td.Height);
        WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
        if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&fmt);
        if (SUCCEEDED(hr)) {
            // 알파를 불투명으로 — 백버퍼 알파는 의미가 없고, PNG 뷰어가 투명하게 보이면 혼란스럽다.
            std::vector<u8> rows(static_cast<usize>(td.Width) * 4 * td.Height);
            for (UINT y = 0; y < td.Height; ++y) {
                const u8* src = static_cast<const u8*>(ms.pData) + static_cast<usize>(y) * ms.RowPitch;
                u8* dst = rows.data() + static_cast<usize>(y) * td.Width * 4;
                std::memcpy(dst, src, static_cast<usize>(td.Width) * 4);
                for (UINT x = 0; x < td.Width; ++x) dst[x * 4 + 3] = 255;
            }
            hr = frame->WritePixels(td.Height, td.Width * 4, static_cast<UINT>(rows.size()), rows.data());
        }
        if (SUCCEEDED(hr)) hr = frame->Commit();
        if (SUCCEEDED(hr)) hr = enc->Commit();
        ctx->Unmap(staging.Get(), 0);
        if (FAILED(hr)) return HrError("PNG 저장", hr);
        return Status::Ok();
    }
};

Renderer::Renderer(std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}
Renderer::~Renderer() = default;

Result<std::unique_ptr<Renderer>> Renderer::Create(void* hwnd, int width, int height, bool vsync) {
    auto impl = std::make_unique<Impl>();
    impl->hwnd = static_cast<HWND>(hwnd);
    impl->width = std::max(1, width);
    impl->height = std::max(1, height);
    impl->vsync = vsync;
    if (Status s = impl->Init(); !s) return s.Error();
    return std::unique_ptr<Renderer>(new Renderer(std::move(impl)));
}

void Renderer::Resize(int width, int height) {
    if (width <= 0 || height <= 0) return;
    if (width == m_impl->width && height == m_impl->height) return;
    m_impl->width = width;
    m_impl->height = height;
    m_impl->ctx->OMSetRenderTargets(0, nullptr, nullptr);
    m_impl->backRtv.Reset();
    m_impl->msaaRtv.Reset();
    m_impl->dsv.Reset();
    m_impl->msaaColor.Reset();
    m_impl->depth.Reset();
    if (m_impl->swap) {
        const HRESULT hr = m_impl->swap->ResizeBuffers(0, static_cast<UINT>(width), static_cast<UINT>(height),
                                                       DXGI_FORMAT_UNKNOWN, 0);
        if (FAILED(hr)) {
            // 백버퍼는 옛 크기 그대로다. 대상만 새 크기로 만들면 해상(resolve) 크기가 어긋난다 → 실제 크기로 되돌린다.
            DXGI_SWAP_CHAIN_DESC1 sd{};
            m_impl->swap->GetDesc1(&sd);
            m_impl->width = static_cast<int>(sd.Width);
            m_impl->height = static_cast<int>(sd.Height);
            ALICE_LOG_ERROR("render", "render.resize.failed").Msg("ResizeBuffers 실패 — 이전 크기로 계속 그린다");
        }
    }
    if (Status s = m_impl->CreateTargets(); !s) {
        ALICE_LOG_ERROR("render", "render.resize.failed").Msg(s.Error().message);
    }
}

void Renderer::Draw(const play::Frame& frame) { m_impl->Draw(frame); }
void Renderer::Present() {
    if (m_impl->swap) m_impl->swap->Present(m_impl->vsync ? 1 : 0, 0);
}
Status Renderer::SaveScreenshot(const std::string& path) { return m_impl->Screenshot(path); }
const RendererStats& Renderer::Stats() const { return m_impl->stats; }

} // namespace alice::render
