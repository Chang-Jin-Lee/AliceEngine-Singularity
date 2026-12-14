// SPDX-License-Identifier: MIT
// Native mirrors of the core component schemas, so systems iterate plain structs instead of
// re-reading doc::Value each frame. Engine/Schema/CoreSchemas.cpp stays the single source of truth:
// a test fails when a schema component has no binding here or a default drifts from the schema.
#pragma once

#include "Runtime/ComponentRegistry.h"

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace alice::runtime::scene {

// f64 keeps document numbers exact through decode/encode; renderers narrow when they pack frames.
using Vector2 = std::array<f64, 2>;
using Vector3 = std::array<f64, 3>;

// Authored sRGB RGBA in 0..1, quantized to bytes like the hex text it came from.
// Renderers linearize RGB (alpha stays linear); see Docs/ARCHITECTURE.md render contract.
struct SrgbColor {
    std::array<f32, 4> rgba{1, 1, 1, 1};
    static constexpr SrgbColor Bytes(u8 r, u8 g, u8 b, u8 a = 255) {
        return {{r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f}};
    }
    bool operator==(const SrgbColor&) const = default;
};

// ── Core components (field order = schema order, defaults = schema defaults) ──

struct Transform {               // alice/component/transform/1
    Vector3 position{0, 0, 0};
    Vector3 rotation{0, 0, 0};   // Euler degrees [pitch(X), yaw(Y), roll(Z)].
    Vector3 scale{1, 1, 1};
};

struct Mesh {                    // alice/component/mesh/1
    std::string asset;           // Logical name or content-relative path; resolved by asset layers.
    std::optional<std::string> fallback;
    std::optional<std::vector<std::string>> materials;
    bool castShadow = true;
    bool receiveShadow = true;
    bool visible = true;
    f64 lodBias = 1.0;
};

enum class CameraProjection : u8 { Perspective, Orthographic };
struct Camera {                  // alice/component/camera/1
    CameraProjection projection = CameraProjection::Perspective;
    f64 fieldOfView = 60.0;
    f64 orthographicSize = 5.0;
    f64 nearClip = 0.1;
    f64 farClip = 1000.0;
    i64 priority = 0;
    std::optional<SrgbColor> clearColor;
    std::optional<Vector3> target;
};

enum class LightKind : u8 { Directional, Point, Spot };
struct Light {                   // alice/component/light/1
    LightKind type = LightKind::Directional;
    SrgbColor color{};
    f64 intensity = 1.0;
    f64 range = 10.0;
    f64 spotAngle = 45.0;
    bool castShadow = false;
    f64 shadowBias = 0.005;
};

struct Rigidbody {               // alice/component/rigidbody/1
    f64 mass = 1.0;
    bool kinematic = false;
    bool useGravity = true;
    f64 linearDamping = 0.0;
    f64 angularDamping = 0.05;
    std::optional<std::array<bool, 3>> freezePosition;
    std::optional<std::array<bool, 3>> freezeRotation;
    std::optional<std::string> physicsMaterial;
};

struct Character2D {             // alice/component/character2d/1
    f64 speed = 4.0;
    f64 jumpSpeed = 7.0;
    f64 gravityScale = 1.0;
};

enum class ColliderShape : u8 { Box, Sphere, Capsule, Mesh };
struct Collider {                // alice/component/collider/1
    ColliderShape shape = ColliderShape::Box;
    Vector3 size{1, 1, 1};
    f64 radius = 0.5;
    f64 height = 2.0;
    std::optional<std::string> asset;
    Vector3 center{0, 0, 0};
    bool isTrigger = false;
    std::string layer = "default";
};

struct AudioSource {             // alice/component/audioSource/1
    std::string sound;
    bool autoPlay = false;
    bool loop = false;
    f64 volume = 1.0;
    f64 pitch = 1.0;
    bool spatial = true;
    f64 minDistance = 1.0;
    f64 maxDistance = 50.0;
};

struct Particles {               // alice/component/particles/1
    std::string effect;
    bool playOnStart = true;
    bool loop = false;
};

struct Animator {                // alice/component/animator/1
    std::string animation;
    f64 playbackSpeed = 1.0;
    bool applyRootMotion = false;
};

enum class PrimitiveShape : u8 { Cube, Sphere, Cylinder, Plane, Cone };
struct Primitive {               // alice/component/primitive/1
    PrimitiveShape shape = PrimitiveShape::Cube;
    SrgbColor color{};
};

// Expressions stay source text: compiled ASTs hold pointers and would break the document round trip.
// Evaluation belongs to the rule/bind evaluator, not to the loader.
struct BindTerm {
    enum class Kind : u8 { Keep, Number, Expression };   // Keep (null) leaves the transform value.
    Kind kind = Kind::Keep;
    f64 number = 0;
    std::string expression;
    bool operator==(const BindTerm&) const = default;
};
using BindVector = std::array<BindTerm, 3>;
struct Bind {                    // alice/component/bind/1
    std::optional<BindVector> position;
    std::optional<BindVector> rotation;
    std::optional<BindVector> scale;
    std::optional<BindVector> target;
    std::optional<std::string> visible;
    std::optional<std::string> color;
};

enum class TextAnchor : u8 { TopLeft, Top, TopRight, Left, Center, Right, BottomLeft, Bottom, BottomRight };
enum class TextAlign : u8 { Left, Center, Right };
struct Text {                    // alice/component/text/1
    std::string text;            // Template source; "{expr}" parts are evaluated by the HUD layer.
    TextAnchor anchor = TextAnchor::TopLeft;
    std::optional<Vector2> offset;
    f64 size = 40.0;
    TextAlign align = TextAlign::Left;
    SrgbColor color{};
};

// alice/scene/1 `environment`: not a component (one per scene), but shares the codec rules.
struct SceneEnvironment {
    std::optional<std::string> skybox;
    SrgbColor ambientColor = SrgbColor::Bytes(0x20, 0x20, 0x28);
    f64 ambientIntensity = 1.0;
    Vector3 gravity{0, -9.81, 0};
    bool fogEnabled = false;
    SrgbColor fogColor = SrgbColor::Bytes(0x80, 0x90, 0xa0);
    f64 fogDensity = 0.02;
};

// ── Registration ─────────────────────────────────────────────────────────────

// Actor component keys bound by RegisterCoreComponents, transform first, then schema order.
std::span<const std::string_view> CoreComponentNames() noexcept;

// Registers every core binding. Register is per entry, so after a failure the (unfrozen) registry
// may hold a prefix of the bindings; discard it rather than freezing it.
Status RegisterCoreComponents(ComponentRegistry& registry, const SourceLocation& source = {});

// Convenience: new registry with all core bindings, frozen against `schemas`.
Result<std::shared_ptr<const ComponentRegistry>> CreateCoreComponentRegistry(
    std::shared_ptr<const schema::Registry> schemas);

// Environment uses the same field rules as component codecs; the document must already be validated.
Status DecodeSceneEnvironment(const doc::Value& value, SceneEnvironment& out, const SourceLocation& source = {});
doc::Value EncodeSceneEnvironment(const SceneEnvironment& environment);

} // namespace alice::runtime::scene
