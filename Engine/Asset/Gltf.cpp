// SPDX-License-Identifier: MIT
#include "Asset/Gltf.h"

#include "Doc/JsonParser.h"
#include "Foundation/FileSystem.h"
#include "Foundation/StringUtil.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

namespace alice::asset {
namespace {

using doc::Value;
using math::Mat4;
using math::Vec3;

constexpr u32 kMagic = 0x46546C67;      // "glTF"
constexpr u32 kChunkJson = 0x4E4F534A;  // "JSON"
constexpr u32 kChunkBin = 0x004E4942;   // "BIN\0"

u32 ReadU32(const u8* p) {
    return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) | (static_cast<u32>(p[2]) << 16) |
           (static_cast<u32>(p[3]) << 24);
}

Diagnostic Err(std::string_view name, const char* code, std::string message, std::string hint) {
    Diagnostic d = MakeError(code, std::move(message), std::move(hint));
    d.file = std::string(name);
    return d;
}

usize ComponentSize(i64 type) {
    switch (type) {
        case 5120: case 5121: return 1;
        case 5122: case 5123: return 2;
        case 5125: case 5126: return 4;
        default: return 0;
    }
}

usize TypeCount(const std::string& t) {
    if (t == "SCALAR") return 1;
    if (t == "VEC2") return 2;
    if (t == "VEC3") return 3;
    if (t == "VEC4") return 4;
    if (t == "MAT4") return 16;
    return 0;
}

/// 접근자 하나를 읽는 도구. 모든 경계를 검사한다 — 잘리거나 조작된 파일에서 범위를 넘어 읽지 않는다.
class Reader {
public:
    Reader(const Value& json, std::span<const u8> bin, std::string_view name) : m_j(json), m_bin(bin), m_name(name) {}

    /// 실수 성분으로 읽는다(정규화된 정수는 0..1 / -1..1 로). 성분 수가 want 와 달라야 하면 오류.
    Status Floats(i64 index, usize want, std::vector<float>& out) const {
        Info a;
        if (Status s = Describe(index, a); !s) return s;
        if (a.comps != want) return Bad(index, Fmt("성분이 {}개여야 하는데 {}개다", want, a.comps));
        out.resize(a.count * a.comps);
        for (usize i = 0; i < a.count; ++i) {
            const u8* e = a.base + i * a.stride;
            for (usize c = 0; c < a.comps; ++c) out[i * a.comps + c] = Component(e + c * a.csize, a.ctype, a.normalized);
        }
        return Status::Ok();
    }

    /// 부호 없는 정수로 읽는다(인덱스·조인트).
    Status UInts(i64 index, usize want, std::vector<u32>& out) const {
        Info a;
        if (Status s = Describe(index, a); !s) return s;
        if (a.comps != want) return Bad(index, Fmt("성분이 {}개여야 하는데 {}개다", want, a.comps));
        if (a.ctype != 5121 && a.ctype != 5123 && a.ctype != 5125) return Bad(index, "부호 없는 정수(u8/u16/u32)가 아니다");
        out.resize(a.count * a.comps);
        for (usize i = 0; i < a.count; ++i) {
            const u8* e = a.base + i * a.stride;
            for (usize c = 0; c < a.comps; ++c) {
                const u8* p = e + c * a.csize;
                out[i * a.comps + c] = a.ctype == 5121 ? p[0]
                                       : a.ctype == 5123 ? static_cast<u32>(p[0] | (p[1] << 8))
                                                         : ReadU32(p);
            }
        }
        return Status::Ok();
    }

    std::span<const u8> ViewBytes(i64 viewIndex) const {
        const Value& views = m_j["bufferViews"];
        if (viewIndex < 0 || static_cast<usize>(viewIndex) >= views.Size()) return {};
        const Value& v = views.At(static_cast<usize>(viewIndex));
        const usize off = static_cast<usize>(v["byteOffset"].AsInt(0));
        const usize len = static_cast<usize>(v["byteLength"].AsInt(0));
        if (v["buffer"].AsInt(0) != 0 || off > m_bin.size() || len > m_bin.size() - off) return {};
        return m_bin.subspan(off, len);
    }

private:
    struct Info {
        const u8* base = nullptr;
        usize count = 0, comps = 0, csize = 0, stride = 0;
        i64 ctype = 0;
        bool normalized = false;
    };

    Status Bad(i64 index, std::string why) const {
        return Err(m_name, "asset.gltf.accessor", Fmt("접근자 {} 를 읽을 수 없다: {}", index, why),
                   "파일이 잘렸거나 이 로더가 모르는 형식이다. Blender 등에서 glTF 바이너리(.glb)로 다시 내보내라");
    }

    Status Describe(i64 index, Info& a) const {
        const Value& accs = m_j["accessors"];
        if (index < 0 || static_cast<usize>(index) >= accs.Size()) return Bad(index, "범위 밖 인덱스");
        const Value& acc = accs.At(static_cast<usize>(index));
        if (acc.Has("sparse")) return Bad(index, "희소(sparse) 접근자는 아직 지원하지 않는다");
        const i64 rawCount = acc["count"].AsInt(0);
        const i64 rawOffset = acc["byteOffset"].AsInt(0);
        if (rawCount < 0 || rawOffset < 0) return Bad(index, "count/byteOffset 이 음수다");
        a.count = static_cast<usize>(rawCount);
        a.ctype = acc["componentType"].AsInt(0);
        a.csize = ComponentSize(a.ctype);
        a.comps = TypeCount(acc["type"].AsString());
        a.normalized = acc["normalized"].AsBool(false);
        if (!a.csize || !a.comps) return Bad(index, "알 수 없는 componentType/type");
        if (!acc.Has("bufferView")) return Bad(index, "bufferView 가 없다(0 으로 채운 접근자는 지원하지 않는다)");
        const i64 viewIndex = acc["bufferView"].AsInt(-1);
        std::span<const u8> view = ViewBytes(viewIndex);
        if (view.empty() && a.count > 0) return Bad(index, "bufferView 가 BIN 청크 밖을 가리킨다");
        const usize elem = a.csize * a.comps;
        const i64 stride = m_j["bufferViews"].At(static_cast<usize>(viewIndex))["byteStride"].AsInt(0);
        // 명세: byteStride 는 4..252, 4의 배수. 없으면 촘촘하게(elem).
        if (stride != 0 && (stride < 4 || stride > 252 || stride % 4 != 0)) return Bad(index, "byteStride 가 4..252 의 4의 배수가 아니다");
        a.stride = stride ? static_cast<usize>(stride) : elem;
        const usize off = static_cast<usize>(rawOffset);
        if (a.count > 0) {
            if (off > view.size() || a.stride < elem || elem > view.size() - off) return Bad(index, "오프셋·간격이 잘못됐다");
            // 곱하기 전에 나눗셈으로 상한을 잰다 — count 가 거대하면 (count-1)*stride 가 넘쳐 검사를 통과해 버린다.
            if (a.count - 1 > (view.size() - off - elem) / a.stride) return Bad(index, "데이터가 bufferView 끝을 넘는다");
        }
        a.base = view.data() + off;
        return Status::Ok();
    }

    static float Component(const u8* p, i64 type, bool normalized) {
        switch (type) {
            case 5126: { float f; std::memcpy(&f, p, 4); return f; }
            case 5121: return normalized ? p[0] / 255.0f : static_cast<float>(p[0]);
            case 5120: { const auto v = static_cast<i8>(p[0]); return normalized ? std::max(v / 127.0f, -1.0f) : v; }
            case 5123: { const u16 v = static_cast<u16>(p[0] | (p[1] << 8)); return normalized ? v / 65535.0f : v; }
            case 5122: { const auto v = static_cast<i16>(static_cast<u16>(p[0] | (p[1] << 8))); return normalized ? std::max(v / 32767.0f, -1.0f) : v; }
            case 5125: return static_cast<float>(ReadU32(p));
            default: return 0;
        }
    }

    const Value& m_j;
    std::span<const u8> m_bin;
    std::string_view m_name;
};

Mat4 NodeLocal(const Value& n) {
    if (const Value* mtx = n.Find("matrix"); mtx && mtx->Size() == 16) {
        // glTF 는 열우선 배열의 열벡터 행렬이다. 그 배열을 행우선으로 읽으면 곧 이 엔진의 행벡터 행렬이다.
        Mat4 m;
        for (usize i = 0; i < 16; ++i) (&m.m[0][0])[i] = static_cast<float>(mtx->At(i).AsFloat());
        return m;
    }
    auto vec = [&](const char* key, std::initializer_list<float> def) {
        std::vector<float> v(def);
        if (const Value* a = n.Find(key)) {
            for (usize i = 0; i < v.size() && i < a->Size(); ++i) v[i] = static_cast<float>(a->At(i).AsFloat());
        }
        return v;
    };
    const auto t = vec("translation", {0, 0, 0});
    const auto r = vec("rotation", {0, 0, 0, 1});
    const auto s = vec("scale", {1, 1, 1});
    // 열벡터 T·R·S 는 행벡터로 S·R·T.
    return Mat4::Scale({s[0], s[1], s[2]}) * Mat4::RotationQuat(r[0], r[1], r[2], r[3]) * Mat4::Translation({t[0], t[1], t[2]});
}

/// Mat4::RotationQuat 의 역: 순수 회전(행벡터) 3x3 → 쿼터니언 (x, y, z, w).
math::Vec4 QuatFromRotation(const float r[3][3]) {
    const float tr = r[0][0] + r[1][1] + r[2][2];
    float x, y, z, w;
    if (tr > 0) {
        w = std::sqrt(1 + tr) * 0.5f;
        const float k = 0.25f / w;
        x = (r[1][2] - r[2][1]) * k; y = (r[2][0] - r[0][2]) * k; z = (r[0][1] - r[1][0]) * k;
    } else if (r[0][0] >= r[1][1] && r[0][0] >= r[2][2]) {
        x = std::sqrt(std::max(0.0f, 1 + r[0][0] - r[1][1] - r[2][2])) * 0.5f;
        const float k = 0.25f / x;
        w = (r[1][2] - r[2][1]) * k; y = (r[0][1] + r[1][0]) * k; z = (r[2][0] + r[0][2]) * k;
    } else if (r[1][1] >= r[2][2]) {
        y = std::sqrt(std::max(0.0f, 1 + r[1][1] - r[0][0] - r[2][2])) * 0.5f;
        const float k = 0.25f / y;
        w = (r[2][0] - r[0][2]) * k; x = (r[0][1] + r[1][0]) * k; z = (r[1][2] + r[2][1]) * k;
    } else {
        z = std::sqrt(std::max(0.0f, 1 + r[2][2] - r[0][0] - r[1][1])) * 0.5f;
        const float k = 0.25f / z;
        w = (r[0][1] - r[1][0]) * k; x = (r[2][0] + r[0][2]) * k; y = (r[1][2] + r[2][1]) * k;
    }
    return {x, y, z, w};
}

/// 노드의 바인드 지역 TRS. "matrix" 노드는 S·R·T(행벡터)로 분해한다(기울임 없음 가정 — glTF 명세가 요구).
Joint JointFromNode(const Value& n) {
    Joint jt;
    if (const Value* mtx = n.Find("matrix"); mtx && mtx->Size() == 16) {
        float m[4][4];
        for (usize i = 0; i < 16; ++i) (&m[0][0])[i] = static_cast<float>(mtx->At(i).AsFloat());
        jt.t = {m[3][0], m[3][1], m[3][2]};
        float s[3], rot[3][3];
        for (int i = 0; i < 3; ++i) s[i] = std::sqrt(m[i][0] * m[i][0] + m[i][1] * m[i][1] + m[i][2] * m[i][2]);
        const float det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                          m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
        if (det < 0) s[0] = -s[0];   // 거울은 X 크기로 옮긴다
        for (int i = 0; i < 3; ++i)
            for (int c = 0; c < 3; ++c) rot[i][c] = s[i] != 0 ? m[i][c] / s[i] : (i == c ? 1.0f : 0.0f);
        jt.s = {s[0], s[1], s[2]};
        jt.r = QuatFromRotation(rot);
        return jt;
    }
    auto get = [&](const char* key, float* out, usize count) {
        if (const Value* a = n.Find(key)) {
            for (usize i = 0; i < count && i < a->Size(); ++i) out[i] = static_cast<float>(a->At(i).AsFloat());
        }
    };
    float t[3] = {0, 0, 0}, r[4] = {0, 0, 0, 1}, s[3] = {1, 1, 1};
    get("translation", t, 3);
    get("rotation", r, 4);
    get("scale", s, 3);
    jt.t = {t[0], t[1], t[2]};
    jt.r = {r[0], r[1], r[2], r[3]};
    jt.s = {s[0], s[1], s[2]};
    return jt;
}

Vec3 Origin(const Mat4& m) { return {m.m[3][0], m.m[3][1], m.m[3][2]}; }

/// 회전·크기 부분(3x3)의 행렬식. 음수면 거울 변환이다.
float Det3(const Mat4& m) {
    return m.m[0][0] * (m.m[1][1] * m.m[2][2] - m.m[1][2] * m.m[2][1]) -
           m.m[0][1] * (m.m[1][0] * m.m[2][2] - m.m[1][2] * m.m[2][0]) +
           m.m[0][2] * (m.m[1][0] * m.m[2][1] - m.m[1][1] * m.m[2][0]);
}

/// VRM 휴머노이드 뼈 이름 → 노드 인덱스.
std::map<std::string, i64> HumanBones(const Value& j, int vrm) {
    std::map<std::string, i64> out;
    if (vrm == 1) {
        const Value& bones = j["extensions"]["VRM"]["humanoid"]["humanBones"];
        for (usize i = 0; i < bones.Size(); ++i) out[bones.At(i)["bone"].AsString()] = bones.At(i)["node"].AsInt(-1);
    } else if (vrm == 2) {
        const Value& bones = j["extensions"]["VRMC_vrm"]["humanoid"]["humanBones"];
        if (bones.IsMap()) {
            for (const doc::MapEntry& e : bones.Entries()) out[e.key] = e.value["node"].AsInt(-1);
        }
    }
    return out;
}

std::vector<u8> DecodeBase64(std::string_view s) {
    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::vector<u8> out;
    u32 acc = 0;
    int bits = 0;
    for (char c : s) {
        const int v = val(c);
        if (v < 0) continue;
        acc = (acc << 6) | static_cast<u32>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<u8>((acc >> bits) & 0xFF));
        }
    }
    return out;
}

} // namespace

Result<Model> ParseGlb(std::span<const u8> bytes, std::string_view name, const LoadOptions& options) {
    if (bytes.size() < 20 || ReadU32(bytes.data()) != kMagic) {
        return Err(name, "asset.gltf.not_glb", "glTF 바이너리(GLB/VRM)가 아니다",
                   "확장자가 .glb/.vrm 이어도 내용이 'glTF' 로 시작해야 한다. .gltf(텍스트)면 .glb 로 내보내라");
    }
    const u32 version = ReadU32(bytes.data() + 4);
    const u32 total = ReadU32(bytes.data() + 8);
    if (version != 2) {
        return Err(name, "asset.gltf.version", Fmt("glTF 버전 {} 는 지원하지 않는다", version), "glTF 2.0 으로 다시 내보내라");
    }
    if (total > bytes.size()) {
        return Err(name, "asset.gltf.truncated", Fmt("파일이 잘렸다: 머리글은 {}바이트, 실제 {}바이트", total, bytes.size()),
                   "복사·다운로드가 끝까지 됐는지 확인하라 (Perforce/Git LFS 포인터 파일일 수도 있다)");
    }
    std::string_view jsonText;
    std::span<const u8> bin;
    for (usize p = 12; p + 8 <= total;) {
        const u32 len = ReadU32(bytes.data() + p);
        const u32 type = ReadU32(bytes.data() + p + 4);
        if (len > total - p - 8) {
            return Err(name, "asset.gltf.truncated", "청크가 파일 끝을 넘는다", "파일이 손상됐다. 원본에서 다시 내보내라");
        }
        const u8* body = bytes.data() + p + 8;
        if (type == kChunkJson && jsonText.empty()) jsonText = {reinterpret_cast<const char*>(body), len};
        else if (type == kChunkBin && bin.empty()) bin = {body, len};
        p += 8 + len;
    }
    if (jsonText.empty()) return Err(name, "asset.gltf.json", "JSON 청크가 없다", "올바른 GLB 가 아니다");

    Value parsed;
    DiagnosticBag jd;
    doc::JsonParseOptions jo;
    jo.allowComments = false;
    jo.allowTrailingComma = false;
    jo.duplicateKeyIsError = false;
    jo.maxDepth = 256;
    if (!doc::ParseJson(jsonText, parsed, jd, jo)) {
        std::string why = jd.Items().empty() ? std::string("?") : jd.Items().front().message;
        return Err(name, "asset.gltf.json", "glTF JSON 을 읽지 못했다: " + why, "내보내기 도구가 만든 파일이 손상됐다");
    }

    // 반드시 const 로만 읽는다. 비-const operator[] 는 없는 키를 끼워 넣어 벡터를 재할당하고,
    // 앞서 받아 둔 참조(nodes, meshes …)를 허공에 매단다(리뷰에서 재현된 use-after-free).
    const Value& j = parsed;

    Model model;
    const Value& ext = j["extensions"];
    if (ext.Has("VRMC_vrm")) {
        model.vrm = 2;
        model.title = ext["VRMC_vrm"]["meta"]["name"].AsString();
    } else if (ext.Has("VRM")) {
        model.vrm = 1;
        model.title = ext["VRM"]["meta"]["title"].AsString();
    }
    Reader rd(j, bin, name);

    // ── 이미지·재질 ──────────────────────────────────────────────
    const Value& images = j["images"];
    for (usize i = 0; i < images.Size(); ++i) {
        const Value& im = images.At(i);
        ModelImage out;
        out.mime = im["mimeType"].AsString();
        if (im.Has("bufferView")) {
            std::span<const u8> b = rd.ViewBytes(im["bufferView"].AsInt(-1));
            out.bytes.assign(b.begin(), b.end());
        } else if (const std::string& uri = im["uri"].AsString(); uri.rfind("data:", 0) == 0) {
            const usize comma = uri.find(',');
            if (comma != std::string::npos) out.bytes = DecodeBase64(std::string_view(uri).substr(comma + 1));
        }
        model.images.push_back(std::move(out));   // 바깥 파일 uri 는 빈 이미지(텍스처 없이 기본색)
    }
    const Value& textures = j["textures"];
    const Value& materials = j["materials"];
    for (usize i = 0; i < materials.Size(); ++i) {
        const Value& m = materials.At(i);
        ModelMaterial mat;
        mat.name = m["name"].AsString();
        const Value& pbr = m["pbrMetallicRoughness"];
        if (const Value* f = pbr.Find("baseColorFactor"); f && f->Size() == 4) {
            mat.baseColor = {static_cast<float>(f->At(0).AsFloat()), static_cast<float>(f->At(1).AsFloat()),
                             static_cast<float>(f->At(2).AsFloat()), static_cast<float>(f->At(3).AsFloat())};
        }
        if (const Value* t = pbr.Find("baseColorTexture")) {
            const i64 ti = (*t)["index"].AsInt(-1);
            if (ti >= 0 && static_cast<usize>(ti) < textures.Size()) {
                const i64 src = textures.At(static_cast<usize>(ti))["source"].AsInt(-1);
                if (src >= 0 && static_cast<usize>(src) < model.images.size()) mat.image = static_cast<i32>(src);
            }
        }
        const std::string& am = m["alphaMode"].AsString();
        mat.alpha = am == "MASK" ? AlphaMode::Mask : am == "BLEND" ? AlphaMode::Blend : AlphaMode::Opaque;
        mat.alphaCutoff = static_cast<float>(m["alphaCutoff"].AsFloat(0.5));
        model.materials.push_back(std::move(mat));
    }

    // ── 노드 계층 ───────────────────────────────────────────────
    const Value& nodes = j["nodes"];
    const usize nodeCount = nodes.Size();
    std::vector<Mat4> local(nodeCount), world(nodeCount);
    std::vector<i64> parent(nodeCount, -1);
    for (usize i = 0; i < nodeCount; ++i) {
        local[i] = NodeLocal(nodes.At(i));
        const Value& ch = nodes.At(i)["children"];
        for (usize c = 0; c < ch.Size(); ++c) {
            const i64 k = ch.At(c).AsInt(-1);
            if (k >= 0 && static_cast<usize>(k) < nodeCount && parent[static_cast<usize>(k)] < 0) parent[static_cast<usize>(k)] = static_cast<i64>(i);
        }
    }
    // 월드 행렬: 재귀하지 않는다(노드 20만 단 사슬이면 스택이 넘친다). 끝난 조상이나 뿌리까지 부모 사슬을
    // 명시 스택에 쌓고 위에서부터 내려온다. 순환(잘못된 파일)은 "방문 중" 노드를 만나면 거기서 끊는다.
    std::vector<u8> state(nodeCount, 0);   // 0 아직, 1 사슬에 쌓임, 2 끝
    std::vector<usize> chain;
    auto recompute = [&] {
        std::fill(state.begin(), state.end(), u8{0});
        for (usize i = 0; i < nodeCount; ++i) {
            chain.clear();
            for (i64 k = static_cast<i64>(i); k >= 0 && state[static_cast<usize>(k)] == 0; k = parent[static_cast<usize>(k)]) {
                state[static_cast<usize>(k)] = 1;
                chain.push_back(static_cast<usize>(k));
            }
            for (usize c = chain.size(); c-- > 0;) {
                const usize k = chain[c];
                const i64 p = parent[k];
                world[k] = p >= 0 && state[static_cast<usize>(p)] == 2 ? local[k] * world[static_cast<usize>(p)] : local[k];
                state[k] = 2;
            }
        }
    };
    recompute();

    // ── 스켈레톤(skins[0]) ──────────────────────────────────────
    // 파일의 바인드 TRS 를 그대로 담는다(팔 내리기 전). 관절의 부모 = 노드 사슬에서 가장 가까운, 같은 스킨의 관절.
    const Value& skins = j["skins"];
    if (skins.Size() > 0) {
        const Value& skin0 = skins.At(0);
        const Value& joints = skin0["joints"];
        std::vector<float> ibm;
        if (skin0.Has("inverseBindMatrices")) {
            if (Status s = rd.Floats(skin0["inverseBindMatrices"].AsInt(-1), 16, ibm); !s) return s.Error();
        }
        std::map<i64, i32> jointOfNode;
        for (usize k = 0; k < joints.Size(); ++k) jointOfNode.emplace(joints.At(k).AsInt(-1), static_cast<i32>(k));
        model.skeleton.joints.resize(joints.Size());
        for (usize k = 0; k < joints.Size(); ++k) {
            Joint& jt = model.skeleton.joints[k];
            const i64 jn = joints.At(k).AsInt(-1);
            if (jn < 0 || static_cast<usize>(jn) >= nodeCount) continue;   // 기본값(단위)
            jt = JointFromNode(nodes.At(static_cast<usize>(jn)));
            if (ibm.size() >= (k + 1) * 16) std::memcpy(&jt.inverseBind.m[0][0], &ibm[k * 16], sizeof(float) * 16);
            // 부모 사슬을 반복문으로 오른다. 순환이면 nodeCount 걸음 안에 끊는다.
            i64 p = parent[static_cast<usize>(jn)];
            for (usize step = 0; p >= 0 && step < nodeCount; ++step, p = parent[static_cast<usize>(p)]) {
                if (const auto it = jointOfNode.find(p); it != jointOfNode.end()) { jt.parent = it->second; break; }
            }
        }
        for (const auto& [bone, node] : HumanBones(j, model.vrm)) {
            if (const auto it = jointOfNode.find(node); it != jointOfNode.end()) model.skeleton.humanoid[bone] = it->second;
        }
    }

    // VRM: T 포즈 팔을 내린다(위팔을 아래팔 방향 → 아래쪽으로 armDown 도). 월드에서 돌린 뒤 지역 행렬로 되돌린다.
    if (model.vrm && options.armDownDegrees > 0) {
        const auto bones = HumanBones(j, model.vrm);
        for (const char* side : {"left", "right"}) {
            const auto up = bones.find(std::string(side) + "UpperArm");
            const auto low = bones.find(std::string(side) + "LowerArm");
            if (up == bones.end() || low == bones.end()) continue;
            const i64 u = up->second, l = low->second;
            if (u < 0 || l < 0 || static_cast<usize>(u) >= nodeCount || static_cast<usize>(l) >= nodeCount) continue;
            const Vec3 o = Origin(world[static_cast<usize>(u)]);
            const Vec3 dir = math::Normalize(Origin(world[static_cast<usize>(l)]) - o);
            const Vec3 down{0, -1, 0};
            const Vec3 axis = math::Normalize(math::Cross(dir, down));
            if (math::Length(axis) < 0.5f) continue;   // 이미 아래를 향한다
            const float between = std::acos(std::clamp(math::Dot(dir, down), -1.0f, 1.0f));
            const float angle = std::min(between, math::Radians(options.armDownDegrees));
            const Mat4 rotated = world[static_cast<usize>(u)] * Mat4::Translation(o * -1.0f) *
                                 Mat4::RotationAxis(axis, angle) * Mat4::Translation(o);
            const i64 p = parent[static_cast<usize>(u)];
            local[static_cast<usize>(u)] = p >= 0 ? rotated * world[static_cast<usize>(p)].Inverse() : rotated;
            recompute();
        }
    }

    // ── 메시 ────────────────────────────────────────────────────
    const Value& meshes = j["meshes"];
    // glTF(오른손, 앞 +Z, 모델 오른쪽 -X) → 엔진(왼손, 앞 +Z, 오른쪽 +X): X 를 뒤집는다.
    // VRM 0.x 는 앞이 -Z 로 저장된다(유니티 관례): Z 를 뒤집으면 앞이 +Z, 오른쪽 +X 가 된다.
    // model.vrm: 0 = 일반 glTF, 1 = VRM 0.x("VRM" 확장), 2 = VRM 1.0("VRMC_vrm"). Z 를 뒤집는 것은 VRM 0.x 뿐.
    // (w1 Qwen 리뷰가 이 값을 "VRM1" 로 읽고 반대로 고치라 했다 — 이름만 보고 오해하기 쉬워 적어 둔다.)
    constexpr int kVrm0 = 1;
    const bool flipZ = model.vrm == kVrm0;
    auto toEngine = [&](Vec3 v) { return flipZ ? Vec3{v.x, v.y, -v.z} : Vec3{-v.x, v.y, v.z}; };

    for (usize ni = 0; ni < nodeCount; ++ni) {
        const Value& node = nodes.At(ni);
        if (!node.Has("mesh")) continue;
        const i64 mi = node["mesh"].AsInt(-1);
        if (mi < 0 || static_cast<usize>(mi) >= meshes.Size()) continue;

        // 스킨이면 조인트 행렬(역바인드 × 지금 포즈의 조인트 월드)로 정점을 옮긴다. 메시 노드 자신의 변환은 쓰지 않는다(명세).
        std::vector<Mat4> jointMats;
        if (node.Has("skin")) {
            // 범위 밖이면 At 이 null 값을 돌려준다(관절 0개 → 스킨 없이 그린다). 음수도 거대한 usize 가 되어 같은 길.
            const Value& skin = skins.At(static_cast<usize>(node["skin"].AsInt(0)));
            const Value& joints = skin["joints"];
            std::vector<float> ibm;
            if (skin.Has("inverseBindMatrices")) {
                if (Status s = rd.Floats(skin["inverseBindMatrices"].AsInt(-1), 16, ibm); !s) return s.Error();
            }
            jointMats.resize(joints.Size());
            for (usize k = 0; k < joints.Size(); ++k) {
                // glTF 의 열 우선 배열을 행 우선으로 그대로 읽으면 전치가 되고, 그것이 곧 행벡터 규약의 행렬이다.
                // 그래서 열벡터의 J = W·IBM 은 여기서 IBM × W 가 된다. inv 는 기본이 단위행렬.
                Mat4 inv;
                if (ibm.size() >= (k + 1) * 16) std::memcpy(&inv.m[0][0], &ibm[k * 16], sizeof(float) * 16);
                const i64 jn = joints.At(k).AsInt(-1);
                jointMats[k] = (jn >= 0 && static_cast<usize>(jn) < nodeCount) ? inv * world[static_cast<usize>(jn)] : inv;
            }
        }

        const Value& prims = meshes.At(static_cast<usize>(mi))["primitives"];
        for (usize pi = 0; pi < prims.Size(); ++pi) {
            const Value& prim = prims.At(pi);
            if (prim["mode"].AsInt(4) != 4) continue;   // 삼각형만
            const Value& attr = prim["attributes"];
            if (!attr.Has("POSITION")) continue;
            std::vector<float> pos, nrm, uv, wts;
            std::vector<u32> jnt, idx;
            if (Status s = rd.Floats(attr["POSITION"].AsInt(-1), 3, pos); !s) return s.Error();
            const usize n = pos.size() / 3;
            if (attr.Has("NORMAL")) { if (Status s = rd.Floats(attr["NORMAL"].AsInt(-1), 3, nrm); !s) return s.Error(); }
            if (attr.Has("TEXCOORD_0")) { if (Status s = rd.Floats(attr["TEXCOORD_0"].AsInt(-1), 2, uv); !s) return s.Error(); }
            const bool skinned = !jointMats.empty() && attr.Has("JOINTS_0") && attr.Has("WEIGHTS_0");
            if (skinned) {
                if (Status s = rd.UInts(attr["JOINTS_0"].AsInt(-1), 4, jnt); !s) return s.Error();
                if (Status s = rd.Floats(attr["WEIGHTS_0"].AsInt(-1), 4, wts); !s) return s.Error();
            }
            // 모든 정점 속성은 POSITION 과 개수가 같아야 한다(명세). 다르면 아래 루프가 범위 밖을 읽는다.
            const auto sameCount = [&](const std::vector<float>& f, const std::vector<u32>* u, usize comps, const char* what) -> Status {
                const usize got = u ? u->size() : f.size();
                if ((u ? !u->empty() : !f.empty()) && got != n * comps) {
                    return Err(name, "asset.gltf.accessor",
                               Fmt("메시 {} 의 {} 개수({})가 정점 수 {} 와 다르다", mi, what, got / comps, n),
                               "파일이 손상됐다. 원본에서 다시 내보내라");
                }
                return Status::Ok();
            };
            if (Status s = sameCount(nrm, nullptr, 3, "NORMAL"); !s) return s.Error();
            if (Status s = sameCount(uv, nullptr, 2, "TEXCOORD_0"); !s) return s.Error();
            if (skinned) {
                if (Status s = sameCount(wts, nullptr, 4, "WEIGHTS_0"); !s) return s.Error();
                if (Status s = sameCount(wts, &jnt, 4, "JOINTS_0"); !s) return s.Error();
                if (jnt.empty() || wts.empty()) {
                    return Err(name, "asset.gltf.accessor", Fmt("메시 {} 의 JOINTS_0/WEIGHTS_0 가 비었다", mi),
                               "파일이 손상됐다. 원본에서 다시 내보내라");
                }
            }
            if (prim.Has("indices")) {
                if (Status s = rd.UInts(prim["indices"].AsInt(-1), 1, idx); !s) return s.Error();
            } else {
                idx.resize(n);
                for (usize i = 0; i < n; ++i) idx[i] = static_cast<u32>(i);
            }
            ModelPrimitive out;
            out.material = static_cast<i32>(prim["material"].AsInt(-1));
            out.vertices.resize(n);
            for (usize i = 0; i < n; ++i) {
                Vec3 p{pos[i * 3], pos[i * 3 + 1], pos[i * 3 + 2]};
                Vec3 q = nrm.size() >= (i + 1) * 3 ? Vec3{nrm[i * 3], nrm[i * 3 + 1], nrm[i * 3 + 2]} : Vec3{0, 1, 0};
                if (skinned) {
                    Vec3 sp{0, 0, 0}, sq{0, 0, 0};
                    float wsum = 0;
                    for (usize k = 0; k < 4; ++k) {
                        const float w = wts[i * 4 + k];
                        const u32 jk = jnt[i * 4 + k];
                        if (w <= 0 || jk >= jointMats.size()) continue;
                        sp = sp + jointMats[jk].TransformPoint(p) * w;
                        sq = sq + jointMats[jk].TransformDirection(q) * w;
                        wsum += w;
                    }
                    if (wsum > 1e-6f) { p = sp * (1.0f / wsum); q = sq; }
                } else {
                    p = world[ni].TransformPoint(p);
                    q = world[ni].TransformDirection(q);
                }
                p = toEngine(p);
                q = math::Normalize(toEngine(q));
                ModelVertex& v = out.vertices[i];
                v.px = p.x; v.py = p.y; v.pz = p.z;
                v.nx = q.x; v.ny = q.y; v.nz = q.z;
                if (uv.size() >= (i + 1) * 2) { v.u = uv[i * 2]; v.v = uv[i * 2 + 1]; }
            }
            if (skinned) {
                // 런타임 스키닝용: 파일 값 그대로(glTF 공간, 거울 전). 스킨 메시는 노드 자신의 변환을 쓰지 않는다(명세).
                out.skin = static_cast<int>(node["skin"].AsInt(0));
                out.weights4 = wts;
                out.joints4.resize(jnt.size());
                for (usize k = 0; k < jnt.size(); ++k) out.joints4[k] = static_cast<u16>(std::min<u32>(jnt[k], 0xFFFF));
                out.bindVertices.resize(n);
                for (usize i = 0; i < n; ++i) {
                    ModelVertex& b = out.bindVertices[i];
                    b.px = pos[i * 3]; b.py = pos[i * 3 + 1]; b.pz = pos[i * 3 + 2];
                    if (nrm.size() >= (i + 1) * 3) { b.nx = nrm[i * 3]; b.ny = nrm[i * 3 + 1]; b.nz = nrm[i * 3 + 2]; }
                    b.u = out.vertices[i].u; b.v = out.vertices[i].v;
                }
            }
            // 인덱스 검사: 정점 범위 밖을 가리키면 그리다가 GPU 가 아무 데나 읽는다.
            for (u32 k : idx) {
                if (k >= n) {
                    return Err(name, "asset.gltf.accessor", Fmt("메시 {} 의 인덱스 {} 가 정점 수 {} 를 넘는다", mi, k, n),
                               "파일이 손상됐다. 원본에서 다시 내보내라");
                }
            }
            idx.resize(idx.size() / 3 * 3);
            // 한 축을 뒤집으면(거울) 삼각형 감김도 뒤집힌다 → 엔진의 앞면(시계 방향)에 맞춰 둘째·셋째를 바꾼다.
            // 노드 자신이 거울(행렬식 < 0, 예: scale [-1,1,1])이면 명세상 감김이 이미 뒤집혀 있어 우리 거울과 상쇄된다.
            const bool nodeMirrored = !skinned && Det3(world[ni]) < 0;
            if (!nodeMirrored) {
                for (usize t = 0; t + 2 < idx.size(); t += 3) std::swap(idx[t + 1], idx[t + 2]);
            }
            out.indices = std::move(idx);
            model.triangleCount += static_cast<u32>(out.indices.size() / 3);
            model.primitives.push_back(std::move(out));
        }
    }
    if (model.primitives.empty()) {
        return Err(name, "asset.gltf.empty", "그릴 삼각형 메시가 없다",
                   "씬에 메시가 있는지, 내보낼 때 '선택한 것만' 이 켜져 있지 않았는지 확인하라");
    }
    bool first = true;
    for (const ModelPrimitive& p : model.primitives) {
        for (const ModelVertex& v : p.vertices) {
            if (first) { model.boundsMin = model.boundsMax = {v.px, v.py, v.pz}; first = false; continue; }
            model.boundsMin = {std::min(model.boundsMin.x, v.px), std::min(model.boundsMin.y, v.py), std::min(model.boundsMin.z, v.pz)};
            model.boundsMax = {std::max(model.boundsMax.x, v.px), std::max(model.boundsMax.y, v.py), std::max(model.boundsMax.z, v.pz)};
        }
    }
    return model;
}

Status ProbeGlb(const std::string& path) {
    auto head = fs::ReadFileHead(path, 12);
    if (!head) {
        return Err(path, "asset.file.unreadable", Fmt("'{}' 를 읽을 수 없다", path), "경로와 권한을 확인하라");
    }
    const std::vector<u8>& h = head.Value();
    if (h.size() < 12 || ReadU32(h.data()) != kMagic) {
        return Err(path, "asset.gltf.not_glb", "glTF 바이너리(GLB/VRM)가 아니다",
                   "내용이 'glTF' 로 시작해야 한다. Git LFS/Perforce 포인터 파일이거나 .gltf(텍스트)일 수 있다 — .glb 로 내보내라");
    }
    if (ReadU32(h.data() + 4) != 2) {
        return Err(path, "asset.gltf.version", Fmt("glTF 버전 {} 는 지원하지 않는다", ReadU32(h.data() + 4)), "glTF 2.0 으로 다시 내보내라");
    }
    const i64 size = fs::FileSize(path);
    if (size < 0 || static_cast<i64>(ReadU32(h.data() + 8)) > size) {
        return Err(path, "asset.gltf.truncated", "파일이 머리글에 적힌 길이보다 짧다", "복사·다운로드가 끝까지 됐는지 확인하라");
    }
    return Status::Ok();
}

Result<Model> LoadModel(const std::string& path, const LoadOptions& options) {
    auto bytes = fs::ReadBinaryFile(path);
    if (!bytes) {
        return Err(path, "asset.file.unreadable", Fmt("'{}' 를 읽을 수 없다", path),
                   "경로와 권한을 확인하라. 개인 애셋이면 Games/LocalAssets.yaml 의 경로가 이 PC 에 맞는지 보라");
    }
    return ParseGlb(bytes.Value(), path, options);
}

} // namespace alice::asset
