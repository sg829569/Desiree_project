#pragma once
#include <string>
#include <vector>
#include <cstdint>
#include <DirectXMath.h>

namespace ds {

using DirectX::XMFLOAT2;
using DirectX::XMFLOAT3;
using DirectX::XMFLOAT4;
using DirectX::XMFLOAT4X4;

struct BufferView {
    uint64_t offset = 0;
    uint64_t length = 0;
    uint32_t stride = 0;
};

struct Accessor {
    int bufferView = -1;
    int componentType = 0;
    int count = 0;
    int type = 0;   // 1 scalar, 2 vec2, 3 vec3, 4 vec4, 16 mat4
    uint64_t byteOffset = 0;
    bool normalized = false;
    uint32_t Stride(const std::vector<BufferView>& views) const;
};

struct Primitive {
    int mode = 4;
    int indices = -1;
    int position = -1;
    int normal = -1;
    int uv = -1;
    int joints = -1;
    int weights = -1;
    std::vector<int> targetPosition;
    std::vector<int> targetNormal;
    int material = -1;
};

struct Mesh {
    std::vector<Primitive> primitives;
    std::vector<std::string> targetNames;
};

struct Node {
    std::string name;
    int mesh = -1;
    int skin = -1;
    int parent = -1;
    std::vector<int> children;
    bool hasMatrix = false;
    XMFLOAT4X4 local;
    XMFLOAT3 translation = { 0, 0, 0 };
    XMFLOAT4 rotation = { 0, 0, 0, 1 };
    XMFLOAT3 scale = { 1, 1, 1 };
    std::vector<float> weights;
};

struct Skin {
    std::vector<int> joints;
    int inverseBindMatrices = -1;
};

struct Material {
    XMFLOAT4 baseColor = { 1, 1, 1, 1 };
    int baseColorTexture = -1;
    bool doubleSided = false;
    float alphaCutoff = 0.5f;
};

struct ImageData {
    std::vector<uint8_t> bytes;
    std::string mime;
    uint32_t width = 0;   // set for pre-decoded raw-bgra images (e.g. PMX TGA textures)
    uint32_t height = 0;
};

struct ExpressionBind {
    int mesh = -1;
    int index = -1;
    float weight = 1.0f;
};

struct Expression {
    std::string name;
    std::vector<ExpressionBind> binds;
};

struct VrmModel {
    bool loaded = false;
    std::string error;
    std::string format;  // "VRM 1.0", "VRM 0.x" or "glTF 2.0"
    std::string title;
    std::vector<uint8_t> binary;
    std::vector<BufferView> views;
    std::vector<Accessor> accessors;
    std::vector<Mesh> meshes;
    std::vector<Node> nodes;
    std::vector<Skin> skins;
    std::vector<Material> materials;
    std::vector<ImageData> images;
    std::vector<int> roots;
    std::vector<Expression> expressions;

    std::string Info() const;
};

bool LoadVrm(const std::wstring& path, VrmModel& model);

// MikuMikuDance PMX 2.0/2.1 (geometry + materials + textures + bone skinning;
// IK/rigid-body physics and PMX morphs are not simulated).
bool LoadPmx(const std::wstring& path, VrmModel& model);
bool LoadPmxData(const std::wstring& path, const std::vector<uint8_t>& bytes, VrmModel& model);

// Reads an accessor into floats (components per element inferred from the accessor type).
bool ReadAccessorFloats(const VrmModel& model, int accessorIndex, std::vector<float>& out);
bool ReadAccessorIndices(const VrmModel& model, int accessorIndex, std::vector<uint32_t>& out);

} // namespace ds
