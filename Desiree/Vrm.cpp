#include "Vrm.h"
#include "Json.h"
#include "Util.h"
#include <fstream>
#include <algorithm>
#include <cstring>
#include <map>
#include <set>

namespace ds {

uint32_t Accessor::Stride(const std::vector<BufferView>& views) const {
    if (bufferView < 0 || bufferView >= static_cast<int>(views.size())) return 0;
    uint32_t componentSize = 4;
    if (componentType == 5120 || componentType == 5121) componentSize = 1;
    else if (componentType == 5122 || componentType == 5123) componentSize = 2;
    return views[bufferView].stride ? views[bufferView].stride : static_cast<uint32_t>(type) * componentSize;
}

static int TypeComponents(const std::string& type) {
    if (type == "SCALAR") return 1;
    if (type == "VEC2") return 2;
    if (type == "VEC3") return 3;
    if (type == "VEC4") return 4;
    if (type == "MAT4") return 16;
    return 0;
}

template <typename T>
static bool ReadLE(const std::vector<uint8_t>& data, uint64_t offset, T& out) {
    if (offset + sizeof(T) > data.size()) return false;
    std::memcpy(&out, data.data() + offset, sizeof(T));
    return true;
}

static Json GetArray(const Json& root, const char* key) {
    const Json* found = root.Find(key);
    return found && found->IsArray() ? *found : Json::Arr();
}

static int IntValue(const Json& obj, const char* key, int fallback = -1) {
    const Json* v = obj.Find(key);
    return v && v->IsNumber() ? v->GetInt() : fallback;
}

static std::vector<int> IntArray(const Json& obj, const char* key) {
    std::vector<int> result;
    const Json* v = obj.Find(key);
    if (v && v->IsArray()) for (const Json& item : v->array) result.push_back(item.GetInt());
    return result;
}

static std::vector<float> FloatArray(const Json& obj, const char* key) {
    std::vector<float> result;
    const Json* v = obj.Find(key);
    if (v && v->IsArray()) for (const Json& item : v->array) result.push_back(static_cast<float>(item.GetNumber()));
    return result;
}

static std::string DataUriBytes(const std::string& uri, std::vector<uint8_t>& out) {
    size_t comma = uri.find(',');
    if (comma == std::string::npos) return "";
    std::string header = uri.substr(0, comma);
    std::string payload = uri.substr(comma + 1);
    // Base64 decode
    static const std::string alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int values[256] = {};
    for (int i = 0; i < 256; ++i) values[i] = -1;
    for (int i = 0; i < 64; ++i) values[static_cast<unsigned char>(alphabet[i])] = i;
    int buffer = 0, bits = 0;
    for (char c : payload) {
        if (c == '=' || c == '\r' || c == '\n' || c == ' ') continue;
        int v = values[static_cast<unsigned char>(c)];
        if (v < 0) continue;
        buffer = (buffer << 6) | v;
        bits += 6;
        if (bits >= 8) { bits -= 8; out.push_back(static_cast<uint8_t>((buffer >> bits) & 0xFF)); }
    }
    size_t semi = header.find(';');
    return semi == std::string::npos ? "" : header.substr(5, semi - 5);
}

// VRM 0.x models sometimes ship morph targets but no blendShapeGroups. Map the
// common Japanese/English target names to Desiree's canonical expressions so
// lip sync and mood animations still work on those files.
static std::string CanonicalExpressionName(const std::string& raw) {
    std::string value = Trim(raw);
    std::string low = StringToLower(value);
    struct Alias { const char* name; const char* canonical; };
    static const Alias aliases[] = {
        { "\u3042", "aa" }, { "a", "aa" }, { "aa", "aa" }, { "vrc.v_aa", "aa" },
        { "\u3044", "ii" }, { "i", "ii" }, { "ii", "ii" }, { "vrc.v_i", "ii" },
        { "\u3046", "uu" }, { "u", "uu" }, { "uu", "uu" }, { "vrc.v_u", "uu" },
        { "\u3048", "ee" }, { "e", "ee" }, { "ee", "ee" }, { "vrc.v_e", "ee" },
        { "\u304a", "oo" }, { "o", "oo" }, { "oo", "oo" }, { "vrc.v_o", "oo" },
        { "\u307e\u3070\u305f\u304d", "blink" }, { "blink", "blink" }, { "eye_blink", "blink" },
        { "\u7b11\u3044", "happy" }, { "joy", "happy" }, { "happy", "happy" }, { "smile", "happy" },
        { "\u7167\u308c", "shy" }, { "shy", "shy" },
        { "\u56f0\u308b", "sad" }, { "sad", "sad" },
        { "\u6012\u308a", "angry" }, { "angry", "angry" },
        { "\u3073\u3063\u3055\u308a", "surprised" }, { "surprised", "surprised" }
    };
    for (const Alias& alias : aliases) {
        if (low == alias.name || value == alias.name) return alias.canonical;
    }
    return "";
}

static void AddSynthesizedExpressions(VrmModel& model) {
    std::map<std::string, Expression> generated;
    std::set<std::string> present;
    for (const Expression& expression : model.expressions) {
        std::string canonical = CanonicalExpressionName(expression.name);
        if (!canonical.empty()) present.insert(canonical);
    }
    for (size_t mesh = 0; mesh < model.meshes.size(); ++mesh) {
        const Mesh& source = model.meshes[mesh];
        for (size_t i = 0; i < source.targetNames.size(); ++i) {
            std::string canonical = CanonicalExpressionName(source.targetNames[i]);
            if (canonical.empty() || present.count(canonical)) continue;
            ExpressionBind bind;
            bind.mesh = static_cast<int>(mesh);
            bind.index = static_cast<int>(i);
            bind.weight = 1.0f;
            generated[canonical].name = canonical;
            generated[canonical].binds.push_back(bind);
        }
    }
    for (const auto& item : generated) {
        if (!item.second.binds.empty()) model.expressions.push_back(item.second);
    }
}

bool LoadVrm(const std::wstring& path, VrmModel& model) {
    model = VrmModel();
    std::ifstream file(path, std::ios::binary);
    if (!file) { model.error = "cannot open file"; return false; }
    std::vector<uint8_t> glb((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (glb.size() < 20) { model.error = "file is too small to be a model"; return false; }
    if (std::memcmp(glb.data(), "PMX ", 4) == 0) return LoadPmxData(path, glb, model);

    uint32_t magic = 0, version = 0, declaredLength = 0;
    ReadLE(glb, 0, magic); ReadLE(glb, 4, version); ReadLE(glb, 8, declaredLength);
    if (magic != 0x46546C67u || version != 2) {
        model.error = "not a glTF 2.0 binary (VRM files must be GLB)";
        return false;
    }
    if (declaredLength > glb.size()) { model.error = "GLB length field exceeds file size"; return false; }

    std::string jsonText;
    uint64_t cursor = 12;
    while (cursor + 8 <= glb.size()) {
        uint32_t chunkLength = 0, chunkType = 0;
        ReadLE(glb, cursor, chunkLength); ReadLE(glb, cursor + 4, chunkType);
        cursor += 8;
        if (cursor + chunkLength > glb.size()) break;
        if (chunkType == 0x4E4F534A) {
            jsonText.assign(reinterpret_cast<const char*>(glb.data() + cursor), chunkLength);
        } else if (chunkType == 0x004E4942) {
            model.binary.assign(glb.begin() + cursor, glb.begin() + cursor + chunkLength);
        }
        cursor += chunkLength;
    }
    if (jsonText.empty()) { model.error = "GLB has no JSON chunk"; return false; }

    std::string parseError;
    Json root = Json::Parse(jsonText, &parseError);
    if (!parseError.empty()) { model.error = "bad GLB JSON: " + parseError; return false; }

    model.format = "glTF 2.0";
    const Json* extensions = root.Find("extensionsUsed");
    bool hasVrm1 = false, hasVrm0 = false;
    if (extensions && extensions->IsArray()) {
        for (const Json& e : extensions->array) {
            std::string name = e.GetString();
            if (name == "VRMC_vrm") hasVrm1 = true;
            if (name == "VRM") hasVrm0 = true;
        }
    }
    const Json* extRoot = root.Find("extensions");
    hasVrm1 = hasVrm1 || (extRoot && extRoot->Has("VRMC_vrm"));
    hasVrm0 = hasVrm0 || (extRoot && extRoot->Has("VRM"));

    Json views = GetArray(root, "bufferViews");
    for (const Json& v : views.array) {
        BufferView view;
        view.offset = static_cast<uint64_t>(v.GetInt("byteOffset", 0));
        view.length = static_cast<uint64_t>(v.GetInt("byteLength", 0));
        view.stride = static_cast<uint32_t>(v.GetInt("byteStride", 0));
        model.views.push_back(view);
    }

    Json accessors = GetArray(root, "accessors");
    for (const Json& a : accessors.array) {
        Accessor accessor;
        accessor.bufferView = IntValue(a, "bufferView");
        accessor.componentType = IntValue(a, "componentType", 5126);
        accessor.count = IntValue(a, "count", 0);
        accessor.type = TypeComponents(a.GetString("type", "SCALAR"));
        accessor.byteOffset = static_cast<uint64_t>(IntValue(a, "byteOffset", 0));
        accessor.normalized = a.Has("normalized") && a.Find("normalized")->GetBool();
        model.accessors.push_back(accessor);
    }

    Json meshes = GetArray(root, "meshes");
    for (const Json& meshJson : meshes.array) {
        Mesh mesh;
        const Json* names = meshJson.Find("extras");
        if (names) names = names->Find("targetNames");
        if (names && names->IsArray()) {
            for (const Json& n : names->array) mesh.targetNames.push_back(n.GetString());
        }
        Json primitives = GetArray(meshJson, "primitives");
        for (const Json& p : primitives.array) {
            Primitive prim;
            prim.mode = IntValue(p, "mode", 4);
            prim.indices = IntValue(p, "indices");
            prim.material = IntValue(p, "material");
            const Json* attrs = p.Find("attributes");
            if (attrs && attrs->IsObject()) {
                prim.position = IntValue(*attrs, "POSITION");
                prim.normal = IntValue(*attrs, "NORMAL");
                prim.uv = IntValue(*attrs, "TEXCOORD_0");
                prim.joints = IntValue(*attrs, "JOINTS_0");
                prim.weights = IntValue(*attrs, "WEIGHTS_0");
            }
            Json targets = GetArray(p, "targets");
            for (const Json& t : targets.array) {
                prim.targetPosition.push_back(IntValue(t, "POSITION"));
                prim.targetNormal.push_back(IntValue(t, "NORMAL"));
            }
            mesh.primitives.push_back(prim);
        }
        model.meshes.push_back(mesh);
    }

    Json nodes = GetArray(root, "nodes");
    for (const Json& n : nodes.array) {
        Node node;
        node.name = n.GetString("name", "");
        node.mesh = IntValue(n, "mesh");
        node.skin = IntValue(n, "skin");
        node.children = IntArray(n, "children");
        if (n.Has("matrix")) {
            std::vector<float> m = FloatArray(n, "matrix");
            node.hasMatrix = m.size() == 16;
            if (node.hasMatrix) {
                // glTF stores matrices column-major, but XMFLOAT4x4 is row-major.
                // Copying the serialized values straight into m[row][col] gives
                // the transpose DirectXMath's row-vector convention needs.
                for (int row = 0; row < 4; ++row)
                    for (int col = 0; col < 4; ++col)
                        node.local.m[row][col] = m[row * 4 + col];
            }
        }
        std::vector<float> t = FloatArray(n, "translation");
        if (t.size() == 3) node.translation = { t[0], t[1], t[2] };
        std::vector<float> r = FloatArray(n, "rotation");
        if (r.size() == 4) node.rotation = { r[0], r[1], r[2], r[3] };
        std::vector<float> s = FloatArray(n, "scale");
        if (s.size() == 3) node.scale = { s[0], s[1], s[2] };
        node.weights = FloatArray(n, "weights");
        model.nodes.push_back(node);
    }
    for (size_t i = 0; i < model.nodes.size(); ++i) {
        for (int child : model.nodes[i].children)
            if (child >= 0 && child < static_cast<int>(model.nodes.size())) model.nodes[child].parent = static_cast<int>(i);
    }
    Json sceneRoots = GetArray(root, "scenes");
    if (!sceneRoots.array.empty()) {
        int sceneIndex = IntValue(root, "scene", 0);
        if (sceneIndex < 0 || sceneIndex >= static_cast<int>(sceneRoots.array.size())) sceneIndex = 0;
        model.roots = IntArray(sceneRoots.array[sceneIndex], "nodes");
    } else {
        for (size_t i = 0; i < model.nodes.size(); ++i) if (model.nodes[i].parent < 0) model.roots.push_back(static_cast<int>(i));
    }

    Json skins = GetArray(root, "skins");
    for (const Json& s : skins.array) {
        Skin skin;
        skin.joints = IntArray(s, "joints");
        skin.inverseBindMatrices = IntValue(s, "inverseBindMatrices");
        model.skins.push_back(skin);
    }

    Json materials = GetArray(root, "materials");
    for (const Json& m : materials.array) {
        Material material;
        const Json* pbr = m.Find("pbrMetallicRoughness");
        if (pbr && pbr->Has("baseColorFactor")) {
            std::vector<float> c = FloatArray(*pbr, "baseColorFactor");
            if (c.size() == 4) material.baseColor = { c[0], c[1], c[2], c[3] };
        }
        if (pbr && pbr->Has("baseColorTexture")) {
            const Json* tex = pbr->Find("baseColorTexture");
            if (tex) material.baseColorTexture = IntValue(*tex, "index");
        }
        material.doubleSided = m.Has("doubleSided") && m.Find("doubleSided")->GetBool(false);
        material.alphaCutoff = static_cast<float>(m.Has("alphaCutoff") ? m.Find("alphaCutoff")->GetNumber(0.5) : 0.5);
        if (m.GetString("alphaMode", "OPAQUE") == "BLEND") material.baseColor.w = std::min(material.baseColor.w, 0.99f);
        model.materials.push_back(material);
    }

    Json images = GetArray(root, "images");
    Json textures = GetArray(root, "textures");
    std::vector<int> textureImages;
    for (const Json& t : textures.array) textureImages.push_back(IntValue(t, "source"));
    for (const Json& im : images.array) {
        ImageData image;
        image.mime = im.GetString("mimeType", "");
        int view = IntValue(im, "bufferView");
        if (view >= 0 && view < static_cast<int>(model.views.size())) {
            const BufferView& bv = model.views[view];
            if (bv.offset + bv.length <= model.binary.size())
                image.bytes.assign(model.binary.begin() + bv.offset, model.binary.begin() + bv.offset + bv.length);
        } else if (im.Has("uri")) {
            std::string uri = im.Find("uri")->GetString();
            if (uri.rfind("data:", 0) == 0) image.mime = DataUriBytes(uri, image.bytes);
        }
        model.images.push_back(image);
    }
    // Resolve material texture index -> image index.
    for (Material& material : model.materials) {
        if (material.baseColorTexture >= 0 && material.baseColorTexture < static_cast<int>(textureImages.size()))
            material.baseColorTexture = textureImages[material.baseColorTexture];
        else
            material.baseColorTexture = -1;
    }

    if (hasVrm1) {
        model.format = "VRM 1.0";
        const Json* vrm = extRoot ? extRoot->Find("VRMC_vrm") : nullptr;
        if (vrm && vrm->Has("meta")) {
            const Json* meta = vrm->Find("meta");
            if (meta->Has("name")) model.title = meta->Find("name")->GetString();
        }
        auto AddVrm1Expression = [&](const std::string& name, const Json& expressionJson) {
            Expression expression;
            expression.name = name;
            const Json* binds = expressionJson.Find("morphTargetBinds");
            if (binds && binds->IsArray()) {
                for (const Json& b : binds->array) {
                    int nodeIndex = IntValue(b, "node");
                    ExpressionBind bind;
                    bind.index = IntValue(b, "index");
                    bind.weight = static_cast<float>(b.Has("weight") ? b.Find("weight")->GetNumber(1.0) : 1.0);
                    if (nodeIndex >= 0 && nodeIndex < static_cast<int>(model.nodes.size()))
                        bind.mesh = model.nodes[nodeIndex].mesh;
                    if (bind.mesh >= 0) expression.binds.push_back(bind);
                }
            }
            if (!expression.binds.empty()) model.expressions.push_back(expression);
        };
        const Json* expressions = vrm ? vrm->Find("expressions") : nullptr;
        if (expressions && expressions->IsObject()) {
            for (const auto& kv : expressions->object) {
                // VRM 1.0 groups expressions under "preset" and "custom"; some exporters flatten them.
                if ((kv.first == "preset" || kv.first == "custom") && kv.second.IsObject()) {
                    for (const auto& nested : kv.second.object)
                        AddVrm1Expression(nested.first, nested.second);
                } else {
                    AddVrm1Expression(kv.first, kv.second);
                }
            }
        }
    } else if (hasVrm0) {
        model.format = "VRM 0.x";
        const Json* vrm = extRoot ? extRoot->Find("VRM") : nullptr;
        if (vrm && vrm->Has("meta")) {
            const Json* meta = vrm->Find("meta");
            if (meta->Has("title")) model.title = meta->Find("title")->GetString();
        }
        const Json* master = vrm ? vrm->Find("blendShapeMaster") : nullptr;
        const Json* groups = master ? master->Find("blendShapeGroups") : nullptr;
        if (groups && groups->IsArray()) {
            for (const Json& g : groups->array) {
                Expression expression;
                expression.name = g.GetString("presetName", g.GetString("name", "custom"));
                const Json* binds = g.Find("binds");
                if (binds && binds->IsArray()) {
                    for (const Json& b : binds->array) {
                        ExpressionBind bind;
                        bind.mesh = IntValue(b, "mesh");
                        bind.index = IntValue(b, "index");
                        double maxWeight = b.Has("weight") ? b.Find("weight")->GetNumber(100.0) : 100.0;
                        bind.weight = static_cast<float>(maxWeight > 1.0 ? maxWeight / 100.0 : maxWeight);
                        if (bind.mesh >= 0) expression.binds.push_back(bind);
                    }
                }
                if (!expression.binds.empty()) model.expressions.push_back(expression);
            }
        }
    }

    AddSynthesizedExpressions(model);
    model.loaded = true;
    return true;
}

template <typename T>
static float ConvertComponent(T value, int componentType, bool normalized) {
    if (!normalized) return static_cast<float>(value);
    switch (componentType) {
    case 5120: return static_cast<float>(value) / 127.0f;
    case 5121: return static_cast<float>(value) / 255.0f;
    case 5122: return static_cast<float>(value) / 32767.0f;
    case 5123: return static_cast<float>(value) / 65535.0f;
    default: return static_cast<float>(value);
    }
}

static bool ReadComponents(const VrmModel& model, const Accessor& accessor, uint64_t element, float* values, int components) {
    if (accessor.bufferView < 0 || accessor.bufferView >= static_cast<int>(model.views.size())) return false;
    const BufferView& view = model.views[accessor.bufferView];
    uint32_t stride = accessor.Stride(model.views);
    uint64_t base = view.offset + accessor.byteOffset + element * stride;
    for (int c = 0; c < components; ++c) {
        uint64_t componentSize = 4;
        if (accessor.componentType == 5120 || accessor.componentType == 5121) componentSize = 1;
        else if (accessor.componentType == 5122 || accessor.componentType == 5123) componentSize = 2;
        uint64_t offset = base + static_cast<uint64_t>(c) * componentSize;
        if (offset >= model.binary.size()) return false;
        const uint8_t* ptr = model.binary.data() + offset;
        switch (accessor.componentType) {
        case 5120: values[c] = ConvertComponent(static_cast<int8_t>(*ptr), accessor.componentType, accessor.normalized); break;
        case 5121: values[c] = ConvertComponent(static_cast<uint8_t>(*ptr), accessor.componentType, accessor.normalized); break;
        case 5122: { int16_t v; std::memcpy(&v, ptr, 2); values[c] = ConvertComponent(v, accessor.componentType, accessor.normalized); break; }
        case 5123: { uint16_t v; std::memcpy(&v, ptr, 2); values[c] = ConvertComponent(v, accessor.componentType, accessor.normalized); break; }
        case 5125: { uint32_t v; std::memcpy(&v, ptr, 4); values[c] = static_cast<float>(v); break; }
        case 5126: { float v; std::memcpy(&v, ptr, 4); values[c] = v; break; }
        default: return false;
        }
    }
    return true;
}

bool ReadAccessorFloats(const VrmModel& model, int accessorIndex, std::vector<float>& out) {
    if (accessorIndex < 0 || accessorIndex >= static_cast<int>(model.accessors.size())) return false;
    const Accessor& a = model.accessors[accessorIndex];
    out.assign(static_cast<size_t>(a.count) * a.type, 0.0f);
    for (int i = 0; i < a.count; ++i) {
        if (!ReadComponents(model, a, i, out.data() + static_cast<size_t>(i) * a.type, a.type)) return false;
    }
    return true;
}

bool ReadAccessorIndices(const VrmModel& model, int accessorIndex, std::vector<uint32_t>& out) {
    std::vector<float> values;
    if (!ReadAccessorFloats(model, accessorIndex, values)) return false;
    out.resize(values.size());
    for (size_t i = 0; i < values.size(); ++i) out[i] = static_cast<uint32_t>(values[i] + 0.5f);
    return true;
}

std::string VrmModel::Info() const {
    std::string out = format + (title.empty() ? "" : " - " + title) + "\n";
    out += "meshes=" + std::to_string(meshes.size()) + " nodes=" + std::to_string(nodes.size())
         + " skins=" + std::to_string(skins.size()) + " materials=" + std::to_string(materials.size())
         + " textures=" + std::to_string(images.size());
    out += "\nexpressions=" + std::to_string(expressions.size()) + ":";
    for (const Expression& e : expressions) out += " " + e.name;
    return out;
}

} // namespace ds
