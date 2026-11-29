#include "Renderer.h"
#include "Util.h"
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include <d3dcompiler.h>
#include <dxgi.h>
#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <sstream>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "windowscodecs.lib")

namespace ds {

static const char* kVertexShader = R"HLSL(
cbuffer Matrices : register(b0) {
    row_major float4x4 gWorld;
    row_major float4x4 gView;
    row_major float4x4 gProj;
    uint gBoneCount;
    float3 gPad0;
};
// VRM skins can have more than the 256 matrices a constant buffer holds.
// A structured buffer scales to the whole skeleton without illegal indexing.
// Structured-buffer elements are laid out as four consecutive float4 columns.
// HLSL matrices are column-major and ignore row_major inside a template, so the
// CPU transposes each XMFLOAT4x4 before uploading it. mul(row, matrix) then
// applies the same transform the CPU used for the posed skeleton.
StructuredBuffer<float4x4> gBones : register(t0);
struct VSIn {
    float3 P : POSITION;
    float3 N : NORMAL;
    float2 UV : TEXCOORD0;
    float4 J : JOINTS0;
    float4 W : WEIGHTS0;
};
struct VSOut {
    float4 Pos : SV_POSITION;
    float3 N : NORMAL;
    float2 UV : TEXCOORD0;
    float3 World : TEXCOORD1;
};
VSOut main(VSIn i) {
    uint4 raw = uint4(i.J);
    uint boneMax = gBoneCount > 0 ? gBoneCount - 1 : 0;
    uint4 j = min(raw, uint4(boneMax, boneMax, boneMax, boneMax));
    float w0 = raw.x < gBoneCount ? i.W.x : 0.0f;
    float w1 = raw.y < gBoneCount ? i.W.y : 0.0f;
    float w2 = raw.z < gBoneCount ? i.W.z : 0.0f;
    float w3 = raw.w < gBoneCount ? i.W.w : 0.0f;
    float total = w0 + w1 + w2 + w3;
    if (total < 0.0001) { w0 = 1; w1 = w2 = w3 = 0; total = 1; }
    float3 p = mul(float4(i.P, 1), gBones[j.x]).xyz * (w0 / total)
             + mul(float4(i.P, 1), gBones[j.y]).xyz * (w1 / total)
             + mul(float4(i.P, 1), gBones[j.z]).xyz * (w2 / total)
             + mul(float4(i.P, 1), gBones[j.w]).xyz * (w3 / total);
    float3 n = mul(float4(i.N, 0), gBones[j.x]).xyz * (w0 / total)
             + mul(float4(i.N, 0), gBones[j.y]).xyz * (w1 / total)
             + mul(float4(i.N, 0), gBones[j.z]).xyz * (w2 / total)
             + mul(float4(i.N, 0), gBones[j.w]).xyz * (w3 / total);
    float4 world = mul(float4(p, 1), gWorld);
    VSOut o;
    o.Pos = mul(mul(world, gView), gProj);
    o.N = normalize(mul(n, (float3x3)gWorld));
    o.UV = i.UV;
    o.World = world.xyz;
    return o;
}
)HLSL";

static const char* kPixelShader = R"HLSL(
cbuffer Material : register(b2) { float4 gColor; float gUseTexture; float gCutoff; float2 gPad; };
cbuffer Light : register(b3) { float3 gLightDir; float gTime; float3 gCamera; float gPad2; };
Texture2D gTexture : register(t0);
SamplerState gSampler : register(s0);
struct VSOut {
    float4 Pos : SV_POSITION;
    float3 N : NORMAL;
    float2 UV : TEXCOORD0;
    float3 World : TEXCOORD1;
};
float4 Shade(VSOut i) {
    float4 base = gColor;
    if (gUseTexture > 0.5) base *= gTexture.Sample(gSampler, i.UV);
    float3 n = normalize(i.N);
    float d = dot(n, normalize(-gLightDir));
    float light = d > 0.45 ? 0.92 : (d > 0.0 ? 0.72 : 0.52);
    float3 viewDir = normalize(gCamera - i.World);
    float rim = pow(max(0.0, 1.0 - dot(n, viewDir)), 3.0) * 0.12;
    float3 color = base.rgb * light + base.rgb * rim + float3(0.03, 0.025, 0.04);
    return float4(color, base.a);
}
float4 Clip(VSOut i) : SV_Target {
    float4 c = Shade(i);
    if (c.a < gCutoff) discard;
    return float4(c.rgb, 1);
}
float4 Blend(VSOut i) : SV_Target { return Shade(i); }
)HLSL";

static ComPtr<ID3DBlob> Compile(const char* source, const char* entry, const char* profile, std::string* error) {
    ComPtr<ID3DBlob> blob;
    ComPtr<ID3DBlob> errors;
    HRESULT hr = D3DCompile(source, std::strlen(source), nullptr, nullptr, nullptr, entry, profile,
                            D3DCOMPILE_ENABLE_STRICTNESS, 0, &blob, &errors);
    if (FAILED(hr)) {
        if (error) *error = errors ? std::string(static_cast<char*>(errors->GetBufferPointer()), errors->GetBufferSize()) : "shader compile failed";
        return nullptr;
    }
    return blob;
}

bool Renderer::Init(HWND hwnd, std::string* error) {
    hwnd_ = hwnd;
    CoInitialize(nullptr);
    if (!CreateDevice(error)) return false;
    if (!CreateTargets()) { if (error) *error = "could not create render targets"; return false; }
    if (!CreateShaders(error)) return false;

    // One context and one DX11 backend on the main window: ImGui is drawn after
    // the 3D pass on the same swap chain, so it can cover the whole app.
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::StyleColorsDark();
    std::wstring fontPath = JoinPath(JoinPath(ExeDirectory(), L"assets"), L"Ubuntu-Regular.ttf");
    if (FileExists(fontPath)) io.Fonts->AddFontFromFileTTF(WideToUtf8(fontPath).c_str(), 15.0f);
    if (!ImGui_ImplWin32_Init(hwnd_) || !ImGui_ImplDX11_Init(device_.Get(), context_.Get())) {
        if (error) *error = "Dear ImGui could not attach to the main window";
        ImGui::DestroyContext();
        return false;
    }
    imguiReady_ = true;
    return true;
}

bool Renderer::CreateDevice(std::string* error) {
    RECT rect = {};
    GetClientRect(hwnd_, &rect);
    UINT width = std::max<UINT>(1, rect.right - rect.left);
    UINT height = std::max<UINT>(1, rect.bottom - rect.top);

    DXGI_SWAP_CHAIN_DESC desc = {};
    desc.BufferCount = 2;
    desc.BufferDesc.Width = width;
    desc.BufferDesc.Height = height;
    desc.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.BufferDesc.RefreshRate.Numerator = 60;
    desc.BufferDesc.RefreshRate.Denominator = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = hwnd_;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                                                &level, 1, D3D11_SDK_VERSION, &desc, &swapChain_,
                                                &device_, nullptr, &context_);
    if (FAILED(hr)) {
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
                                            &level, 1, D3D11_SDK_VERSION, &desc, &swapChain_,
                                            &device_, nullptr, &context_);
    }
    if (FAILED(hr)) {
        if (error) *error = "DirectX 11 is unavailable (HRESULT " + std::to_string(hr) + ")";
        return false;
    }
    return true;
}

bool Renderer::CreateTargets() {
    if (!swapChain_ || !device_) return false;
    renderTarget_.Reset();
    depthView_.Reset();
    depthTexture_.Reset();

    ComPtr<ID3D11Texture2D> backBuffer;
    if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&backBuffer)))) return false;
    if (FAILED(device_->CreateRenderTargetView(backBuffer.Get(), nullptr, &renderTarget_))) return false;

    RECT rect = {};
    GetClientRect(hwnd_, &rect);
    UINT width = std::max<UINT>(1, rect.right - rect.left);
    UINT height = std::max<UINT>(1, rect.bottom - rect.top);
    D3D11_TEXTURE2D_DESC depthDesc = {};
    depthDesc.Width = width;
    depthDesc.Height = height;
    depthDesc.MipLevels = 1;
    depthDesc.ArraySize = 1;
    depthDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    depthDesc.SampleDesc.Count = 1;
    depthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    if (FAILED(device_->CreateTexture2D(&depthDesc, nullptr, &depthTexture_))) return false;
    if (FAILED(device_->CreateDepthStencilView(depthTexture_.Get(), nullptr, &depthView_))) return false;

    context_->OMSetRenderTargets(1, renderTarget_.GetAddressOf(), depthView_.Get());
    return true;
}

bool Renderer::CreateShaders(std::string* error) {
    auto vsBlob = Compile(kVertexShader, "main", "vs_5_0", error);
    if (!vsBlob) return false;
    auto clipBlob = Compile(kPixelShader, "Clip", "ps_5_0", error);
    if (!clipBlob) return false;
    auto blendBlob = Compile(kPixelShader, "Blend", "ps_5_0", error);
    if (!blendBlob) return false;

    if (FAILED(device_->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &vertexShader_))) {
        if (error) *error = "CreateVertexShader failed";
        return false;
    }
    if (FAILED(device_->CreatePixelShader(clipBlob->GetBufferPointer(), clipBlob->GetBufferSize(), nullptr, &pixelShaderClip_)) ||
        FAILED(device_->CreatePixelShader(blendBlob->GetBufferPointer(), blendBlob->GetBufferSize(), nullptr, &pixelShaderBlend_))) {
        if (error) *error = "CreatePixelShader failed";
        return false;
    }

    D3D11_INPUT_ELEMENT_DESC layout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,  D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,    0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "JOINTS",   0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "WEIGHTS",  0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 48, D3D11_INPUT_PER_VERTEX_DATA, 0 }
    };
    if (FAILED(device_->CreateInputLayout(layout, 5, vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), &inputLayout_))) {
        if (error) *error = "CreateInputLayout failed";
        return false;
    }

    auto MakeBuffer = [this](UINT size, ComPtr<ID3D11Buffer>& buffer) {
        D3D11_BUFFER_DESC desc = {};
        desc.ByteWidth = size;
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        return SUCCEEDED(device_->CreateBuffer(&desc, nullptr, &buffer));
    };
    if (!MakeBuffer(sizeof(MatrixCb), matrixCb_) ||
        !MakeBuffer(sizeof(MaterialCb), materialCb_) || !MakeBuffer(sizeof(LightCb), lightCb_)) {
        if (error) *error = "constant buffer creation failed";
        return false;
    }

    D3D11_SAMPLER_DESC samplerDesc = {};
    samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDesc.MaxAnisotropy = 1;
    samplerDesc.ComparisonFunc = D3D11_COMPARISON_ALWAYS;
    if (FAILED(device_->CreateSamplerState(&samplerDesc, &sampler_))) return false;

    D3D11_BLEND_DESC blendDesc = {};
    blendDesc.RenderTarget[0].BlendEnable = TRUE;
    blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    device_->CreateBlendState(&blendDesc, &blendState_);

    D3D11_RASTERIZER_DESC rasterDesc = {};
    rasterDesc.FillMode = D3D11_FILL_SOLID;
    rasterDesc.CullMode = D3D11_CULL_NONE; // VRM meshes often rely on two-sided rendering
    rasterDesc.DepthClipEnable = TRUE;
    device_->CreateRasterizerState(&rasterDesc, &rasterizer_);

    D3D11_DEPTH_STENCIL_DESC depthDesc = {};
    depthDesc.DepthEnable = TRUE;
    depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    depthDesc.DepthFunc = D3D11_COMPARISON_LESS;
    device_->CreateDepthStencilState(&depthDesc, &depthClip_);
    depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    device_->CreateDepthStencilState(&depthDesc, &depthBlend_);
    return true;
}

void Renderer::Shutdown() {
    if (imguiReady_) {
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        imguiReady_ = false;
    }
    ClearModel();
    if (context_) context_->ClearState();
    depthBlend_.Reset(); depthClip_.Reset(); rasterizer_.Reset(); blendState_.Reset();
    sampler_.Reset(); lightCb_.Reset(); materialCb_.Reset(); boneSrv_.Reset(); boneBuffer_.Reset(); matrixCb_.Reset();
    inputLayout_.Reset(); pixelShaderBlend_.Reset(); pixelShaderClip_.Reset(); vertexShader_.Reset();
    depthView_.Reset(); depthTexture_.Reset(); renderTarget_.Reset(); swapChain_.Reset();
    context_.Reset(); device_.Reset();
    CoUninitialize();
}

void Renderer::ClearModel() {
    subMeshes_.clear();
    textures_.clear();
    jointMatrices_.clear();
    activeExpression_.clear();
    model_ = VrmModel();
    loaded_ = false;
}

ComPtr<ID3D11ShaderResourceView> Renderer::MakeTexture(const ImageData& image) {
    ComPtr<ID3D11ShaderResourceView> view;
    if (image.bytes.empty()) return view;
    UINT width = image.width;
    UINT height = image.height;
    std::vector<BYTE> pixels;

    if (image.mime == "raw-bgra") {
        if (!width || !height || image.bytes.size() != static_cast<size_t>(width) * height * 4) return view;
        pixels.assign(image.bytes.begin(), image.bytes.end());
    } else {
        ComPtr<IWICImagingFactory> factory;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_IWICImagingFactory, (void**)&factory))) return view;
        ComPtr<IWICStream> stream;
        if (FAILED(factory->CreateStream(&stream))) return view;
        BYTE* writableBytes = reinterpret_cast<BYTE*>(const_cast<uint8_t*>(image.bytes.data()));
        if (FAILED(stream->InitializeFromMemory(writableBytes, static_cast<DWORD>(image.bytes.size())))) return view;
        ComPtr<IWICBitmapDecoder> decoder;
        if (FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder))) return view;
        ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(0, &frame))) return view;
        ComPtr<IWICFormatConverter> converter;
        if (FAILED(factory->CreateFormatConverter(&converter))) return view;
        if (FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                                         nullptr, 0.0, WICBitmapPaletteTypeCustom))) return view;
        converter->GetSize(&width, &height);
        if (!width || !height) return view;
        pixels.resize(static_cast<size_t>(width) * height * 4);
        if (FAILED(converter->CopyPixels(nullptr, width * 4, static_cast<UINT>(pixels.size()), pixels.data()))) return view;
    }
    if (!width || !height) return view;

    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = width; desc.Height = height; desc.MipLevels = 1; desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data = {};
    data.pSysMem = pixels.data();
    data.SysMemPitch = width * 4;
    ComPtr<ID3D11Texture2D> texture;
    if (FAILED(device_->CreateTexture2D(&desc, &data, &texture))) return view;
    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
    srvDesc.Format = desc.Format;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MostDetailedMip = 0;
    srvDesc.Texture2D.MipLevels = 1;
    device_->CreateShaderResourceView(texture.Get(), &srvDesc, &view);
    return view;
}

void Renderer::CreateBoneBuffer(size_t count) {
    boneBuffer_.Reset();
    boneSrv_.Reset();
    boneCount_ = std::max<UINT>(1, static_cast<UINT>(count));
    D3D11_BUFFER_DESC desc = {};
    desc.ByteWidth = boneCount_ * sizeof(XMFLOAT4X4);
    desc.Usage = D3D11_USAGE_DYNAMIC;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    desc.StructureByteStride = sizeof(XMFLOAT4X4);
    if (FAILED(device_->CreateBuffer(&desc, nullptr, &boneBuffer_))) return;
    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
    srvDesc.Format = DXGI_FORMAT_UNKNOWN;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    srvDesc.Buffer.NumElements = boneCount_;
    device_->CreateShaderResourceView(boneBuffer_.Get(), &srvDesc, &boneSrv_);
}

static bool IsLeftBone(const std::string& name, const std::string& low) {
    return name.find("\u5de6") != std::string::npos || low.find("left") != std::string::npos ||
           low.find("_l_") != std::string::npos || low.find("l_") == 0;
}
static bool IsRightBone(const std::string& name, const std::string& low) {
    return name.find("\u53f3") != std::string::npos || low.find("right") != std::string::npos ||
           low.find("_r_") != std::string::npos || low.find("r_") == 0;
}
static bool HasToken(const std::string& text, std::initializer_list<const char*> tokens) {
    for (const char* token : tokens) if (text.find(token) != std::string::npos) return true;
    return false;
}

static bool IsHelperBone(const std::string& name, const std::string& low) {
    return HasToken(low, { "twist", "helper", "collider", "ik_", "ik-", "dummy", "lookat" }) ||
           HasToken(name, { "\u6349", "\u637e", "\u88dc\u52a9", "\u30b3\u30e9\u30a4\u30c0",
                            "\u30c0\u30f3\u30fc", "\u30c0\u30c6\u30a3\u30fc",
                            "\u30ad\u30e3\u30f3\u30bb\u30eb", "cancel", "center", "\u30bb\u30f3\u30bf\u30fc" });
}

// MMD/VRM skeletons add helper bones such as 右肩P and 右肩C. They sit close to
// the real joint but are not joints the animation should rotate.
static bool IsRigVariant(const std::string& name) {
    if (name.size() < 2) return false;
    char suffix = name.back();
    return (suffix == 'P' || suffix == 'C' || suffix == 'D') &&
           HasToken(name, { "\u80a9", "\u8155", "\u624b" });
}

void Renderer::DetectAnimRig() {
    animRig_ = AnimRig();
    if (model_.skins.empty()) return;

    // Prefer exact bone names, then fall back to tokens. Without the exact pass,
    // helpers like 右肩P were chosen before the real 右肩 joint. Iterate every
    // node, not just deforming joints: PMX hips/neck control bones can be outside
    // the skin list but still drive their descendants when rotated.
    auto detect = [this](bool exactOnly) {
        for (int index = 0; index < static_cast<int>(model_.nodes.size()); ++index) {
            const std::string name = Trim(model_.nodes[index].name);
            const std::string low = StringToLower(name);
            if (IsHelperBone(name, low) || IsRigVariant(name)) continue;
            const std::string searchable = name + "|" + low;
            bool left = IsLeftBone(name, low);
            bool right = IsRightBone(name, low);

            auto trySet = [&](int& slot, std::initializer_list<const char*> exact,
                              std::initializer_list<const char*> tokens) {
                if (slot >= 0) return;
                for (const char* value : exact) {
                    if (name == value) { slot = index; return; }
                }
                if (exactOnly) return;
                for (const char* value : tokens) {
                    if (searchable.find(value) != std::string::npos) { slot = index; return; }
                }
            };

            trySet(animRig_.head, { "\u982d", "head" }, { "\u982d", "head" });
            trySet(animRig_.neck, { "\u9996", "neck" }, { "\u9996", "neck" });
            trySet(animRig_.hips, { "\u8170", "hips", "pelvis" }, { "\u8170", "hips", "pelvis" });
            trySet(animRig_.upperBody2, { "\u4e0a\u534a\u8eab2", "upperchest", "upperbody2" },
                   { "\u4e0a\u534a\u8eab2", "upperchest", "upperbody2" });
            trySet(animRig_.upperBody, { "\u4e0a\u534a\u8eab", "upperbody", "chest", "spine" },
                   { "\u4e0a\u534a\u8eab", "upperbody", "chest", "spine" });

            if (left) {
                trySet(animRig_.leftShoulder, { "\u5de6\u80a9", "leftshoulder" },
                       { "\u5de6\u80a9", "shoulder" });
                trySet(animRig_.leftUpperArm, { "\u5de6\u8155", "leftupperarm", "leftarm" },
                       { "\u5de6\u8155", "upperarm" });
                trySet(animRig_.leftLowerArm, { "\u5de6\u3072\u3058", "leftlowerarm", "leftforearm" },
                       { "\u5de6\u3072\u3058", "lowerarm", "forearm", "elbow" });
                trySet(animRig_.leftHand, { "\u5de6\u624b\u9996", "lefthand", "leftwrist" },
                       { "\u5de6\u624b\u9996", "wrist" });
            } else if (right) {
                trySet(animRig_.rightShoulder, { "\u53f3\u80a9", "rightshoulder" },
                       { "\u53f3\u80a9", "shoulder" });
                trySet(animRig_.rightUpperArm, { "\u53f3\u8155", "rightupperarm", "rightarm" },
                       { "\u53f3\u8155", "upperarm" });
                trySet(animRig_.rightLowerArm, { "\u53f3\u3072\u3058", "rightlowerarm", "rightforearm" },
                       { "\u53f3\u3072\u3058", "lowerarm", "forearm", "elbow" });
                trySet(animRig_.rightHand, { "\u53f3\u624b\u9996", "righthand", "rightwrist" },
                       { "\u53f3\u624b\u9996", "wrist" });
            }
        }
    };
    detect(true);
    detect(false);

    // Standard MMD models often have no 腰 bone at all; センター/グルーブ is the
    // root control bone that safely drives the whole body. The helper filter
    // above intentionally skips center bones, so add this final hips fallback.
    if (animRig_.hips < 0) {
        for (int index = 0; index < static_cast<int>(model_.nodes.size()); ++index) {
            const std::string name = Trim(model_.nodes[index].name);
            const std::string low = StringToLower(name);
            if (name == "\u30bb\u30f3\u30bf\u30fc" || name == "\u30b0\u30eb\u30fc\u30d6" ||
                low == "center" || low == "groove") {
                animRig_.hips = index;
                break;
            }
        }
    }
}

void Renderer::BuildAnimationPose(std::vector<XMFLOAT4>& rotations,
                                  std::vector<XMFLOAT3>& translations) {
    using namespace DirectX;
    rotations.assign(model_.nodes.size(), XMFLOAT4(0, 0, 0, 1));
    translations.assign(model_.nodes.size(), XMFLOAT3(0, 0, 0));

    auto add = [&](int node, const XMVECTOR& axis, float angle) {
        if (node < 0 || node >= static_cast<int>(rotations.size())) return;
        XMVECTOR combined = XMQuaternionMultiply(XMQuaternionRotationAxis(axis, angle),
                                                 XMLoadFloat4(&rotations[node]));
        XMStoreFloat4(&rotations[node], combined);
    };
    // Translations are authored in the same model-space axes as the rotations,
    // then scaled by the model radius so tiny and large avatars move alike.
    float unit = std::max(0.2f, boundsRadius_);
    auto move = [&](int node, const XMVECTOR& axis, float amount) {
        if (node < 0 || node >= static_cast<int>(translations.size())) return;
        XMVECTOR offset = XMVectorAdd(XMLoadFloat3(&translations[node]),
                                      XMVectorScale(axis, amount * unit));
        XMStoreFloat3(&translations[node], offset);
    };

    const XMVECTOR axisX = XMVectorSet(1, 0, 0, 0);
    const XMVECTOR axisY = XMVectorSet(0, 1, 0, 0);
    const XMVECTOR axisZ = XMVectorSet(0, 0, 1, 0);
    float t = time_;
    float idle = clip_ == Clip::Idle ? 1.0f : 0.25f;
    add(animRig_.head, axisX, std::sin(t * 0.9f) * 0.015f * idle);
    add(animRig_.upperBody, axisZ, std::sin(t * 0.55f) * 0.012f * idle);
    add(animRig_.leftUpperArm, axisZ, -std::sin(t * 0.7f) * 0.018f * idle);
    add(animRig_.rightUpperArm, axisZ, std::sin(t * 0.7f) * 0.018f * idle);
    move(animRig_.hips, axisY, std::sin(t * 1.4f) * 0.004f * idle);

    // Continuous "talking" motion. These are deliberately small so arms stay in
    // their natural resting pose; gestures from named clips layer on top.
    if (speechActivity_ > 0.001f) {
        float talk = speechActivity_;
        add(animRig_.head, axisX, std::sin(t * 5.3f) * 0.035f * talk);
        add(animRig_.head, axisY, std::sin(t * 1.7f) * 0.028f * talk);
        add(animRig_.upperBody, axisY, std::sin(t * 1.35f) * 0.022f * talk);
        add(animRig_.leftUpperArm, axisZ, -0.035f * talk);
        add(animRig_.rightUpperArm, axisZ, 0.035f * talk);
        add(animRig_.rightHand, axisZ, std::sin(t * 4.1f) * 0.075f * talk);
        move(animRig_.rightHand, axisY, std::sin(t * 4.1f) * 0.012f * talk);
        move(animRig_.head, axisY, std::sin(t * 5.3f) * 0.006f * talk);
    }

    float p = clipLength_ > 0.0f ? std::min(1.0f, clipTime_ / clipLength_) : 1.0f;
    float envelope = std::sin(3.14159265f * std::min(1.0f, p));
    switch (clip_) {
    case Clip::Wave: {
        // The upper arm lifts around the shoulder, the elbow bends, and the
        // hand both rotates and slides outward so the gesture reads on a still
        // frame as well as in motion. The wave phase follows the clip clock so
        // each new wave starts from a consistent hand position.
        float phase = clipTime_;
        add(animRig_.rightUpperArm, axisZ, 1.85f * envelope);
        add(animRig_.rightUpperArm, axisX, -0.25f * envelope);
        add(animRig_.rightLowerArm, axisZ, 0.60f * envelope);
        add(animRig_.rightHand, axisZ, std::sin(phase * 9.0f) * 0.55f * envelope);
        move(animRig_.rightHand, axisX, 0.035f * envelope);
        move(animRig_.rightHand, axisY, 0.045f * envelope);
        add(animRig_.head, axisZ, 0.06f * envelope);
        break;
    }
    case Clip::Nod: {
        float nod = std::sin(clipTime_ * 9.0f);
        add(animRig_.head, axisX, nod * 0.28f * envelope);
        add(animRig_.neck, axisX, nod * 0.06f * envelope);
        move(animRig_.head, axisY, -0.018f * std::fabs(nod) * envelope);
        break;
    }
    case Clip::Happy:
        add(animRig_.leftUpperArm, axisZ, -0.95f * envelope);
        add(animRig_.rightUpperArm, axisZ, 0.95f * envelope);
        add(animRig_.leftLowerArm, axisZ, -0.35f * envelope);
        add(animRig_.rightLowerArm, axisZ, 0.35f * envelope);
        add(animRig_.upperBody, axisX, -0.06f * envelope);
        add(animRig_.head, axisZ, std::sin(t * 3.0f) * 0.06f * envelope);
        move(animRig_.leftHand, axisX, -0.035f * envelope);
        move(animRig_.rightHand, axisX, 0.035f * envelope);
        move(animRig_.hips, axisY, 0.05f * envelope);
        break;
    case Clip::Shy:
        add(animRig_.head, axisX, 0.22f * envelope);
        add(animRig_.upperBody, axisX, 0.08f * envelope);
        add(animRig_.leftUpperArm, axisZ, -0.18f * envelope);
        add(animRig_.rightUpperArm, axisZ, 0.18f * envelope);
        move(animRig_.head, axisZ, -0.02f * envelope);
        move(animRig_.hips, axisY, -0.02f * envelope);
        break;
    case Clip::Think:
        add(animRig_.head, axisZ, 0.14f * envelope);
        add(animRig_.rightUpperArm, axisZ, 0.75f * envelope);
        add(animRig_.rightLowerArm, axisX, -1.15f * envelope);
        move(animRig_.rightHand, axisX, -0.04f * envelope);
        move(animRig_.rightHand, axisY, 0.06f * envelope);
        break;
    case Clip::Dance: {
        float beat = std::sin(t * 3.5f);
        add(animRig_.hips, axisZ, beat * 0.11f * envelope);
        add(animRig_.upperBody, axisZ, -beat * 0.14f * envelope);
        add(animRig_.leftUpperArm, axisZ, (-0.55f + beat * 0.45f) * envelope);
        add(animRig_.rightUpperArm, axisZ,
            (0.55f + std::sin(t * 3.5f + 3.14f) * 0.45f) * envelope);
        add(animRig_.head, axisX, std::sin(t * 7.0f) * 0.05f * envelope);
        move(animRig_.hips, axisX, beat * 0.035f * envelope);
        move(animRig_.hips, axisY, std::fabs(std::sin(t * 7.0f)) * 0.025f * envelope);
        break;
    }
    default:
        break;
    }
}

static DirectX::XMMATRIX NodeLocal(const Node& node) {
    if (node.hasMatrix) return DirectX::XMLoadFloat4x4(&node.local);
    return DirectX::XMMatrixAffineTransformation(
        DirectX::XMLoadFloat3(&node.scale), DirectX::XMVectorZero(),
        DirectX::XMLoadFloat4(&node.rotation), DirectX::XMLoadFloat3(&node.translation));
}

bool Renderer::BuildMeshes(std::string* error) {
    ClearModel();
    if (!LoadVrm(lastPath_, model_)) {
        if (error) *error = model_.error;
        return false;
    }
    CreateBoneBuffer(model_.skins.empty() ? 1 : model_.skins[0].joints.size());
    DetectAnimRig();
    clip_ = Clip::Idle;
    clipName_ = "idle";
    clipTime_ = 0.0f;
    clipLength_ = 0.0f;
    speechActivity_ = 0.0f;
    morphTimer_ = 0.0f;

    std::vector<DirectX::XMMATRIX> globals(model_.nodes.size());
    std::vector<bool> computed(model_.nodes.size(), false);
    std::function<DirectX::XMMATRIX(int)> globalFor = [&](int index) -> DirectX::XMMATRIX {
        if (index < 0 || index >= static_cast<int>(model_.nodes.size())) return DirectX::XMMatrixIdentity();
        if (computed[index]) return globals[index];
        const Node& node = model_.nodes[index];
        DirectX::XMMATRIX result = NodeLocal(node);
        if (node.parent >= 0) result = DirectX::XMMatrixMultiply(result, globalFor(node.parent));
        globals[index] = result;
        computed[index] = true;
        return result;
    };
    for (size_t i = 0; i < model_.nodes.size(); ++i) globalFor(static_cast<int>(i));

    for (size_t ni = 0; ni < model_.nodes.size(); ++ni) {
        const Node& node = model_.nodes[ni];
        if (node.mesh < 0 || node.mesh >= static_cast<int>(model_.meshes.size())) continue;
        DirectX::XMMATRIX nodeWorld = globals[ni];
        const Mesh& mesh = model_.meshes[node.mesh];
        for (const Primitive& prim : mesh.primitives) {
            if (prim.position < 0 || prim.mode != 4) continue;
            std::vector<float> positions, normals, uvs, joints, weights;
            ReadAccessorFloats(model_, prim.position, positions);
            if (prim.normal >= 0) ReadAccessorFloats(model_, prim.normal, normals);
            if (prim.uv >= 0) ReadAccessorFloats(model_, prim.uv, uvs);
            if (prim.joints >= 0) ReadAccessorFloats(model_, prim.joints, joints);
            if (prim.weights >= 0) ReadAccessorFloats(model_, prim.weights, weights);
            std::vector<uint32_t> indices;
            if (prim.indices >= 0) ReadAccessorIndices(model_, prim.indices, indices);
            size_t count = positions.size() / 3;
            if (!count || indices.empty()) continue;

            if (normals.size() != positions.size()) normals.assign(positions.size(), 0.0f);
            if (uvs.size() != count * 2) uvs.assign(count * 2, 0.0f);
            if (joints.size() != count * 4) joints.assign(count * 4, 0.0f);
            if (weights.size() != count * 4) weights.assign(count * 4, 0.0f);

            SubMesh sub;
            sub.meshIndex = node.mesh;
            sub.material = prim.material;
            // glTF/VRM skinned vertices are already in joint space; applying the mesh
            // node transform here would double-transform them and collapse the model.
            sub.skinned = !model_.skins.empty() && prim.joints >= 0 && prim.weights >= 0;
            sub.baseVertices.resize(count);
            sub.originalPositions.resize(count);
            DirectX::XMMATRIX geometryMatrix = sub.skinned ? DirectX::XMMatrixIdentity() : nodeWorld;
            DirectX::XMMATRIX normalMatrix = DirectX::XMMatrixTranspose(DirectX::XMMatrixInverse(nullptr, geometryMatrix));
            for (size_t v = 0; v < count; ++v) {
                DirectX::XMVECTOR p = DirectX::XMLoadFloat3(reinterpret_cast<const DirectX::XMFLOAT3*>(&positions[v * 3]));
                DirectX::XMVECTOR n = DirectX::XMLoadFloat3(reinterpret_cast<const DirectX::XMFLOAT3*>(&normals[v * 3]));
                DirectX::XMStoreFloat3(&sub.originalPositions[v], DirectX::XMVector3TransformCoord(p, geometryMatrix));
                DirectX::XMStoreFloat3(&sub.baseVertices[v].position, DirectX::XMLoadFloat3(&sub.originalPositions[v]));
                DirectX::XMStoreFloat3(&sub.baseVertices[v].normal, DirectX::XMVector3TransformNormal(n, normalMatrix));
                sub.baseVertices[v].uv = { uvs[v * 2], uvs[v * 2 + 1] };
                sub.baseVertices[v].joints = {
                    static_cast<float>(joints[v * 4]), static_cast<float>(joints[v * 4 + 1]),
                    static_cast<float>(joints[v * 4 + 2]), static_cast<float>(joints[v * 4 + 3]) };
                sub.baseVertices[v].weights = { weights[v * 4], weights[v * 4 + 1], weights[v * 4 + 2], weights[v * 4 + 3] };
            }
            for (int accessor : prim.targetPosition) {
                std::vector<float> delta;
                if (!ReadAccessorFloats(model_, accessor, delta) || delta.size() != positions.size()) continue;
                std::vector<XMFLOAT3> converted(count);
                DirectX::XMMATRIX deltaMatrix = sub.skinned ? DirectX::XMMatrixIdentity() : nodeWorld;
                deltaMatrix.r[3] = DirectX::XMVectorSet(0, 0, 0, 1);
                for (size_t v = 0; v < count; ++v) {
                    DirectX::XMVECTOR d = DirectX::XMLoadFloat3(reinterpret_cast<const DirectX::XMFLOAT3*>(&delta[v * 3]));
                    DirectX::XMStoreFloat3(&converted[v], DirectX::XMVector3TransformNormal(d, deltaMatrix));
                }
                sub.morphDeltas.push_back(converted);
            }

            D3D11_BUFFER_DESC vbDesc = {};
            vbDesc.ByteWidth = static_cast<UINT>(sizeof(Vertex) * count);
            vbDesc.Usage = D3D11_USAGE_DYNAMIC;
            vbDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            vbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            D3D11_SUBRESOURCE_DATA vbData = {};
            vbData.pSysMem = sub.baseVertices.data();
            if (FAILED(device_->CreateBuffer(&vbDesc, &vbData, &sub.vertexBuffer))) {
                if (error) *error = "could not upload mesh vertices";
                return false;
            }
            D3D11_BUFFER_DESC ibDesc = {};
            ibDesc.ByteWidth = static_cast<UINT>(sizeof(uint32_t) * indices.size());
            ibDesc.Usage = D3D11_USAGE_IMMUTABLE;
            ibDesc.BindFlags = D3D11_BIND_INDEX_BUFFER;
            D3D11_SUBRESOURCE_DATA ibData = {};
            ibData.pSysMem = indices.data();
            if (FAILED(device_->CreateBuffer(&ibDesc, &ibData, &sub.indexBuffer))) {
                if (error) *error = "could not upload mesh indices";
                return false;
            }
            sub.indexCount = static_cast<UINT>(indices.size());
            subMeshes_.push_back(std::move(sub));
        }
    }
    if (subMeshes_.empty()) { if (error) *error = "no triangles found in the model"; return false; }

    for (size_t i = 0; i < model_.images.size(); ++i) textures_[static_cast<int>(i)] = MakeTexture(model_.images[i]);
    ComputeJointMatrices();

    // Frame the model from its real rest-pose bounds instead of assuming a 1.7 m
    // humanoid at the origin. PMX and converted VRM models often use other units.
    const float huge = std::numeric_limits<float>::max();
    DirectX::XMVECTOR bmin = DirectX::XMVectorSet(huge, huge, huge, 0.0f);
    DirectX::XMVECTOR bmax = DirectX::XMVectorSet(-huge, -huge, -huge, 0.0f);
    for (const SubMesh& sub : subMeshes_) {
        for (const Vertex& vertex : sub.baseVertices) {
            DirectX::XMVECTOR p = DirectX::XMLoadFloat3(&vertex.position);
            if (sub.skinned && !jointMatrices_.empty()) {
                const float joints[4] = { vertex.joints.x, vertex.joints.y, vertex.joints.z, vertex.joints.w };
                const float weights[4] = { vertex.weights.x, vertex.weights.y, vertex.weights.z, vertex.weights.w };
                float total = weights[0] + weights[1] + weights[2] + weights[3];
                DirectX::XMVECTOR skinned = DirectX::XMVectorZero();
                bool used = false;
                if (total > 0.0001f) {
                    for (int k = 0; k < 4; ++k) {
                        int index = static_cast<int>(joints[k]);
                        if (index < 0 || index >= static_cast<int>(jointMatrices_.size())) continue;
                        skinned = DirectX::XMVectorAdd(skinned,
                            DirectX::XMVectorScale(DirectX::XMVector3TransformCoord(p,
                                DirectX::XMLoadFloat4x4(&jointMatrices_[index])), weights[k] / total));
                        used = true;
                    }
                }
                if (used) p = skinned;
            }
            bmin = DirectX::XMVectorMin(bmin, p);
            bmax = DirectX::XMVectorMax(bmax, p);
        }
    }
    DirectX::XMFLOAT3 lo, hi;
    DirectX::XMStoreFloat3(&lo, bmin);
    DirectX::XMStoreFloat3(&hi, bmax);
    boundsCenter_ = { (lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f };
    float radius = 0.5f * DirectX::XMVectorGetX(DirectX::XMVector3Length(DirectX::XMVectorSubtract(bmax, bmin)));
    boundsRadius_ = std::max(0.05f, std::isfinite(radius) ? radius : 1.0f);

    {
        auto rigName = [this](int index) -> std::string {
            if (index < 0 || index >= static_cast<int>(model_.nodes.size())) return "none";
            return model_.nodes[index].name.empty() ? "unnamed" : model_.nodes[index].name;
        };
        std::ostringstream debug;
        debug << "format=" << model_.format
              << " nodes=" << model_.nodes.size() << " skins=" << model_.skins.size()
              << " submeshes=" << subMeshes_.size()
              << " bounds=(" << boundsCenter_.x << "," << boundsCenter_.y << "," << boundsCenter_.z << ")"
              << " radius=" << boundsRadius_
              << " images=" << model_.images.size()
              << " bones=" << boneCount_
              << " rig(head/upper/arms)=" << animRig_.head << "/" << animRig_.upperBody
              << "/" << animRig_.leftUpperArm << "," << animRig_.rightUpperArm << "\n"
              << " rig names(head/neck/hips/upper/upper2)=" << rigName(animRig_.head) << "/"
              << rigName(animRig_.neck) << "/" << rigName(animRig_.hips) << "/"
              << rigName(animRig_.upperBody) << "/" << rigName(animRig_.upperBody2) << "\n"
              << " rig names(L shoulder/upper/lower/hand)=" << rigName(animRig_.leftShoulder) << "/"
              << rigName(animRig_.leftUpperArm) << "/" << rigName(animRig_.leftLowerArm) << "/"
              << rigName(animRig_.leftHand) << "\n"
              << " rig names(R shoulder/upper/lower/hand)=" << rigName(animRig_.rightShoulder) << "/"
              << rigName(animRig_.rightUpperArm) << "/" << rigName(animRig_.rightLowerArm) << "/"
              << rigName(animRig_.rightHand);
        std::vector<std::string> hipCandidates;
        for (size_t i = 0; i < model_.nodes.size(); ++i) {
            const std::string low = StringToLower(model_.nodes[i].name);
            if (model_.nodes[i].name.find("\u8170") != std::string::npos ||
                low.find("hip") != std::string::npos ||
                low.find("pelvis") != std::string::npos ||
                model_.nodes[i].name.find("\u4e2d\u5fc3") != std::string::npos ||
                model_.nodes[i].name.find("\u30bb\u30f3\u30bf\u30fc") != std::string::npos) {
                hipCandidates.push_back(std::to_string(i) + ":" + model_.nodes[i].name);
            }
        }
        for (size_t i = 0; i < hipCandidates.size(); ++i)
            debug << "\nhips candidate[" << i << "]=" << hipCandidates[i];
        if (!model_.nodes.empty()) {
            const Node& n = model_.nodes[0];
            debug << "\nnode scale=(" << n.scale.x << "," << n.scale.y << "," << n.scale.z << ")"
                  << " translation=(" << n.translation.x << "," << n.translation.y << "," << n.translation.z << ")";
        }
        if (!subMeshes_.empty() && !subMeshes_[0].baseVertices.empty()) {
            debug << "\nverts=" << subMeshes_[0].baseVertices.size()
                  << " first=(" << subMeshes_[0].baseVertices[0].position.x << ","
                  << subMeshes_[0].baseVertices[0].position.y << ","
                  << subMeshes_[0].baseVertices[0].position.z << ")"
                  << " last=(" << subMeshes_[0].baseVertices.back().position.x << ","
                  << subMeshes_[0].baseVertices.back().position.y << ","
                  << subMeshes_[0].baseVertices.back().position.z << ")";
        }
        WriteFileTextAtomic(JoinPath(JoinPath(ExeDirectory(), L"data"), L"render_debug.txt"), debug.str());
    }
    loaded_ = true;
    ResetCamera();
    status_ = "Loaded " + WideToUtf8(lastPath_) + " (" + model_.Info() + ")";
    return true;
}

void Renderer::ComputeJointMatrices() {
    DirectX::XMFLOAT4X4 identity;
    DirectX::XMStoreFloat4x4(&identity, DirectX::XMMatrixIdentity());
    jointMatrices_.assign(boneCount_, identity);
    if (model_.skins.empty()) return;
    const Skin& skin = model_.skins[0];
    std::vector<XMFLOAT4X4> inverseBind(skin.joints.size(), identity);
    if (skin.inverseBindMatrices >= 0) {
        std::vector<float> raw;
        if (ReadAccessorFloats(model_, skin.inverseBindMatrices, raw) && raw.size() >= skin.joints.size() * 16) {
            for (size_t j = 0; j < skin.joints.size(); ++j) {
                // glTF stores matrices column-major, but XMFLOAT4x4 is row-major.
                // Copying the serialized values straight into m[row][col] performs
                // the transpose that DirectXMath's row-vector convention expects.
                for (int row = 0; row < 4; ++row)
                    for (int col = 0; col < 4; ++col)
                        inverseBind[j].m[row][col] = raw[j * 16 + row * 4 + col];
            }
        }
    }

    std::vector<XMFLOAT4> rotations;
    std::vector<XMFLOAT3> translations;
    BuildAnimationPose(rotations, translations);
    std::vector<DirectX::XMMATRIX> globals(model_.nodes.size());
    std::vector<bool> computed(model_.nodes.size(), false);
    auto localFor = [&](int index) -> DirectX::XMMATRIX {
        using namespace DirectX;
        const Node& node = model_.nodes[index];
        XMFLOAT3 offset = index < static_cast<int>(translations.size())
                              ? translations[index] : XMFLOAT3(0, 0, 0);
        if (node.hasMatrix) {
            XMMATRIX local = XMLoadFloat4x4(&node.local);
            local.r[3] = XMVectorAdd(local.r[3],
                                     XMVectorSet(offset.x, offset.y, offset.z, 0.0f));
            return local;
        }
        XMFLOAT3 translation = {
            node.translation.x + offset.x,
            node.translation.y + offset.y,
            node.translation.z + offset.z
        };
        return XMMatrixAffineTransformation(
            XMLoadFloat3(&node.scale), XMVectorZero(),
            XMLoadFloat4(&node.rotation), XMLoadFloat3(&translation));
    };
    std::function<DirectX::XMMATRIX(int)> posedFor = [&](int index) -> DirectX::XMMATRIX {
        using namespace DirectX;
        if (index < 0 || index >= static_cast<int>(model_.nodes.size())) return XMMatrixIdentity();
        if (computed[index]) return globals[index];
        const Node& node = model_.nodes[index];
        XMMATRIX result = localFor(index); // local transform + animation offset
        if (node.parent >= 0) result = XMMatrixMultiply(result, posedFor(node.parent));

        // Clip rotations are authored in model space (X = nod, Z = arm raise). Apply
        // them around the joint's posed pivot instead of the model origin, otherwise
        // an arm rotation drags the whole limb through the torso.
        if (index < static_cast<int>(rotations.size())) {
            XMVECTOR quat = XMLoadFloat4(&rotations[index]);
            XMMATRIX rotation = XMMatrixRotationQuaternion(quat);
            XMFLOAT4X4 posed;
            XMStoreFloat4x4(&posed, result);
            XMVECTOR pivot = XMVectorSet(posed.m[3][0], posed.m[3][1], posed.m[3][2], 0.0f);
            XMMATRIX toPivot = XMMatrixTranslationFromVector(XMVectorNegate(pivot));
            XMMATRIX fromPivot = XMMatrixTranslationFromVector(pivot);
            XMMATRIX aroundJoint = XMMatrixMultiply(
                toPivot, XMMatrixMultiply(rotation, fromPivot));
            result = XMMatrixMultiply(aroundJoint, result);
        }
        globals[index] = result;
        computed[index] = true;
        return result;
    };
    for (size_t i = 0; i < skin.joints.size() && i < jointMatrices_.size(); ++i) {
        DirectX::XMMATRIX global = posedFor(skin.joints[i]);
        // Matrices from glTF are stored column-major, then transposed into DirectX's
        // row-major layout; in that layout the row-vector order is inverseBind * global.
        DirectX::XMMATRIX matrix = DirectX::XMMatrixMultiply(DirectX::XMLoadFloat4x4(&inverseBind[i]), global);
        DirectX::XMStoreFloat4x4(&jointMatrices_[i], matrix);
    }
}

void Renderer::PlayAnimation(const std::string& name) {
    std::string value = StringToLower(name);
    if (value == "wave") clip_ = Clip::Wave;
    else if (value == "nod") clip_ = Clip::Nod;
    else if (value == "happy") clip_ = Clip::Happy;
    else if (value == "shy") clip_ = Clip::Shy;
    else if (value == "think") clip_ = Clip::Think;
    else if (value == "dance") clip_ = Clip::Dance;
    else clip_ = Clip::Idle;
    clipName_ = clip_ == Clip::Idle ? "idle" : value;
    clipTime_ = 0.0f;
    clipLength_ = clip_ == Clip::Idle ? 0.0f :
                  clip_ == Clip::Dance ? 6.0f :
                  clip_ == Clip::Think ? 4.0f :
                  clip_ == Clip::Happy || clip_ == Clip::Shy ? 3.0f : 2.0f;
}

std::string Renderer::AnimationName() const { return clipName_; }

void Renderer::SetSpeechActivity(float activity) {
    float value = std::max(0.0f, std::min(1.0f, activity));
    if (std::fabs(value - speechActivity_) < 0.005f) return;
    speechActivity_ = value;
    morphTimer_ = 1.0f; // force a morph refresh on the next frame
}

bool Renderer::LoadModel(const std::wstring& path, std::string* error, std::string* info) {
    if (!device_) { if (error) *error = "renderer is not initialized"; return false; }
    lastPath_ = path;
    if (!BuildMeshes(error)) { status_ = "Load failed: " + (error ? *error : "unknown error"); return false; }
    if (info) *info = model_.Info();
    return true;
}

std::vector<std::string> Renderer::ExpressionNames() const {
    std::vector<std::string> names;
    for (const Expression& e : model_.expressions) names.push_back(e.name);
    return names;
}

bool Renderer::SetExpression(const std::string& name, float weight) {
    if (!loaded_) return false;
    bool found = false;
    for (const Expression& e : model_.expressions) if (e.name == name) found = true;
    if (!found) return false;
    activeExpression_.clear();
    activeExpression_[name] = std::max(0.0f, std::min(1.0f, weight));
    ApplyMorphs();
    status_ = "Expression: " + name;
    return true;
}

void Renderer::ClearExpressions() {
    activeExpression_.clear();
    ApplyMorphs();
    if (loaded_) status_ = "Expression: neutral";
}

void Renderer::ApplyMorphs() {
    auto applyWeight = [this](const std::string& name, float weight) {
        if (weight <= 0.001f) return;
        for (const Expression& expression : model_.expressions) {
            if (expression.name != name) continue;
            for (const ExpressionBind& bind : expression.binds) {
                if (bind.mesh < 0 || bind.mesh >= static_cast<int>(subMeshes_.size())) continue;
                SubMesh& sub = subMeshes_[bind.mesh];
                if (bind.index < 0 || bind.index >= static_cast<int>(sub.morphDeltas.size())) continue;
                const auto& delta = sub.morphDeltas[bind.index];
                float scaled = weight * bind.weight;
                for (size_t v = 0; v < sub.baseVertices.size() && v < delta.size(); ++v) {
                    sub.baseVertices[v].position.x += delta[v].x * scaled;
                    sub.baseVertices[v].position.y += delta[v].y * scaled;
                    sub.baseVertices[v].position.z += delta[v].z * scaled;
                }
            }
        }
    };

    // Start from the undeformed mesh every frame; morph weights are additive.
    for (SubMesh& sub : subMeshes_) {
        for (size_t v = 0; v < sub.baseVertices.size(); ++v)
            sub.baseVertices[v].position = sub.originalPositions[v];
    }

    for (const auto& active : activeExpression_) applyWeight(active.first, active.second);

    // Riko drives 'aa' from audio loudness. We have no microphone capture in the
    // native app, so the TTS thread supplies an equivalent speaking envelope and
    // Desiree cycles through the five Japanese vowels while talking.
    if (speechActivity_ > 0.001f) {
        static const char* visemes[] = { "aa", "ii", "uu", "ee", "oo" };
        int viseme = static_cast<int>(time_ * 6.7f) % 5;
        applyWeight(visemes[viseme], 0.85f * speechActivity_);
    }

    float blinkPhase = std::fmod(time_, 4.6f);
    float blink = std::max(0.0f, 1.0f - std::fabs(blinkPhase - 0.12f) / 0.11f);
    applyWeight("blink", blink * 0.95f);

    float clipEnvelope = clipLength_ > 0.0f
        ? std::sin(3.14159265f * std::min(1.0f, clipTime_ / clipLength_)) : 0.0f;
    if (clip_ == Clip::Happy) applyWeight("happy", 0.55f * clipEnvelope);
    else if (clip_ == Clip::Shy) applyWeight("shy", 0.55f * clipEnvelope);

    for (SubMesh& sub : subMeshes_) {
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (SUCCEEDED(context_->Map(sub.vertexBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            std::memcpy(mapped.pData, sub.baseVertices.data(), sizeof(Vertex) * sub.baseVertices.size());
            context_->Unmap(sub.vertexBuffer.Get(), 0);
        }
    }
}

void Renderer::Orbit(float dx, float dy) {
    yaw_ += dx * 0.008f;
    pitch_ = std::max(-1.2f, std::min(1.2f, pitch_ + dy * 0.008f));
}

void Renderer::Zoom(float delta) {
    distance_ = std::max(0.8f, std::min(12.0f, distance_ + delta * 0.002f));
}

void Renderer::ResetCamera() {
    yaw_ = 0.0f;
    pitch_ = 0.05f;
    const float fov = 0.72f;
    distance_ = std::max(0.5f, boundsRadius_ / std::tan(fov * 0.5f) * 1.45f);
}

void Renderer::SetViewportRect(int x, int y, int width, int height) {
    viewportX_ = std::max(0, x);
    viewportY_ = std::max(0, y);
    viewportWidth_ = std::max(1, width);
    viewportHeight_ = std::max(1, height);
}

void Renderer::UpdateCamera(int width, int height) {
    MatrixCb matrices = {};
    DirectX::XMVECTOR target = DirectX::XMLoadFloat3(&boundsCenter_);
    DirectX::XMVECTOR eye = DirectX::XMVectorAdd(target,
        DirectX::XMVectorSet(std::sin(yaw_) * distance_, std::sin(pitch_) * distance_,
                             std::cos(yaw_) * distance_, 0.0f));
    DirectX::XMMATRIX view = DirectX::XMMatrixLookAtLH(eye, target,
        DirectX::XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
    float nearPlane = std::max(0.01f, boundsRadius_ * 0.001f);
    float farPlane = std::max(100.0f, distance_ + boundsRadius_ * 6.0f);
    DirectX::XMMATRIX projection = DirectX::XMMatrixPerspectiveFovLH(0.72f,
        static_cast<float>(width) / std::max(1, height), nearPlane, farPlane);
    float breathe = std::sin(time_ * 1.4f) * 0.004f;
    DirectX::XMMATRIX world = DirectX::XMMatrixMultiply(
        DirectX::XMMatrixScaling(1.0f, 1.0f + breathe, 1.0f),
        DirectX::XMMatrixTranslation(0.0f, breathe, 0.0f));
    DirectX::XMStoreFloat4x4(&matrices.world, world);
    DirectX::XMStoreFloat4x4(&matrices.view, view);
    DirectX::XMStoreFloat4x4(&matrices.projection, projection);
    matrices.boneCount = boneCount_;
    matrices.padding = { 0, 0, 0 };
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (SUCCEEDED(context_->Map(matrixCb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        std::memcpy(mapped.pData, &matrices, sizeof(matrices));
        context_->Unmap(matrixCb_.Get(), 0);
    }

    if (boneBuffer_ && !jointMatrices_.empty() &&
        SUCCEEDED(context_->Map(boneBuffer_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        size_t count = std::min<size_t>(boneCount_, jointMatrices_.size());
        uint8_t* destination = static_cast<uint8_t*>(mapped.pData);
        for (size_t i = 0; i < count; ++i) {
            const XMFLOAT4X4& source = jointMatrices_[i];
            XMFLOAT4X4 columnMajor = {};
            for (int row = 0; row < 4; ++row)
                for (int col = 0; col < 4; ++col)
                    columnMajor.m[col][row] = source.m[row][col];
            std::memcpy(destination + i * sizeof(XMFLOAT4X4), &columnMajor,
                        sizeof(XMFLOAT4X4));
        }
        context_->Unmap(boneBuffer_.Get(), 0);
    }

    LightCb light = {};
    light.direction = { -0.4f, -0.8f, 0.5f };
    light.time = time_;
    DirectX::XMFLOAT3 eyePosition;
    DirectX::XMStoreFloat3(&eyePosition, eye);
    light.camera = eyePosition;
    if (SUCCEEDED(context_->Map(lightCb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        std::memcpy(mapped.pData, &light, sizeof(light));
        context_->Unmap(lightCb_.Get(), 0);
    }
}

void Renderer::Render() {
    if (!device_ || !context_ || !swapChain_ || !renderTarget_ || !matrixCb_) return;
    RECT rect = {};
    GetClientRect(hwnd_, &rect);
    int width = static_cast<int>(std::max<LONG>(1, rect.right - rect.left));
    int height = static_cast<int>(std::max<LONG>(1, rect.bottom - rect.top));
    DXGI_SWAP_CHAIN_DESC desc = {};
    swapChain_->GetDesc(&desc);
    if (desc.BufferDesc.Width != static_cast<UINT>(width) || desc.BufferDesc.Height != static_cast<UINT>(height)) {
        renderTarget_.Reset(); depthView_.Reset(); depthTexture_.Reset();
        if (SUCCEEDED(swapChain_->ResizeBuffers(2, width, height, DXGI_FORMAT_B8G8R8A8_UNORM, 0))) CreateTargets();
    }
    auto now = std::chrono::steady_clock::now();
    float dt = 1.0f / 60.0f;
    if (lastFrame_.time_since_epoch().count() != 0)
        dt = std::min(0.1f, std::max(0.0f,
            std::chrono::duration<float>(now - lastFrame_).count()));
    lastFrame_ = now;
    time_ += dt;
    if (clipLength_ > 0.0f) {
        clipTime_ += dt;
        if (clipTime_ >= clipLength_) {
            clip_ = Clip::Idle;
            clipName_ = "idle";
            clipTime_ = 0.0f;
            clipLength_ = 0.0f;
        }
    }
    if (loaded_ && !model_.expressions.empty()) {
        morphTimer_ += dt;
        float interval = speechActivity_ > 0.001f ? 1.0f / 24.0f : 1.0f / 12.0f;
        if (morphTimer_ >= interval) {
            morphTimer_ = 0.0f;
            ApplyMorphs();
        }
    }
    if (loaded_ && !model_.skins.empty()) ComputeJointMatrices();

    float clearColor[4];
    if (desktop_) {
        // Desktop overlay: clear to fully transparent so the wallpaper shows through.
        clearColor[0] = 0.0f; clearColor[1] = 0.0f; clearColor[2] = 0.0f; clearColor[3] = 0.0f;
    } else {
        clearColor[0] = 0.055f; clearColor[1] = 0.047f; clearColor[2] = 0.078f; clearColor[3] = 1.0f;
    }
    context_->OMSetRenderTargets(1, renderTarget_.GetAddressOf(), depthView_.Get());
    context_->ClearRenderTargetView(renderTarget_.Get(), clearColor);
    context_->ClearDepthStencilView(depthView_.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);

    int vx = std::min(std::max(0, viewportX_), std::max(0, width - 1));
    int vy = std::min(std::max(0, viewportY_), std::max(0, height - 1));
    int vw = std::max(1, std::min(viewportWidth_, width - vx));
    int vh = std::max(1, std::min(viewportHeight_, height - vy));
    D3D11_RECT sceneRect = { static_cast<LONG>(vx), static_cast<LONG>(vy),
                             static_cast<LONG>(vx + vw), static_cast<LONG>(vy + vh) };
    context_->RSSetScissorRects(1, &sceneRect);
    D3D11_VIEWPORT viewport = {};
    viewport.TopLeftX = static_cast<float>(vx);
    viewport.TopLeftY = static_cast<float>(vy);
    viewport.Width = static_cast<float>(vw);
    viewport.Height = static_cast<float>(vh);
    viewport.MaxDepth = 1.0f;
    context_->RSSetViewports(1, &viewport);
    context_->RSSetState(rasterizer_.Get());

    UpdateCamera(vw, vh);
    context_->IASetInputLayout(inputLayout_.Get());
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->VSSetShader(vertexShader_.Get(), nullptr, 0);
    context_->VSSetConstantBuffers(0, 1, matrixCb_.GetAddressOf());
    context_->VSSetShaderResources(0, 1, boneSrv_.GetAddressOf());
    context_->PSSetConstantBuffers(2, 1, materialCb_.GetAddressOf());
    context_->PSSetConstantBuffers(3, 1, lightCb_.GetAddressOf());
    context_->PSSetSamplers(0, 1, sampler_.GetAddressOf());

    for (const SubMesh& sub : subMeshes_) {
        XMFLOAT4 color = { 0.75f, 0.72f, 0.78f, 1.0f };
        bool useTexture = false;
        bool blend = false;
        if (sub.material >= 0 && sub.material < static_cast<int>(model_.materials.size())) {
            color = model_.materials[sub.material].baseColor;
            useTexture = model_.materials[sub.material].baseColorTexture >= 0;
            blend = color.w < 0.99f;
        }
        MaterialCb material = {};
        material.color = color;
        material.useTexture = useTexture ? 1.0f : 0.0f;
        material.alphaCutoff = 0.35f;
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (SUCCEEDED(context_->Map(materialCb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            std::memcpy(mapped.pData, &material, sizeof(material));
            context_->Unmap(materialCb_.Get(), 0);
        }
        ID3D11ShaderResourceView* resource = nullptr;
        if (useTexture && sub.material >= 0 && sub.material < static_cast<int>(model_.materials.size())) {
            int image = model_.materials[sub.material].baseColorTexture;
            auto it = textures_.find(image);
            if (it != textures_.end()) resource = it->second.Get();
        }
        context_->PSSetShaderResources(0, 1, &resource);
        context_->PSSetShader(blend ? pixelShaderBlend_.Get() : pixelShaderClip_.Get(), nullptr, 0);
        context_->OMSetBlendState(blend ? blendState_.Get() : nullptr, nullptr, 0xFFFFFFFF);
        context_->OMSetDepthStencilState(blend ? depthBlend_.Get() : depthClip_.Get(), 1);

        UINT stride = sizeof(Vertex);
        UINT offset = 0;
        context_->IASetVertexBuffers(0, 1, sub.vertexBuffer.GetAddressOf(), &stride, &offset);
        context_->IASetIndexBuffer(sub.indexBuffer.Get(), DXGI_FORMAT_R32_UINT, 0);
        context_->DrawIndexed(sub.indexCount, 0, 0);
    }

    if (imguiReady_) {
        ImGui_ImplWin32_NewFrame();
        ImGui_ImplDX11_NewFrame();
        ImGui::NewFrame();
        if (imguiDraw_) imguiDraw_();
        ImGui::Render();

        D3D11_VIEWPORT fullViewport = {};
        fullViewport.Width = static_cast<float>(width);
        fullViewport.Height = static_cast<float>(height);
        fullViewport.MaxDepth = 1.0f;
        context_->RSSetViewports(1, &fullViewport);
        context_->RSSetScissorRects(0, nullptr);
        context_->OMSetRenderTargets(1, renderTarget_.GetAddressOf(), nullptr);
        context_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
        context_->OMSetDepthStencilState(nullptr, 0);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    }

    // Verification hook: create data/capture_frame.request while the GUI is
    // running and the next composited frame is written to data/frame_capture.png.
    captureCheckTimer_ += dt;
    if (captureCheckTimer_ >= 0.25f) {
        captureCheckTimer_ = 0.0f;
        CheckCaptureRequest();
    }

    swapChain_->Present(1, 0);
}

void Renderer::CheckCaptureRequest() {
    std::wstring dataDir = JoinPath(ExeDirectory(), L"data");
    std::wstring request = JoinPath(dataDir, L"capture_frame.request");
    if (!FileExists(request)) return;
    std::wstring output = JoinPath(dataDir, L"frame_capture.png");
    DeleteFileW(request.c_str());

    // Dump the exact pose used for this frame next to the screenshot so a clip
    // can be verified without trusting the eye alone. jointMatrices_ are skin
    // deltas: identity at rest, non-zero translation/rotation when a bone moves.
    {
        std::ostringstream debug;
        debug << "clip=" << clipName_ << " clipTime=" << clipTime_
              << " time=" << time_ << " speech=" << speechActivity_ << "\n";
        auto jointSlot = [this](int node) -> int {
            if (model_.skins.empty()) return -1;
            const std::vector<int>& joints = model_.skins[0].joints;
            for (size_t i = 0; i < joints.size(); ++i)
                if (joints[i] == node) return static_cast<int>(i);
            return -1;
        };
        auto logBone = [&](const char* label, int node) {
            int slot = jointSlot(node);
            debug << label << " node=" << node << " slot=" << slot;
            if (slot < 0 || slot >= static_cast<int>(jointMatrices_.size())) {
                debug << " missing\n";
                return;
            }
            const XMFLOAT4X4& m = jointMatrices_[slot];
            float trace = m.m[0][0] + m.m[1][1] + m.m[2][2];
            float cosine = std::max(-1.0f, std::min(1.0f, (trace - 1.0f) * 0.5f));
            float degrees = std::acos(cosine) * 180.0f / 3.14159265f;
            debug << " offset=(" << m.m[3][0] << "," << m.m[3][1] << "," << m.m[3][2] << ")"
                  << " rotation=" << degrees << "deg\n";
        };
        logBone("head", animRig_.head);
        logBone("upperBody", animRig_.upperBody);
        logBone("hips", animRig_.hips);
        logBone("leftUpperArm", animRig_.leftUpperArm);
        logBone("leftLowerArm", animRig_.leftLowerArm);
        logBone("leftHand", animRig_.leftHand);
        logBone("rightUpperArm", animRig_.rightUpperArm);
        logBone("rightLowerArm", animRig_.rightLowerArm);
        logBone("rightHand", animRig_.rightHand);
        WriteFileTextAtomic(JoinPath(dataDir, L"animation_debug.txt"), debug.str());
    }

    ComPtr<ID3D11Texture2D> backBuffer;
    if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&backBuffer)))) return;
    D3D11_TEXTURE2D_DESC desc = {};
    backBuffer->GetDesc(&desc);
    D3D11_TEXTURE2D_DESC stagingDesc = desc;
    stagingDesc.Usage = D3D11_USAGE_STAGING;
    stagingDesc.BindFlags = 0;
    stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    stagingDesc.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(device_->CreateTexture2D(&stagingDesc, nullptr, &staging))) return;
    context_->CopyResource(staging.Get(), backBuffer.Get());

    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(context_->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return;
    std::vector<uint8_t> rgba(static_cast<size_t>(desc.Width) * desc.Height * 4);
    for (UINT y = 0; y < desc.Height; ++y) {
        const uint8_t* src = static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch;
        uint8_t* dst = rgba.data() + static_cast<size_t>(y) * desc.Width * 4;
        for (UINT x = 0; x < desc.Width; ++x) {
            dst[x * 4 + 0] = src[x * 4 + 2];
            dst[x * 4 + 1] = src[x * 4 + 1];
            dst[x * 4 + 2] = src[x * 4 + 0];
            dst[x * 4 + 3] = src[x * 4 + 3];
        }
    }
    context_->Unmap(staging.Get(), 0);
    SaveBytes(output, EncodePng(rgba, static_cast<int>(desc.Width), static_cast<int>(desc.Height)));
}

std::string Renderer::Status() const {
    if (!loaded_) return "No model loaded. Use Load Model to choose a .vrm/.pmx file.";
    return status_;
}

} // namespace ds
