// SPDX-License-Identifier: MIT
// One field list per component drives both decode and encode, so the two directions cannot disagree
// on names or order. Defaults live in the struct initializers; Runtime_Scene_Tests compares them with
// the schema defaults so neither side can drift silently.
#include "Runtime/Scene/Components.h"

#include "Foundation/StringUtil.h"
#include "Schema/Registry.h"

#include <cmath>
#include <new>
#include <type_traits>

namespace alice::runtime::scene {
namespace {

// ── Enum spellings (schema enum order) ───────────────────────────────────────
template <typename E> struct EnumNames;
template <> struct EnumNames<CameraProjection> {
    static constexpr std::array<std::string_view, 2> values{"perspective", "orthographic"};
};
template <> struct EnumNames<LightKind> {
    static constexpr std::array<std::string_view, 3> values{"directional", "point", "spot"};
};
template <> struct EnumNames<ColliderShape> {
    static constexpr std::array<std::string_view, 4> values{"box", "sphere", "capsule", "mesh"};
};
template <> struct EnumNames<PrimitiveShape> {
    static constexpr std::array<std::string_view, 5> values{"cube", "sphere", "cylinder", "plane", "cone"};
};
template <> struct EnumNames<TextAnchor> {
    static constexpr std::array<std::string_view, 9> values{"topLeft", "top", "topRight", "left", "center",
                                                            "right", "bottomLeft", "bottom", "bottomRight"};
};
template <> struct EnumNames<TextAlign> {
    static constexpr std::array<std::string_view, 3> values{"left", "center", "right"};
};

// ── Colors ───────────────────────────────────────────────────────────────────
int HexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Accepts exactly what TextFormat::ColorHex accepts: #rgb, #rrggbb, #rrggbbaa.
bool ParseColor(std::string_view text, SrgbColor& out) {
    if (text.empty() || text.front() != '#') return false;
    const std::string_view digits = text.substr(1);
    std::array<int, 4> bytes{255, 255, 255, 255};
    if (digits.size() == 3) {
        for (usize i = 0; i < 3; ++i) {
            const int d = HexDigit(digits[i]);
            if (d < 0) return false;
            bytes[i] = d * 17;
        }
    } else if (digits.size() == 6 || digits.size() == 8) {
        for (usize i = 0; i < digits.size() / 2; ++i) {
            const int hi = HexDigit(digits[i * 2]), lo = HexDigit(digits[i * 2 + 1]);
            if (hi < 0 || lo < 0) return false;
            bytes[i] = hi * 16 + lo;
        }
    } else {
        return false;
    }
    out = SrgbColor::Bytes(static_cast<u8>(bytes[0]), static_cast<u8>(bytes[1]), static_cast<u8>(bytes[2]),
                           static_cast<u8>(bytes[3]));
    return true;
}

std::string FormatColor(const SrgbColor& color) {
    constexpr char kHex[] = "0123456789abcdef";
    std::string out = "#";
    const usize channels = color.rgba[3] >= 1.0f ? 3 : 4;
    for (usize i = 0; i < channels; ++i) {
        const f32 clamped = color.rgba[i] < 0 ? 0 : (color.rgba[i] > 1 ? 1 : color.rgba[i]);
        const long byte = std::lround(clamped * 255.0f);
        out += kHex[(byte >> 4) & 0xf];
        out += kHex[byte & 0xf];
    }
    return out;
}

// ── Decoder: absent fields keep the constructed default ──────────────────────
class Decoder {
public:
    Decoder(const doc::Value& map, const SourceLocation& source, std::string_view schemaId)
        : m_map(map), m_source(source), m_schemaId(schemaId) {}

    Status Outcome() const { return m_status; }

    template <typename T> void operator()(std::string_view key, T& field) {
        if (!m_map.IsMap()) return Fail(key, m_map, "a mapping");
        const doc::Value* value = m_map.Find(key);
        if (!value) return;
        Read(key, *value, field);
    }

private:
    void Fail(std::string_view key, const doc::Value& value, std::string_view expected) {
        if (!m_status) return;   // Keep the first failure; later fields are still attempted.
        Diagnostic d = MakeError("runtime.codec.invalid_value",
            Fmt("'{}' cannot be decoded as {}", key, expected),
            Fmt("write {} here; run 'alice schema show {}' for the field's type", expected, m_schemaId));
        d.file = m_source.file;
        d.path = m_source.path.empty() ? std::string(key) : m_source.path + "." + std::string(key);
        d.mark = value.mark.Valid() ? value.mark : m_source.mark;
        m_status = Status(std::move(d));
    }

    void Read(std::string_view key, const doc::Value& v, f64& out) {
        if (!v.IsNumber()) return Fail(key, v, "a number");
        out = v.AsFloat();
    }
    void Read(std::string_view key, const doc::Value& v, i64& out) {
        if (!v.IsInt()) return Fail(key, v, "an integer");
        out = v.AsInt();
    }
    void Read(std::string_view key, const doc::Value& v, bool& out) {
        if (!v.IsBool()) return Fail(key, v, "true or false");
        out = v.AsBool();
    }
    void Read(std::string_view key, const doc::Value& v, std::string& out) {
        if (!v.IsString()) return Fail(key, v, "a string");
        out = v.AsString();
    }
    void Read(std::string_view key, const doc::Value& v, SrgbColor& out) {
        if (!v.IsString() || !ParseColor(v.AsString(), out)) return Fail(key, v, "a quoted \"#rrggbb\" color");
    }
    void Read(std::string_view key, const doc::Value& v, BindTerm& out) {
        if (v.IsNull()) { out = {}; return; }
        if (v.IsNumber()) { out = {BindTerm::Kind::Number, v.AsFloat(), {}}; return; }
        if (v.IsString()) { out = {BindTerm::Kind::Expression, 0, v.AsString()}; return; }
        Fail(key, v, "a number, an expression string or null");
    }
    void Read(std::string_view key, const doc::Value& v, std::vector<std::string>& out) {
        if (!v.IsSeq()) return Fail(key, v, "a list of strings");
        out.clear();
        for (const doc::Value& item : v.Items()) {
            if (!item.IsString()) return Fail(key, item, "a list of strings");
            out.push_back(item.AsString());
        }
    }
    template <typename T, usize N> void Read(std::string_view key, const doc::Value& v, std::array<T, N>& out) {
        if (!v.IsSeq() || v.Size() != N) return Fail(key, v, Fmt("a list of {} items", static_cast<u64>(N)));
        for (usize i = 0; i < N; ++i) Read(key, v.At(i), out[i]);
    }
    template <typename T> void Read(std::string_view key, const doc::Value& v, std::optional<T>& out) {
        T value{};
        Read(key, v, value);
        out = std::move(value);
    }
    template <typename E> requires std::is_enum_v<E>
    void Read(std::string_view key, const doc::Value& v, E& out) {
        if (v.IsString()) {
            const auto& names = EnumNames<E>::values;
            for (usize i = 0; i < names.size(); ++i)
                if (names[i] == v.AsString()) { out = static_cast<E>(i); return; }
        }
        std::string expected = "one of";
        for (const auto name : EnumNames<E>::values) { expected += ' '; expected += name; }
        Fail(key, v, expected);
    }

    const doc::Value& m_map;
    const SourceLocation& m_source;
    std::string_view m_schemaId;
    Status m_status;
};

// ── Encoder: every non-optional field, optional ones only when present ───────
class Encoder {
public:
    doc::Value Take() { return std::move(m_map); }

    template <typename T> void operator()(std::string_view key, const T& field) {
        m_map.Set(std::string(key), Write(field));
    }
    template <typename T> void operator()(std::string_view key, const std::optional<T>& field) {
        if (field) m_map.Set(std::string(key), Write(*field));
    }

private:
    static doc::Value Write(f64 v) { return doc::Value{v}; }
    static doc::Value Write(i64 v) { return doc::Value{v}; }
    static doc::Value Write(bool v) { return doc::Value{v}; }
    static doc::Value Write(const std::string& v) { return doc::Value{v}; }
    static doc::Value Write(const SrgbColor& v) { return doc::Value{FormatColor(v)}; }
    static doc::Value Write(const BindTerm& v) {
        switch (v.kind) {
            case BindTerm::Kind::Number: return doc::Value{v.number};
            case BindTerm::Kind::Expression: return doc::Value{v.expression};
            case BindTerm::Kind::Keep: break;
        }
        return doc::Value{};
    }
    static doc::Value Write(const std::vector<std::string>& v) {
        doc::Value seq = doc::Value::MakeSeq();
        for (const auto& item : v) seq.Push(doc::Value{item});
        return seq;
    }
    template <typename T, usize N> static doc::Value Write(const std::array<T, N>& v) {
        doc::Value seq = doc::Value::MakeSeq();
        for (const auto& item : v) seq.Push(Write(item));
        return seq;
    }
    template <typename E> requires std::is_enum_v<E> static doc::Value Write(E v) {
        return doc::Value{EnumNames<E>::values[static_cast<usize>(v)]};
    }

    doc::Value m_map = doc::Value::MakeMap();
};

// ── Field lists ──────────────────────────────────────────────────────────────
template <typename T> struct Reflect;

#define ALICE_SCENE_REFLECT(Type, Key, Schema)                                     \
    template <> struct Reflect<Type> {                                             \
        static constexpr std::string_view key = Key;                               \
        static constexpr std::string_view schema = Schema;                         \
        template <typename V, typename S> static void Fields(V& v, S& s);          \
    };                                                                             \
    template <typename V, typename S> void Reflect<Type>::Fields(V& v, S& s)

ALICE_SCENE_REFLECT(Transform, "transform", "alice/component/transform/1") {
    v("position", s.position); v("rotation", s.rotation); v("scale", s.scale);
}
ALICE_SCENE_REFLECT(Mesh, "mesh", "alice/component/mesh/1") {
    v("asset", s.asset); v("fallback", s.fallback); v("materials", s.materials);
    v("castShadow", s.castShadow); v("receiveShadow", s.receiveShadow); v("visible", s.visible);
    v("lodBias", s.lodBias);
}
ALICE_SCENE_REFLECT(Camera, "camera", "alice/component/camera/1") {
    v("projection", s.projection); v("fieldOfView", s.fieldOfView);
    v("orthographicSize", s.orthographicSize); v("nearClip", s.nearClip); v("farClip", s.farClip);
    v("priority", s.priority); v("clearColor", s.clearColor); v("target", s.target);
}
ALICE_SCENE_REFLECT(Light, "light", "alice/component/light/1") {
    v("type", s.type); v("color", s.color); v("intensity", s.intensity); v("range", s.range);
    v("spotAngle", s.spotAngle); v("castShadow", s.castShadow); v("shadowBias", s.shadowBias);
}
ALICE_SCENE_REFLECT(Rigidbody, "rigidbody", "alice/component/rigidbody/1") {
    v("mass", s.mass); v("kinematic", s.kinematic); v("useGravity", s.useGravity);
    v("linearDamping", s.linearDamping); v("angularDamping", s.angularDamping);
    v("freezePosition", s.freezePosition); v("freezeRotation", s.freezeRotation);
    v("physicsMaterial", s.physicsMaterial);
}
ALICE_SCENE_REFLECT(Character2D, "character2d", "alice/component/character2d/1") {
    v("speed", s.speed); v("jumpSpeed", s.jumpSpeed); v("gravityScale", s.gravityScale);
}
ALICE_SCENE_REFLECT(Collider, "collider", "alice/component/collider/1") {
    v("shape", s.shape); v("size", s.size); v("radius", s.radius); v("height", s.height);
    v("asset", s.asset); v("center", s.center); v("isTrigger", s.isTrigger); v("layer", s.layer);
}
ALICE_SCENE_REFLECT(AudioSource, "audioSource", "alice/component/audioSource/1") {
    v("sound", s.sound); v("autoPlay", s.autoPlay); v("loop", s.loop); v("volume", s.volume);
    v("pitch", s.pitch); v("spatial", s.spatial); v("minDistance", s.minDistance);
    v("maxDistance", s.maxDistance);
}
ALICE_SCENE_REFLECT(Particles, "particles", "alice/component/particles/1") {
    v("effect", s.effect); v("playOnStart", s.playOnStart); v("loop", s.loop);
}
ALICE_SCENE_REFLECT(Animator, "animator", "alice/component/animator/1") {
    v("animation", s.animation); v("playbackSpeed", s.playbackSpeed); v("applyRootMotion", s.applyRootMotion);
}
ALICE_SCENE_REFLECT(Primitive, "primitive", "alice/component/primitive/1") {
    v("shape", s.shape); v("color", s.color);
}
ALICE_SCENE_REFLECT(Bind, "bind", "alice/component/bind/1") {
    v("position", s.position); v("rotation", s.rotation); v("scale", s.scale); v("target", s.target);
    v("visible", s.visible); v("color", s.color);
}
ALICE_SCENE_REFLECT(Text, "text", "alice/component/text/1") {
    v("text", s.text); v("anchor", s.anchor); v("offset", s.offset); v("size", s.size);
    v("align", s.align); v("color", s.color);
}
ALICE_SCENE_REFLECT(SceneEnvironment, "environment", "alice/scene/1") {
    v("skybox", s.skybox); v("ambientColor", s.ambientColor); v("ambientIntensity", s.ambientIntensity);
    v("gravity", s.gravity); v("fogEnabled", s.fogEnabled); v("fogColor", s.fogColor);
    v("fogDensity", s.fogDensity);
}
#undef ALICE_SCENE_REFLECT

template <typename T> Status Decode(const doc::Value& value, T& out, const SourceLocation& source) {
    Decoder decoder(value, source, Reflect<T>::schema);
    Reflect<T>::Fields(decoder, out);
    return decoder.Outcome();
}

template <typename T> doc::Value Encode(const T& value) {
    Encoder encoder;
    Reflect<T>::Fields(encoder, value);
    return encoder.Take();
}

template <typename T> ComponentDescriptor Describe() {
    ComponentDescriptor d;
    d.name = std::string(Reflect<T>::key);
    d.schemaId = std::string(Reflect<T>::schema);
    d.nativeType = typeid(T);
    d.size = sizeof(T);
    d.alignment = alignof(T);
    d.construct = [](void* dst) noexcept { new (dst) T(); };
    d.destroy = [](void* object) noexcept { static_cast<T*>(object)->~T(); };
    d.moveConstruct = [](void* dst, void* src) noexcept { new (dst) T(std::move(*static_cast<T*>(src))); };
    d.decode = [](const doc::Value& value, void* dst, const SourceLocation& source) -> Status {
        return Decode(value, *static_cast<T*>(dst), source);
    };
    d.encode = [](const void* object, const SourceLocation&) -> alice::Result<doc::Value> {
        return Encode(*static_cast<const T*>(object));
    };
    return d;
}

constexpr std::array<std::string_view, 13> kCoreNames{
    Reflect<Transform>::key, Reflect<Mesh>::key, Reflect<Camera>::key, Reflect<Light>::key,
    Reflect<Rigidbody>::key, Reflect<Character2D>::key, Reflect<Collider>::key,
    Reflect<AudioSource>::key, Reflect<Particles>::key, Reflect<Animator>::key,
    Reflect<Primitive>::key, Reflect<Bind>::key, Reflect<Text>::key};

} // namespace

std::span<const std::string_view> CoreComponentNames() noexcept { return kCoreNames; }

Status RegisterCoreComponents(ComponentRegistry& registry, const SourceLocation& source) {
    // Same order as kCoreNames; ComponentIds are still looked up by name, never assumed.
    for (ComponentDescriptor descriptor : {Describe<Transform>(), Describe<Mesh>(), Describe<Camera>(),
             Describe<Light>(), Describe<Rigidbody>(), Describe<Character2D>(), Describe<Collider>(),
             Describe<AudioSource>(), Describe<Particles>(), Describe<Animator>(), Describe<Primitive>(),
             Describe<Bind>(), Describe<Text>()}) {
        auto registered = registry.Register(std::move(descriptor), source);
        if (!registered) return registered.Error();
    }
    return Status::Ok();
}

Result<std::shared_ptr<const ComponentRegistry>> CreateCoreComponentRegistry(
    std::shared_ptr<const schema::Registry> schemas) {
    auto registry = std::make_shared<ComponentRegistry>();
    ALICE_TRY(RegisterCoreComponents(*registry));
    ALICE_TRY(registry->Freeze(std::move(schemas)));
    return std::shared_ptr<const ComponentRegistry>(std::move(registry));
}

Status DecodeSceneEnvironment(const doc::Value& value, SceneEnvironment& out, const SourceLocation& source) {
    // Callers outside the loader often pass no location; the key still tells a repairer where to look.
    SourceLocation located = source;
    if (located.path.empty()) located.path = std::string(Reflect<SceneEnvironment>::key);
    SceneEnvironment decoded;
    ALICE_TRY(Decode(value, decoded, located));
    out = std::move(decoded);
    return Status::Ok();
}

doc::Value EncodeSceneEnvironment(const SceneEnvironment& environment) { return Encode(environment); }

} // namespace alice::runtime::scene
