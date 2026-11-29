#pragma once
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <string>
#include <vector>
#include <map>
#include <chrono>
#include <functional>
#include <utility>
#include "Vrm.h"

namespace ds {

using Microsoft::WRL::ComPtr;

class Renderer {
public:
    bool Init(HWND hwnd, std::string* error);
    void Shutdown();
    bool LoadModel(const std::wstring& path, std::string* error, std::string* info);
    void Render();

    void Orbit(float dx, float dy);
    void Zoom(float delta);
    void ResetCamera();
    void SetViewportRect(int x, int y, int width, int height);

    bool SetExpression(const std::string& name, float weight);
    void ClearExpressions();
    std::vector<std::string> ExpressionNames() const;

    // Animation: idle always runs; named clips layer on top and return to idle.
    void PlayAnimation(const std::string& name);
    std::string AnimationName() const;

    // Approximate viseme/loudness signal from the TTS thread (0..1). The renderer
    // turns it into mouth morphs and small body gestures, like Riko's loudness
    // driven lip sync but without depending on browser audio APIs.
    void SetSpeechActivity(float activity);

    bool HasModel() const { return loaded_; }
    std::string Status() const;

    // Desktop overlay: transparent clear color instead of the dark studio background.
    void SetDesktopMode(bool enabled) { desktop_ = enabled; }
    bool DesktopMode() const { return desktop_; }

    // Both the 3D scene and Dear ImGui share one swap chain on the main window.
    void SetImGuiDraw(std::function<void()> draw) { imguiDraw_ = std::move(draw); }

private:
    struct Vertex {
        XMFLOAT3 position;
        XMFLOAT3 normal;
        XMFLOAT2 uv;
        XMFLOAT4 joints;
        XMFLOAT4 weights;
    };

    struct SubMesh {
        ComPtr<ID3D11Buffer> vertexBuffer;
        ComPtr<ID3D11Buffer> indexBuffer;
        UINT indexCount = 0;
        int material = -1;
        int meshIndex = -1;
        std::vector<Vertex> baseVertices;          // CPU mirror, also used for morph updates
        std::vector<XMFLOAT3> originalPositions;
        std::vector<std::vector<XMFLOAT3>> morphDeltas;
        bool skinned = false;
    };

    struct MatrixCb { XMFLOAT4X4 world, view, projection; UINT boneCount; XMFLOAT3 padding; };
    struct MaterialCb { XMFLOAT4 color; float useTexture; float alphaCutoff; float padding[2]; };

    struct AnimRig {
        int head = -1, neck = -1, upperBody = -1, upperBody2 = -1, hips = -1;
        int leftShoulder = -1, rightShoulder = -1;
        int leftUpperArm = -1, rightUpperArm = -1;
        int leftLowerArm = -1, rightLowerArm = -1;
        int leftHand = -1, rightHand = -1;
    };
    enum class Clip { Idle, Wave, Nod, Happy, Shy, Think, Dance };
    struct LightCb { XMFLOAT3 direction; float time; XMFLOAT3 camera; float padding; };

    HWND hwnd_ = nullptr;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<IDXGISwapChain> swapChain_;
    ComPtr<ID3D11RenderTargetView> renderTarget_;
    ComPtr<ID3D11DepthStencilView> depthView_;
    ComPtr<ID3D11Texture2D> depthTexture_;
    ComPtr<ID3D11InputLayout> inputLayout_;
    ComPtr<ID3D11VertexShader> vertexShader_;
    ComPtr<ID3D11PixelShader> pixelShaderClip_;
    ComPtr<ID3D11PixelShader> pixelShaderBlend_;
    ComPtr<ID3D11Buffer> matrixCb_;
    ComPtr<ID3D11Buffer> boneBuffer_;
    ComPtr<ID3D11ShaderResourceView> boneSrv_;
    UINT boneCount_ = 1;
    ComPtr<ID3D11Buffer> materialCb_;
    ComPtr<ID3D11Buffer> lightCb_;
    ComPtr<ID3D11SamplerState> sampler_;
    ComPtr<ID3D11BlendState> blendState_;
    ComPtr<ID3D11RasterizerState> rasterizer_;
    ComPtr<ID3D11DepthStencilState> depthClip_;
    ComPtr<ID3D11DepthStencilState> depthBlend_;

    VrmModel model_;
    std::wstring lastPath_;
    std::vector<SubMesh> subMeshes_;
    std::map<int, ComPtr<ID3D11ShaderResourceView>> textures_;
    std::map<std::string, float> activeExpression_;
    std::vector<XMFLOAT4X4> jointMatrices_;
    AnimRig animRig_;
    Clip clip_ = Clip::Idle;
    std::string clipName_ = "idle";
    float clipTime_ = 0.0f;
    float clipLength_ = 0.0f;
    float speechActivity_ = 0.0f;
    float morphTimer_ = 0.0f;
    float captureCheckTimer_ = 0.0f;

    float yaw_ = 0.0f;
    float pitch_ = 0.02f;
    float distance_ = 3.2f;
    XMFLOAT3 boundsCenter_ = { 0.0f, 1.3f, 0.0f };
    float boundsRadius_ = 1.0f;
    float time_ = 0.0f;
    std::chrono::steady_clock::time_point lastFrame_;
    int viewportX_ = 0;
    int viewportY_ = 0;
    int viewportWidth_ = 1;
    int viewportHeight_ = 1;
    bool loaded_ = false;
    bool desktop_ = false; // transparent viewport: clear to alpha 0 so the desktop shows through
    bool imguiReady_ = false;
    std::function<void()> imguiDraw_;
    std::string status_;

    bool CreateDevice(std::string* error);
    bool CreateTargets();
    bool CreateShaders(std::string* error);
    void ClearModel();
    bool BuildMeshes(std::string* error);
    ComPtr<ID3D11ShaderResourceView> MakeTexture(const ImageData& image);
    void CreateBoneBuffer(size_t count);
    void DetectAnimRig();
    void BuildAnimationPose(std::vector<XMFLOAT4>& rotations,
                            std::vector<XMFLOAT3>& translations);
    void ComputeJointMatrices();
    void ApplyMorphs();
    void UpdateCamera(int width, int height);
    void CheckCaptureRequest();
};

} // namespace ds
