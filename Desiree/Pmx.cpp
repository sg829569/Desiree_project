#include "Vrm.h"
#include "Util.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>

namespace ds {
namespace {

std::vector<uint8_t> ReadAllBytes(const std::wstring& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return {};
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

std::string DecodeText(const std::vector<uint8_t>& data, size_t offset, size_t length, int encoding) {
    if (encoding == 0) { // UTF-16LE
        std::wstring wide;
        wide.reserve(length / 2);
        for (size_t i = 0; i + 1 < length; i += 2) {
            uint16_t ch = static_cast<uint16_t>(data[offset + i]) |
                          static_cast<uint16_t>(data[offset + i + 1] << 8);
            wide.push_back(static_cast<wchar_t>(ch));
        }
        return WideToUtf8(wide);
    }
    std::string text(reinterpret_cast<const char*>(data.data() + offset), length);
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }
    return text;
}

class PmxReader {
public:
    explicit PmxReader(const std::vector<uint8_t>& data) : data_(data) {}

    bool Ok() const { return ok_; }

    bool U8(uint8_t& value) {
        if (!Ensure(1)) return false;
        value = data_[pos_++];
        return true;
    }
    bool I8(int8_t& value) {
        uint8_t raw = 0;
        if (!U8(raw)) return false;
        value = static_cast<int8_t>(raw);
        return true;
    }
    bool U16(uint16_t& value) {
        if (!Ensure(2)) return false;
        value = static_cast<uint16_t>(data_[pos_] | (data_[pos_ + 1] << 8));
        pos_ += 2;
        return true;
    }
    bool I16(int16_t& value) {
        uint16_t raw = 0;
        if (!U16(raw)) return false;
        value = static_cast<int16_t>(raw);
        return true;
    }
    bool U32(uint32_t& value) {
        if (!Ensure(4)) return false;
        value = static_cast<uint32_t>(data_[pos_]) |
                (static_cast<uint32_t>(data_[pos_ + 1]) << 8) |
                (static_cast<uint32_t>(data_[pos_ + 2]) << 16) |
                (static_cast<uint32_t>(data_[pos_ + 3]) << 24);
        pos_ += 4;
        return true;
    }
    bool I32(int32_t& value) {
        uint32_t raw = 0;
        if (!U32(raw)) return false;
        value = static_cast<int32_t>(raw);
        return true;
    }
    bool F32(float& value) {
        uint32_t raw = 0;
        if (!U32(raw)) return false;
        std::memcpy(&value, &raw, 4);
        return true;
    }
    bool Skip(size_t count) {
        if (!Ensure(count)) return false;
        pos_ += count;
        return true;
    }
    bool Text(int encoding, std::string& out) {
        int32_t length = 0;
        if (!I32(length) || length < 0 || !Ensure(static_cast<size_t>(length))) return false;
        out = DecodeText(data_, pos_, static_cast<size_t>(length), encoding);
        pos_ += static_cast<size_t>(length);
        return true;
    }
    int Index(int byteSize, bool isSigned) {
        if (byteSize == 1) {
            if (isSigned) { int8_t v = 0; return I8(v) ? v : -1; }
            uint8_t v = 0; return U8(v) ? static_cast<int>(v) : -1;
        }
        if (byteSize == 2) {
            if (isSigned) { int16_t v = 0; return I16(v) ? v : -1; }
            uint16_t v = 0; return U16(v) ? static_cast<int>(v) : -1;
        }
        if (byteSize == 4) {
            if (isSigned) { int32_t v = 0; return I32(v) ? v : -1; }
            uint32_t v = 0; return U32(v) ? static_cast<int>(v) : -1;
        }
        ok_ = false;
        return -1;
    }

private:
    bool Ensure(size_t count) const {
        return ok_ && pos_ <= data_.size() && count <= data_.size() - pos_;
    }

    const std::vector<uint8_t>& data_;
    size_t pos_ = 0;
    bool ok_ = true;
};

std::wstring DirectoryOf(const std::wstring& path) {
    size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
}

std::string ExtensionOf(const std::string& path) {
    size_t dot = path.find_last_of('.');
    return dot == std::string::npos ? std::string() : StringToLower(path.substr(dot));
}

std::wstring ResolveTexturePath(const std::wstring& pmxPath, const std::string& raw) {
    std::string normalized = Trim(ReplaceAll(raw, "\\", "/"));
    if (normalized.empty()) return std::wstring();
    std::wstring wide = Utf8ToWide(normalized);
    if ((normalized.size() >= 2 && std::isalpha(static_cast<unsigned char>(normalized[0])) && normalized[1] == ':') ||
        normalized.rfind("//", 0) == 0) {
        return wide;
    }

    std::wstring directory = DirectoryOf(pmxPath);
    size_t slash = normalized.find_last_of('/');
    std::wstring fileName = Utf8ToWide(slash == std::string::npos ? normalized : normalized.substr(slash + 1));
    std::wstring bases[] = {
        directory,
        JoinPath(directory, L"tex"),
        JoinPath(directory, L"toon"),
        JoinPath(directory, L"sp")
    };
    for (const std::wstring& base : bases) {
        if (base.empty()) continue;
        std::wstring candidate = JoinPath(base, wide);
        if (FileExists(candidate)) return candidate;
        candidate = JoinPath(base, fileName);
        if (FileExists(candidate)) return candidate;
    }
    return JoinPath(directory, wide);
}

bool DecodeTga(const std::vector<uint8_t>& source, ImageData& image) {
    if (source.size() < 18) return false;
    uint8_t idLength = source[0];
    uint8_t colorMapType = source[1];
    uint8_t imageType = source[2];
    uint16_t width = static_cast<uint16_t>(source[12] | (source[13] << 8));
    uint16_t height = static_cast<uint16_t>(source[14] | (source[15] << 8));
    uint8_t pixelDepth = source[16];
    uint8_t descriptor = source[17];
    if (colorMapType != 0 || (imageType != 2 && imageType != 10) ||
        (pixelDepth != 24 && pixelDepth != 32) || !width || !height) {
        return false;
    }

    size_t cursor = 18 + idLength;
    if (cursor > source.size()) return false;
    const size_t bytesPerPixel = pixelDepth / 8;
    const size_t total = static_cast<size_t>(width) * height;
    std::vector<uint8_t> pixels(total * 4, 0);
    size_t written = 0;

    auto readPixel = [&](uint8_t* destination) -> bool {
        if (cursor + bytesPerPixel > source.size()) return false;
        destination[0] = source[cursor];      // TGA is B,G,R,(A) -- already BGRA order.
        destination[1] = source[cursor + 1];
        destination[2] = source[cursor + 2];
        destination[3] = bytesPerPixel == 4 ? source[cursor + 3] : 255;
        cursor += bytesPerPixel;
        return true;
    };

    if (imageType == 2) {
        for (size_t i = 0; i < total; ++i) {
            if (!readPixel(&pixels[i * 4])) return false;
        }
    } else {
        uint8_t repeated[4] = {};
        while (written < total) {
            if (cursor >= source.size()) return false;
            uint8_t packet = source[cursor++];
            size_t count = static_cast<size_t>(packet & 0x7F) + 1;
            if (count > total - written) return false;
            if (packet & 0x80) {
                if (!readPixel(repeated)) return false;
                for (size_t i = 0; i < count; ++i)
                    std::memcpy(&pixels[(written + i) * 4], repeated, 4);
            } else {
                for (size_t i = 0; i < count; ++i) {
                    if (!readPixel(&pixels[(written + i) * 4])) return false;
                }
            }
            written += count;
        }
    }

    // TGA's default origin is bottom-left; D3D/WIC textures are top-left.
    if (!(descriptor & 0x20)) {
        std::vector<uint8_t> flipped(pixels.size());
        size_t rowBytes = static_cast<size_t>(width) * 4;
        for (size_t y = 0; y < height; ++y)
            std::memcpy(&flipped[y * rowBytes], &pixels[(height - 1 - y) * rowBytes], rowBytes);
        pixels.swap(flipped);
    }

    image.bytes = std::move(pixels);
    image.mime = "raw-bgra";
    image.width = width;
    image.height = height;
    return true;
}

ImageData LoadTextureImage(const std::wstring& path, const std::string& extension) {
    ImageData image;
    if (extension == ".sph" || extension == ".spa" || extension == ".toon") return image;
    std::vector<uint8_t> bytes = ReadAllBytes(path);
    if (bytes.empty()) return image;
    if (extension == ".tga") {
        if (!DecodeTga(bytes, image)) return ImageData();
        return image;
    }
    image.bytes = std::move(bytes);
    image.mime = extension;
    return image;
}

int AddAccessor(VrmModel& model, const void* data, size_t byteCount, int count, int type, int componentType) {
    while (model.binary.size() % 4 != 0) model.binary.push_back(0);
    BufferView view;
    view.offset = model.binary.size();
    view.length = byteCount;
    view.stride = 0;
    const uint8_t* begin = static_cast<const uint8_t*>(data);
    model.binary.insert(model.binary.end(), begin, begin + byteCount);
    model.views.push_back(view);

    Accessor accessor;
    accessor.bufferView = static_cast<int>(model.views.size() - 1);
    accessor.componentType = componentType;
    accessor.count = count;
    accessor.type = type;
    accessor.byteOffset = 0;
    model.accessors.push_back(accessor);
    return static_cast<int>(model.accessors.size() - 1);
}

struct PmxMaterial {
    XMFLOAT4 diffuse = { 1, 1, 1, 1 };
    int texture = -1;
    uint8_t flags = 0;
    std::string name;
};

struct PmxBone {
    XMFLOAT3 position = { 0, 0, 0 }; // absolute position in model space
    int parent = -1;
    std::string name;
};

// Reads one PMX bone record. We keep position/parent/name for skinning; IK and
// display metadata are consumed but not simulated.
bool ReadPmxBone(PmxReader& reader, int encoding, int boneIndexSize, PmxBone& bone) {
    std::string local, universal;
    if (!reader.Text(encoding, local) || !reader.Text(encoding, universal)) return false;
    bone.name = universal.empty() ? local : universal;
    if (!reader.F32(bone.position.x) || !reader.F32(bone.position.y) || !reader.F32(bone.position.z)) return false;
    bone.parent = reader.Index(boneIndexSize, true);
    int32_t layer = 0;
    uint16_t flags = 0;
    if (!reader.I32(layer) || !reader.U16(flags)) return false;

    if (flags & 0x0001) {           // indexed tail position
        reader.Index(boneIndexSize, true);
    } else {                        // tail offset vec3
        if (!reader.Skip(12)) return false;
    }
    // Bit positions follow the PMX 2.0/2.1 spec: inherit rotation = bit 8,
    // inherit translation = bit 9, fixed axis = bit 10, local axis = bit 11,
    // external parent = bit 13.
    if (flags & (0x0100 | 0x0200)) { // inherit rotation / translation
        reader.Index(boneIndexSize, true);
        float inheritInfluence = 0.0f;
        if (!reader.F32(inheritInfluence)) return false;
    }
    if (flags & 0x0400) {           // fixed axis vec3
        if (!reader.Skip(12)) return false;
    }
    if (flags & 0x0800) {           // local coordinate X/Z vectors
        if (!reader.Skip(24)) return false;
    }
    if (flags & 0x2000) {           // external parent (4-byte signed int)
        int32_t externalParent = 0;
        if (!reader.I32(externalParent)) return false;
    }
    if (flags & 0x0020) {           // IK: target, limits, links
        reader.Index(boneIndexSize, true);
        int32_t loopCount = 0, linkCount = 0;
        float limitAngle = 0.0f;
        if (!reader.I32(loopCount) || !reader.F32(limitAngle) || !reader.I32(linkCount)) return false;
        for (int32_t link = 0; link < linkCount; ++link) {
            reader.Index(boneIndexSize, true);
            uint8_t angleLimited = 0;
            if (!reader.U8(angleLimited)) return false;
            if (angleLimited && !reader.Skip(24)) return false;
        }
    }
    return reader.Ok();
}

} // namespace

bool LoadPmx(const std::wstring& path, VrmModel& model) {
    std::vector<uint8_t> bytes = ReadAllBytes(path);
    if (bytes.empty()) { model.error = "cannot open file"; return false; }
    return LoadPmxData(path, bytes, model);
}

bool LoadPmxData(const std::wstring& path, const std::vector<uint8_t>& bytes, VrmModel& model) {
    model = VrmModel();
    auto fail = [&](const char* reason) {
        model.error = std::string("bad PMX: ") + reason;
        return false;
    };
    if (bytes.size() < 24 || std::memcmp(bytes.data(), "PMX ", 4) != 0) return fail("invalid signature");

    PmxReader reader(bytes);
    reader.Skip(4);
    float version = 0.0f;
    if (!reader.F32(version) || version < 2.0f) return fail("unsupported version");
    uint8_t globalCount = 0;
    if (!reader.U8(globalCount) || globalCount < 8) return fail("bad header globals");
    std::vector<uint8_t> globals;
    globals.resize(globalCount);
    for (uint8_t& value : globals) {
        if (!reader.U8(value)) return fail("truncated header globals");
    }
    const int textEncoding = globals[0] == 1 ? 1 : 0;
    const int additionalVec4 = globals[1];
    const int vertexIndexSize = globals[2];
    const int textureIndexSize = globals[3];
    const int materialIndexSize = globals[4];
    const int boneIndexSize = globals[5];
    if (additionalVec4 < 0 || additionalVec4 > 4 ||
        (vertexIndexSize != 1 && vertexIndexSize != 2 && vertexIndexSize != 4) ||
        (textureIndexSize != 1 && textureIndexSize != 2 && textureIndexSize != 4) ||
        (materialIndexSize != 1 && materialIndexSize != 2 && materialIndexSize != 4) ||
        (boneIndexSize != 1 && boneIndexSize != 2 && boneIndexSize != 4)) {
        return fail("unsupported index sizes");
    }

    std::string nameLocal, nameUniversal, commentsLocal, commentsUniversal;
    if (!reader.Text(textEncoding, nameLocal) || !reader.Text(textEncoding, nameUniversal) ||
        !reader.Text(textEncoding, commentsLocal) || !reader.Text(textEncoding, commentsUniversal)) {
        return fail("truncated model information");
    }
    model.format = version > 2.05f ? "PMX 2.1" : "PMX 2.0";
    model.title = nameUniversal.empty() ? nameLocal : nameUniversal;

    int32_t vertexCount = 0;
    if (!reader.I32(vertexCount) || vertexCount <= 0) return fail("bad vertex count");
    std::vector<float> positions, normals, uvs;
    positions.reserve(static_cast<size_t>(vertexCount) * 3);
    normals.reserve(static_cast<size_t>(vertexCount) * 3);
    uvs.reserve(static_cast<size_t>(vertexCount) * 2);
    // glTF-shaped skin data so the existing renderer/animation code can drive PMX bones too.
    std::vector<uint16_t> jointIndices(static_cast<size_t>(vertexCount) * 4, 0);
    std::vector<float> jointWeights(static_cast<size_t>(vertexCount) * 4, 0.0f);
    float minX = std::numeric_limits<float>::max(), minY = minX, minZ = minX;
    float maxX = -minX, maxY = -minX, maxZ = -minX;

    for (int32_t i = 0; i < vertexCount; ++i) {
        float px = 0, py = 0, pz = 0, nx = 0, ny = 0, nz = 0, u = 0, v = 0;
        if (!reader.F32(px) || !reader.F32(py) || !reader.F32(pz) ||
            !reader.F32(nx) || !reader.F32(ny) || !reader.F32(nz) ||
            !reader.F32(u) || !reader.F32(v)) {
            return fail("truncated vertex data");
        }
        positions.push_back(px); positions.push_back(py); positions.push_back(pz);
        normals.push_back(nx); normals.push_back(ny); normals.push_back(nz);
        uvs.push_back(u); uvs.push_back(v);
        minX = std::min(minX, px); minY = std::min(minY, py); minZ = std::min(minZ, pz);
        maxX = std::max(maxX, px); maxY = std::max(maxY, py); maxZ = std::max(maxZ, pz);
        if (!reader.Skip(static_cast<size_t>(additionalVec4) * 16)) return fail("truncated additional vertex data");

        uint8_t deform = 0;
        if (!reader.U8(deform)) return fail("truncated vertex deform type");
        auto boneIndex = [&]() {
            int value = reader.Index(boneIndexSize, true);
            return value < 0 ? 0 : value;
        };
        float* w = &jointWeights[static_cast<size_t>(i) * 4];
        uint16_t* j = &jointIndices[static_cast<size_t>(i) * 4];
        if (deform == 0) { // BDEF1
            j[0] = static_cast<uint16_t>(boneIndex());
            w[0] = 1.0f;
        } else if (deform == 1) { // BDEF2
            j[0] = static_cast<uint16_t>(boneIndex());
            j[1] = static_cast<uint16_t>(boneIndex());
            if (!reader.F32(w[0])) return fail("truncated BDEF2 weight");
            w[1] = 1.0f - w[0];
        } else if (deform == 2 || deform == 4) { // BDEF4 / QDEF
            for (int k = 0; k < 4; ++k) j[k] = static_cast<uint16_t>(boneIndex());
            for (int k = 0; k < 4; ++k) if (!reader.F32(w[k])) return fail("truncated BDEF4 weights");
        } else if (deform == 3) { // SDEF: use its two bone weights, ignore the extra shape vectors
            j[0] = static_cast<uint16_t>(boneIndex());
            j[1] = static_cast<uint16_t>(boneIndex());
            if (!reader.F32(w[0])) return fail("truncated SDEF weight");
            w[1] = 1.0f - w[0];
            if (!reader.Skip(36)) return fail("truncated SDEF vectors");
        } else return fail("unsupported vertex deform type");
        if (!reader.Skip(4)) return fail("truncated edge scale");
        if (!reader.Ok()) return fail("bad bone index in vertex weights");
    }

    int32_t surfaceCount = 0;
    if (!reader.I32(surfaceCount) || surfaceCount < 0 || surfaceCount % 3 != 0) return fail("bad surface count");
    std::vector<uint32_t> faces;
    faces.reserve(static_cast<size_t>(surfaceCount));
    for (int32_t i = 0; i < surfaceCount; ++i) {
        int index = reader.Index(vertexIndexSize, vertexIndexSize == 4);
        if (!reader.Ok() || index < 0 || index >= vertexCount) return fail("bad face index");
        faces.push_back(static_cast<uint32_t>(index));
    }

    int32_t textureCount = 0;
    if (!reader.I32(textureCount) || textureCount < 0) return fail("bad texture count");
    std::vector<bool> textureLoaded(static_cast<size_t>(textureCount), false);
    for (int32_t i = 0; i < textureCount; ++i) {
        std::string pathText;
        if (!reader.Text(textEncoding, pathText)) return fail("truncated texture path");
        std::wstring resolved = ResolveTexturePath(path, pathText);
        ImageData image = LoadTextureImage(resolved, ExtensionOf(ReplaceAll(pathText, "\\", "/")));
        textureLoaded[static_cast<size_t>(i)] = !image.bytes.empty();
        model.images.push_back(std::move(image));
    }

    int32_t materialCount = 0;
    if (!reader.I32(materialCount) || materialCount < 0) return fail("bad material count");
    std::vector<PmxMaterial> materials;
    std::vector<std::vector<uint32_t>> facesByMaterial(static_cast<size_t>(materialCount));
    size_t faceCursor = 0;
    for (int32_t i = 0; i < materialCount; ++i) {
        std::string nameLocalMaterial, nameUniversalMaterial, meta;
        if (!reader.Text(textEncoding, nameLocalMaterial) || !reader.Text(textEncoding, nameUniversalMaterial)) {
            return fail("truncated material name");
        }
        PmxMaterial material;
        material.name = nameUniversalMaterial.empty() ? nameLocalMaterial : nameUniversalMaterial;
        if (!reader.F32(material.diffuse.x) || !reader.F32(material.diffuse.y) ||
            !reader.F32(material.diffuse.z) || !reader.F32(material.diffuse.w)) {
            return fail("truncated material color");
        }
        if (!reader.Skip(12 + 4 + 12)) return fail("truncated material shading"); // specular, strength, ambient
        if (!reader.U8(material.flags)) return fail("truncated material flags");
        if (!reader.Skip(16 + 4)) return fail("truncated material edge"); // edge color, edge scale
        int textureIndex = reader.Index(textureIndexSize, true);
        if (!reader.Ok()) return fail("truncated material texture");
        if (!reader.Skip(static_cast<size_t>(textureIndexSize) + 1)) return fail("truncated material environment");
        uint8_t toonReference = 0;
        if (!reader.U8(toonReference)) return fail("truncated material toon reference");
        if (!reader.Skip(toonReference == 0 ? static_cast<size_t>(textureIndexSize) : 1)) return fail("truncated material toon");
        if (!reader.Text(textEncoding, meta)) return fail("truncated material metadata");
        int32_t materialSurfaceCount = 0;
        if (!reader.I32(materialSurfaceCount) || materialSurfaceCount < 0 || materialSurfaceCount % 3 != 0) {
            return fail("bad material surface count");
        }
        if (faceCursor + static_cast<size_t>(materialSurfaceCount) > faces.size()) return fail("material surfaces exceed face buffer");
        facesByMaterial[static_cast<size_t>(i)].assign(
            faces.begin() + faceCursor, faces.begin() + faceCursor + materialSurfaceCount);
        faceCursor += static_cast<size_t>(materialSurfaceCount);
        material.texture = (textureIndex >= 0 && textureIndex < textureCount &&
                            textureLoaded[static_cast<size_t>(textureIndex)]) ? textureIndex : -1;
        materials.push_back(material);
    }
    if (faceCursor < faces.size() && !facesByMaterial.empty()) {
        std::vector<uint32_t>& last = facesByMaterial.back();
        last.insert(last.end(), faces.begin() + faceCursor, faces.end());
        faceCursor = faces.size();
    }

    // PMX stores bones after materials. Parsing them lets the same GPU skinning
    // and preset clips used for VRM drive MMD models instead of a static bind pose.
    int32_t boneCount = 0;
    std::vector<PmxBone> bones;
    if (!reader.I32(boneCount) || boneCount < 0) return fail("bad bone count");
    bones.reserve(static_cast<size_t>(boneCount));
    for (int32_t i = 0; i < boneCount; ++i) {
        PmxBone bone;
        if (!ReadPmxBone(reader, textEncoding, boneIndexSize, bone)) return fail("bad bone data");
        bone.parent = (bone.parent >= 0 && bone.parent < boneCount) ? bone.parent : -1;
        bones.push_back(std::move(bone));
    }

    for (const PmxMaterial& source : materials) {
        Material glMaterial;
        glMaterial.baseColor = source.diffuse;
        glMaterial.baseColorTexture = source.texture;
        glMaterial.doubleSided = (source.flags & 1) != 0;
        glMaterial.alphaCutoff = 0.35f;
        model.materials.push_back(glMaterial);
    }

    // Bake the old mesh-node normalisation into positions and bone positions.
    // Skinned geometries must keep an identity mesh transform or the skin matrices
    // would be applied twice.
    float height = maxY - minY;
    float scale = height > 0.0001f ? 1.8f / height : 0.09f;
    float offsetX = -((minX + maxX) * 0.5f) * scale;
    float offsetY = -minY * scale;
    float offsetZ = -((minZ + maxZ) * 0.5f) * scale;
    auto normalise = [&](XMFLOAT3& p) {
        p.x = p.x * scale + offsetX;
        p.y = p.y * scale + offsetY;
        p.z = p.z * scale + offsetZ;
    };
    for (size_t i = 0; i < static_cast<size_t>(vertexCount); ++i) {
        positions[i * 3] = positions[i * 3] * scale + offsetX;
        positions[i * 3 + 1] = positions[i * 3 + 1] * scale + offsetY;
        positions[i * 3 + 2] = positions[i * 3 + 2] * scale + offsetZ;
    }
    for (PmxBone& bone : bones) normalise(bone.position);

    int jointsAccessor = -1, weightsAccessor = -1;
    if (!bones.empty()) {
        const uint16_t maxIndex = static_cast<uint16_t>(std::min<int32_t>(boneCount - 1, 65535));
        for (size_t i = 0; i < static_cast<size_t>(vertexCount); ++i) {
            float total = 0.0f;
            for (int k = 0; k < 4; ++k) {
                if (jointIndices[i * 4 + k] >= static_cast<uint16_t>(boneCount)) jointIndices[i * 4 + k] = 0;
                else jointIndices[i * 4 + k] = std::min(jointIndices[i * 4 + k], maxIndex);
                total += jointWeights[i * 4 + k];
            }
            if (total < 0.0001f) { jointIndices[i * 4] = 0; jointWeights[i * 4] = 1.0f; }
        }
        jointsAccessor = AddAccessor(model, jointIndices.data(), jointIndices.size() * sizeof(uint16_t),
                                     vertexCount, 4, 5123);
        weightsAccessor = AddAccessor(model, jointWeights.data(), jointWeights.size() * sizeof(float),
                                      vertexCount, 4, 5126);

        for (size_t i = 0; i < bones.size(); ++i) {
            Node node;
            node.name = bones[i].name;
            XMFLOAT3 parent = bones[i].parent >= 0 ? bones[bones[i].parent].position : XMFLOAT3{ 0, 0, 0 };
            node.translation = { bones[i].position.x - parent.x,
                                 bones[i].position.y - parent.y,
                                 bones[i].position.z - parent.z };
            node.parent = bones[i].parent;
            model.nodes.push_back(node);
            if (bones[i].parent < 0) model.roots.push_back(static_cast<int>(i));
        }

        // Row-major inverse bind matrices: translation(-absoluteRestPosition).
        std::vector<float> inverseBind(static_cast<size_t>(boneCount) * 16, 0.0f);
        for (int32_t i = 0; i < boneCount; ++i) {
            float* m = &inverseBind[static_cast<size_t>(i) * 16];
            m[0] = m[5] = m[10] = m[15] = 1.0f;
            m[12] = -bones[i].position.x;
            m[13] = -bones[i].position.y;
            m[14] = -bones[i].position.z;
        }
        Skin skin;
        for (int32_t i = 0; i < boneCount; ++i) skin.joints.push_back(i);
        skin.inverseBindMatrices = AddAccessor(model, inverseBind.data(),
                                               inverseBind.size() * sizeof(float),
                                               boneCount, 16, 5126);
        model.skins.push_back(skin);
    }

    int positionAccessor = AddAccessor(model, positions.data(), positions.size() * sizeof(float),
                                       vertexCount, 3, 5126);
    int normalAccessor = AddAccessor(model, normals.data(), normals.size() * sizeof(float),
                                     vertexCount, 3, 5126);
    int uvAccessor = AddAccessor(model, uvs.data(), uvs.size() * sizeof(float), vertexCount, 2, 5126);

    Mesh mesh;
    for (size_t i = 0; i < facesByMaterial.size(); ++i) {
        if (facesByMaterial[i].empty()) continue;
        int indexAccessor = AddAccessor(model, facesByMaterial[i].data(),
                                        facesByMaterial[i].size() * sizeof(uint32_t),
                                        static_cast<int>(facesByMaterial[i].size()), 1, 5125);
        Primitive primitive;
        primitive.mode = 4;
        primitive.position = positionAccessor;
        primitive.normal = normalAccessor;
        primitive.uv = uvAccessor;
        primitive.indices = indexAccessor;
        primitive.material = static_cast<int>(i);
        primitive.joints = jointsAccessor;
        primitive.weights = weightsAccessor;
        mesh.primitives.push_back(primitive);
    }
    if (mesh.primitives.empty()) return fail("no triangles found");
    model.meshes.push_back(mesh);

    Node meshNode;
    meshNode.mesh = 0;
    if (!model.skins.empty()) meshNode.skin = 0;
    int meshNodeIndex = static_cast<int>(model.nodes.size());
    model.nodes.push_back(meshNode);
    model.roots.push_back(meshNodeIndex);
    model.loaded = true;
    return true;
}

} // namespace ds
