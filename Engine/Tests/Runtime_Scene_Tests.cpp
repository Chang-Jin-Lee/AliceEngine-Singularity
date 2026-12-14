// SPDX-License-Identifier: MIT
// SID-03: alice/scene/1 → World. These tests pin the contracts a renderer, rule runtime and the
// repairing AI rely on: every schema component binds, defaults match the schema, hierarchy composes
// in the documented order, failures stay local and located, and preload happens before scene entry.
#include "TestFramework.h"

#include "Doc/Document.h"
#include "Doc/JsonParser.h"
#include "Doc/Writer.h"
#include "Foundation/FileSystem.h"
#include "Foundation/Log.h"
#include "Runtime/Scene/Components.h"
#include "Runtime/Scene/SceneLoader.h"
#include "Schema/Registry.h"
#include "Schema/Validator.h"

#include <algorithm>
#include <cmath>
#include <set>

using namespace alice;
using namespace alice::runtime;
using namespace alice::runtime::scene;
using doc::Value;

namespace {

struct Env {
    std::shared_ptr<schema::Registry> schemas = std::make_shared<schema::Registry>();
    std::shared_ptr<const ComponentRegistry> components;
    Env() {
        schema::RegisterCoreSchemas(*schemas);
        auto created = CreateCoreComponentRegistry(schemas);
        ALICE_ASSERT(created.IsOk(), "core component registry must freeze");
        components = created.Value();
    }
    SceneLoadOptions Options() const {
        SceneLoadOptions options;
        options.schemas = schemas;
        options.contentRoot = fs::Join(ALICE_REPO_DIR, "Samples/FirstLight");
        return options;
    }
};

doc::Document Parse(std::string_view text, const char* name = "test.scene.yaml") {
    doc::Document document;
    DiagnosticBag parse;
    const bool ok = doc::ParseDocument(text, doc::Syntax::Yaml, name, document, parse);
    ALICE_ASSERT(ok, "test YAML must parse");
    return document;
}

u32 LineOf(std::string_view text, std::string_view needle) {
    const usize at = text.find(needle);
    ALICE_ASSERT(at != std::string_view::npos, "needle must exist in the fixture");
    return static_cast<u32>(std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(at), '\n') + 1);
}

template <typename T> const T* Get(const Scene& scene, const WorldReadView& view, std::string_view actor,
                                   std::string_view component) {
    const SceneActor* found = scene.FindActor(actor);
    if (!found) return nullptr;
    auto id = scene.Components()->Find(component);
    if (!id) return nullptr;
    auto value = view.Get<T>(found->entity, id.Value());
    return value ? value.Value() : nullptr;
}

const Diagnostic* FindDiag(const DiagnosticBag& bag, std::string_view code, std::string_view path = {}) {
    for (const Diagnostic& d : bag.Items())
        if (d.code == code && (path.empty() || d.path == path)) return &d;
    return nullptr;
}

std::string Codes(const DiagnosticBag& bag) {
    std::string out;
    for (const Diagnostic& d : bag.Items()) out += "\n  " + d.ToLine();
    return out;
}

bool Near(f32 a, f32 b) { return std::fabs(a - b) < 1e-4f; }

class CaptureSink : public ILogSink {
public:
    void Write(const LogRecord& record) override { records.push_back(record); }
    usize Count(std::string_view event) const {
        return static_cast<usize>(std::count_if(records.begin(), records.end(),
            [&](const LogRecord& r) { return r.event == event; }));
    }
    const LogRecord* Find(std::string_view event, std::string_view field, std::string_view value) const {
        for (const LogRecord& r : records) {
            if (r.event != event) continue;
            for (const LogField& f : r.fields)
                if (f.name == field && f.ValueToText() == value) return &r;
        }
        return nullptr;
    }
    std::vector<LogRecord> records;
};

struct LogCapture {
    std::shared_ptr<CaptureSink> sink = std::make_shared<CaptureSink>();
    LogCapture() { Log::RemoveAllSinks(); Log::AddSink(sink); Log::SetLevel(LogLevel::Trace); }
    ~LogCapture() { Log::RemoveAllSinks(); Log::SetLevel(LogLevel::Error); }
};

} // namespace

// The backlog said "9 known components"; the schema now has 13 (transform + 12 under components).
// Following the schema: this fails the moment Chrono adds a component without a native binding.
ALICE_TEST(RuntimeScene, CoreBindingsCoverEverySchemaComponent) {
    Env env;
    const auto actor = env.schemas->Find("alice/actor/1");
    ALICE_REQUIRE(actor != nullptr);
    const schema::Field* components = actor->FindField("components");
    ALICE_REQUIRE(components && components->type);
    std::set<std::string> expected{"transform"};
    for (const schema::Field& field : components->type->fields) expected.insert(field.name);

    std::set<std::string> bound;
    for (const std::string_view name : CoreComponentNames()) bound.insert(std::string(name));
    ALICE_CHECK(bound == expected);
    ALICE_CHECK_EQ(static_cast<u64>(bound.size()), static_cast<u64>(13));

    for (const std::string_view name : CoreComponentNames()) {
        auto id = env.components->Find(name);
        ALICE_REQUIRE(id.IsOk());
        const std::string schemaId = env.components->Describe(id.Value()).Value()->schemaId;
        const schema::Field* field = name == "transform" ? actor->FindField("transform")
                                                         : components->type->FindField(name);
        ALICE_REQUIRE(field && field->type);
        ALICE_CHECK_STR(schemaId, field->type->refId);
    }
}

// Native initializers are the decode defaults; the schema's .Default() is what `alice` documents.
ALICE_TEST(RuntimeScene, CodecDefaultsMatchSchemaDefaults) {
    Env env;
    auto world = World::Create(env.components);
    ALICE_REQUIRE(world.IsOk());
    auto entity = world.Value()->CreateEntity();
    ALICE_REQUIRE(entity.IsOk());

    auto required = [](std::string_view name) {
        Value v = Value::MakeMap();
        if (name == "mesh") v.Set("asset", Value{"meshes/a.glb"});
        if (name == "light") v.Set("type", Value{"point"});
        if (name == "collider") v.Set("shape", Value{"sphere"});
        if (name == "audioSource") v.Set("sound", Value{"sounds/a.sound.yaml"});
        if (name == "particles") v.Set("effect", Value{"effects/a.effect.yaml"});
        if (name == "animator") v.Set("animation", Value{"animations/a.animation.yaml"});
        if (name == "primitive") v.Set("shape", Value{"cone"});
        if (name == "text") v.Set("text", Value{"hi"});
        return v;
    };
    for (const std::string_view name : CoreComponentNames()) {
        const auto id = env.components->Find(name).Value();
        const Value minimal = required(name);
        const Status set = world.Value()->SetComponent(entity.Value(), id, minimal);
        ALICE_REQUIRE_MSG(set.IsOk(), std::string(name) + ": " + (set ? "" : set.Error().ToLine()));
        auto encoded = world.Value()->EncodeComponent(entity.Value(), id);
        ALICE_REQUIRE(encoded.IsOk());
        const auto schema = env.schemas->Find(env.components->Describe(id).Value()->schemaId);
        const Value expected = schema::ApplyDefaults(minimal, *schema, *env.schemas);
        ALICE_CHECK_MSG(encoded.Value().DeepEquals(expected),
            std::string(name) + "\n  native: " + doc::ToJson(encoded.Value()) + "\n  schema: " + doc::ToJson(expected));
    }

    const auto environmentField = env.schemas->Find("alice/scene/1")->FindField("environment");
    ALICE_REQUIRE(environmentField && environmentField->type);
    SceneEnvironment environment;
    ALICE_REQUIRE(DecodeSceneEnvironment(Value::MakeMap(), environment).IsOk());
    const Value expected = schema::ApplyDefaults(Value::MakeMap(), *environmentField->type, *env.schemas);
    ALICE_CHECK_MSG(EncodeSceneEnvironment(environment).DeepEquals(expected),
        "environment\n  native: " + doc::ToJson(EncodeSceneEnvironment(environment)) + "\n  schema: " + doc::ToJson(expected));

    // Decoding without a location still names the field under `environment`, and leaves `out` untouched.
    Value bad = Value::MakeMap();
    bad.Set("fogDensity", Value{"thick"});
    SceneEnvironment untouched;
    untouched.fogDensity = 0.5;
    const Status failed = DecodeSceneEnvironment(bad, untouched);
    ALICE_REQUIRE(failed.IsErr());
    ALICE_CHECK_STR(failed.Error().code, "runtime.codec.invalid_value");
    ALICE_CHECK_STR(failed.Error().path, "environment.fogDensity");
    ALICE_CHECK(!failed.Error().hint.empty());
    ALICE_CHECK(untouched.fogDensity == 0.5);
}

namespace {
constexpr std::string_view kEverything = R"(schema: alice/scene/1
name: Everything
actors:
  - name: All
    transform: { position: [1.5, 2.5, 3.5], rotation: [10.0, 20.0, 30.0], scale: [2.0, 2.0, 2.0] }
    components:
      mesh:
        asset: meshes/a.glb
        fallback: Box
        materials: [materials/a.material.yaml, materials/b.material.yaml]
        castShadow: false
        receiveShadow: false
        visible: false
        lodBias: 2.5
      camera:
        projection: orthographic
        fieldOfView: 45.0
        orthographicSize: 8.0
        nearClip: 0.5
        farClip: 250.0
        priority: 3
        clearColor: "#102030"
        target: [0.0, 1.0, 0.0]
      light: { type: spot, color: "#ff8800", intensity: 2.5, range: 20.0, spotAngle: 30.0, castShadow: true, shadowBias: 0.01 }
      rigidbody: { mass: 3.5, kinematic: true, useGravity: false, linearDamping: 0.25, angularDamping: 0.5, freezePosition: [true, false, true], freezeRotation: [false, true, false], physicsMaterial: physics/ice.physics.yaml }
      character2d: { speed: 5.5, jumpSpeed: 8.5, gravityScale: 2.0 }
      collider: { shape: capsule, size: [2.0, 3.0, 4.0], radius: 0.25, height: 1.5, asset: meshes/c.glb, center: [0.0, 0.5, 0.0], isTrigger: true, layer: trigger }
      audioSource: { sound: sounds/a.sound.yaml, autoPlay: true, loop: true, volume: 0.5, pitch: 1.5, spatial: false, minDistance: 2.0, maxDistance: 40.0 }
      particles: { effect: effects/a.effect.yaml, playOnStart: false, loop: true }
      animator: { animation: animations/a.animation.yaml, playbackSpeed: 0.5, applyRootMotion: true }
      primitive: { shape: cylinder, color: "#11223344" }
      bind:
        position: [x, 0.0, "y + 1"]
        rotation: [0.0, "time.now * 90", 0.0]
        scale: [1.0, 1.0, 1.0]
        target: [0.0, 0.0, 1.0]
        visible: state == 1
        color: 'math.select(danger, "#ff0000", "#ffffff")'
      text: { text: "score {score}", anchor: bottomRight, offset: [10.0, 20.0], size: 32.0, align: right, color: "#ffffffcc" }
)";
}

// Every core component loads from a scene, and encode(decode(x)) keeps every authored field.
ALICE_TEST(RuntimeScene, EveryComponentTypeLoadsAndRoundTrips) {
    Env env;
    const doc::Document document = Parse(kEverything);
    DiagnosticBag diagnostics;
    auto loaded = LoadScene(document, env.components, diagnostics, env.Options());
    ALICE_REQUIRE_MSG(loaded.IsOk(), Codes(diagnostics));
    ALICE_CHECK_MSG(diagnostics.Empty(), Codes(diagnostics));
    Scene& scene = *loaded.Value();
    const SceneActor* all = scene.FindActor("All");
    ALICE_REQUIRE(all != nullptr);

    const Value& authored = document.root["actors"].At(0);
    for (const std::string_view name : CoreComponentNames()) {
        const auto id = env.components->Find(name).Value();
        auto encoded = scene.GetWorld().EncodeComponent(all->entity, id);
        ALICE_REQUIRE_MSG(encoded.IsOk(), std::string(name) + " did not load");
        const Value& source = name == "transform" ? authored["transform"] : authored["components"][name];
        const auto schema = env.schemas->Find(env.components->Describe(id).Value()->schemaId);
        const Value expected = schema::ApplyDefaults(source, *schema, *env.schemas);
        ALICE_CHECK_MSG(encoded.Value().DeepEquals(expected),
            std::string(name) + "\n  native: " + doc::ToJson(encoded.Value()) + "\n  source: " + doc::ToJson(expected));
    }

    auto view = scene.GetWorld().AcquireRead();
    ALICE_REQUIRE(view.IsOk());
    const auto* camera = Get<Camera>(scene, view.Value(), "All", "camera");
    ALICE_REQUIRE(camera != nullptr);
    ALICE_CHECK(camera->projection == CameraProjection::Orthographic);
    ALICE_CHECK_EQ(camera->priority, static_cast<i64>(3));
    ALICE_CHECK(camera->clearColor && *camera->clearColor == SrgbColor::Bytes(0x10, 0x20, 0x30));
    const auto* bind = Get<Bind>(scene, view.Value(), "All", "bind");
    ALICE_REQUIRE(bind != nullptr && bind->position.has_value());
    ALICE_CHECK((*bind->position)[0].kind == BindTerm::Kind::Expression);
    ALICE_CHECK_STR((*bind->position)[0].expression, "x");
    ALICE_CHECK((*bind->position)[1].kind == BindTerm::Kind::Number);
    const auto* primitive = Get<Primitive>(scene, view.Value(), "All", "primitive");
    ALICE_REQUIRE(primitive != nullptr);
    ALICE_CHECK(primitive->shape == PrimitiveShape::Cylinder);
    ALICE_CHECK(primitive->color == SrgbColor::Bytes(0x11, 0x22, 0x33, 0x44));
}

ALICE_TEST(RuntimeScene, FirstLightSampleLoads) {
    Env env;
    SceneLoadOptions options;
    options.schemas = env.schemas;   // contentRoot left empty: found through Samples/FirstLight/project.yaml.
    DiagnosticBag diagnostics;
    auto loaded = LoadSceneFile(fs::Join(ALICE_REPO_DIR, "Samples/FirstLight/scenes/main.scene.yaml"),
                                env.components, diagnostics, options);
    ALICE_REQUIRE_MSG(loaded.IsOk(), Codes(diagnostics));
    ALICE_CHECK_MSG(diagnostics.Empty(), Codes(diagnostics));
    const Scene& scene = *loaded.Value();
    ALICE_CHECK_STR(scene.Name(), "MainLevel");

    std::vector<std::string> names;
    for (const SceneActor& actor : scene.Actors()) names.push_back(actor.name);
    ALICE_CHECK(names == (std::vector<std::string>{"Sun", "Ground", "Player", "MainCamera"}));

    ALICE_REQUIRE(scene.Preloads().size() == 3);
    for (const PreloadEntry& entry : scene.Preloads()) ALICE_CHECK_MSG(entry.loaded, entry.asset);
    ALICE_REQUIRE(scene.PreloadCache() != nullptr);
    ALICE_CHECK_EQ(static_cast<u64>(scene.PreloadCache()->DocumentCount()), static_cast<u64>(3));
    const doc::Document* steel = scene.PreloadCache()->Find("materials/steel.material.yaml");
    ALICE_REQUIRE(steel != nullptr);
    ALICE_CHECK_STR(steel->SchemaId(), "alice/material/1");

    const SceneEnvironment& environment = scene.Environment();
    ALICE_CHECK(environment.fogEnabled);
    ALICE_CHECK(environment.fogColor == SrgbColor::Bytes(0x7d, 0x8f, 0xa6));
    ALICE_CHECK(environment.ambientIntensity == 0.8);

    auto view = scene.GetWorld().AcquireRead();
    ALICE_REQUIRE(view.IsOk());
    const auto* sun = Get<Light>(scene, view.Value(), "Sun", "light");
    ALICE_REQUIRE(sun != nullptr);
    ALICE_CHECK(sun->type == LightKind::Directional);
    ALICE_CHECK(sun->intensity == 3.2);
    ALICE_CHECK(sun->castShadow);
    const auto* ground = Get<Rigidbody>(scene, view.Value(), "Ground", "rigidbody");
    ALICE_REQUIRE(ground != nullptr);
    ALICE_CHECK(ground->kinematic && !ground->useGravity);
    const auto* collider = Get<Collider>(scene, view.Value(), "Player", "collider");
    ALICE_REQUIRE(collider != nullptr);
    ALICE_CHECK(collider->shape == ColliderShape::Capsule);
    ALICE_CHECK(collider->center == (Vector3{0, 0.9, 0}));
    ALICE_CHECK(Get<Animator>(scene, view.Value(), "Player", "animator") != nullptr);
    ALICE_CHECK(Get<AudioSource>(scene, view.Value(), "Player", "audioSource") != nullptr);
    const auto* player = scene.FindActor("Player");
    ALICE_REQUIRE(player != nullptr);
    ALICE_CHECK(player->tags == (std::vector<std::string>{"player", "damageable"}));
    ALICE_CHECK(player->behaviors == (std::vector<std::string>{"behaviors/player_move.behavior.yaml"}));
    const auto* camera = Get<Camera>(scene, view.Value(), "MainCamera", "camera");
    ALICE_REQUIRE(camera != nullptr);
    ALICE_CHECK_EQ(camera->priority, static_cast<i64>(10));
    ALICE_CHECK(camera->farClip == 500.0);
    const auto* cameraTransform = Get<Transform>(scene, view.Value(), "MainCamera", "transform");
    ALICE_REQUIRE(cameraTransform != nullptr);
    ALICE_CHECK(cameraTransform->position == (Vector3{0, 3, -7}));
    // Actors without a transform key still get the implicit one.
    ALICE_CHECK(Get<Transform>(scene, view.Value(), "Sun", "transform") != nullptr);
}

namespace {
constexpr std::string_view kTree = R"(schema: alice/scene/1
name: Tree
actors:
  - name: Root
    transform: { position: [10.0, 0.0, 0.0], rotation: [0.0, 90.0, 0.0], scale: [2.0, 2.0, 2.0] }
    children:
      - name: Arm
        transform: { position: [1.0, 0.0, 0.0] }
        children:
          - name: Hand
            active: false
            transform: { position: [0.0, 0.0, 1.0] }
            children:
              - name: Finger
      - name: Leg
  - name: Tilted
    transform: { rotation: [90.0, 90.0, 0.0] }
)";
}

ALICE_TEST(RuntimeScene, ChildrenBecomeTransformHierarchy) {
    Env env;
    DiagnosticBag diagnostics;
    auto loaded = LoadScene(Parse(kTree), env.components, diagnostics, env.Options());
    ALICE_REQUIRE_MSG(loaded.IsOk(), Codes(diagnostics));
    ALICE_CHECK_MSG(diagnostics.Empty(), Codes(diagnostics));
    const Scene& scene = *loaded.Value();

    // Depth-first document order, parents first.
    std::vector<std::string> names;
    for (const SceneActor& actor : scene.Actors()) names.push_back(actor.name);
    ALICE_CHECK(names == (std::vector<std::string>{"Root", "Arm", "Hand", "Finger", "Leg", "Tilted"}));
    const auto actors = scene.Actors();
    ALICE_CHECK(actors[0].parent == kNoParent);
    ALICE_CHECK(actors[0].children == (std::vector<usize>{1, 4}));
    ALICE_CHECK(actors[1].parent == 0 && actors[1].children == (std::vector<usize>{2}));
    ALICE_CHECK(actors[3].parent == 2 && actors[4].parent == 0 && actors[5].parent == kNoParent);

    ALICE_CHECK(scene.IsActiveInHierarchy(actors[1].entity));
    ALICE_CHECK(!scene.IsActiveInHierarchy(actors[2].entity));
    ALICE_CHECK(!scene.IsActiveInHierarchy(actors[3].entity));   // Inherits the inactive ancestor.
    ALICE_CHECK(scene.IsActiveInHierarchy(actors[4].entity));

    auto view = scene.GetWorld().AcquireRead();
    ALICE_REQUIRE(view.IsOk());
    auto origin = [&](usize index) {
        auto m = scene.WorldFromLocal(view.Value(), actors[index].entity);
        ALICE_ASSERT(m.IsOk(), "world matrix must compose");
        return std::array<f32, 3>{m.Value()[12], m.Value()[13], m.Value()[14]};
    };
    // Root: T(10,0,0) * Ry(90) * S(2). Positive yaw turns +X toward -Z (left-handed, +Y up).
    auto arm = origin(1);      // (1,0,0) → scaled (2,0,0) → yawed (0,0,-2) → (10,0,-2)
    ALICE_CHECK(Near(arm[0], 10) && Near(arm[1], 0) && Near(arm[2], -2));
    auto hand = origin(2);     // (1,0,1) in Root space → scaled (2,0,2) → yawed (2,0,-2) → (12,0,-2)
    ALICE_CHECK(Near(hand[0], 12) && Near(hand[1], 0) && Near(hand[2], -2));
    auto finger = origin(3);   // No transform key: identity local, so it sits on Hand.
    ALICE_CHECK(Near(finger[0], 12) && Near(finger[1], 0) && Near(finger[2], -2));
    auto leg = origin(4);
    ALICE_CHECK(Near(leg[0], 10) && Near(leg[1], 0) && Near(leg[2], 0));

    // Non-commutative Euler order: R = Ry(yaw) * Rx(pitch) * Rz(roll). Pitch 90 then yaw 90 sends
    // local +Z to -Y; the opposite order would send it to +X.
    auto tilted = scene.WorldFromLocal(view.Value(), actors[5].entity);
    ALICE_REQUIRE(tilted.IsOk());
    const Matrix4& m = tilted.Value();
    ALICE_CHECK_MSG(Near(m[8], 0) && Near(m[9], -1) && Near(m[10], 0),
        Fmt("local +Z went to ({}, {}, {})", m[8], m[9], m[10]));
    ALICE_CHECK_MSG(Near(m[0], 0) && Near(m[1], 0) && Near(m[2], -1),
        Fmt("local +X went to ({}, {}, {})", m[0], m[1], m[2]));
}

// A query that breaks mid-chain must say which actor broke it, not just which entity slot.
ALICE_TEST(RuntimeScene, WorldFromLocalFailurePointsAtTheActor) {
    Env env;
    DiagnosticBag diagnostics;
    auto loaded = LoadScene(Parse(kTree), env.components, diagnostics, env.Options());
    ALICE_REQUIRE_MSG(loaded.IsOk(), Codes(diagnostics));
    Scene& scene = *loaded.Value();
    const SceneActor* arm = scene.FindActor("Arm");
    const SceneActor* hand = scene.FindActor("Hand");
    ALICE_REQUIRE(arm != nullptr && hand != nullptr);
    ALICE_REQUIRE(scene.GetWorld().RemoveComponent(arm->entity, scene.Components()->Find("transform").Value()).IsOk());

    auto view = scene.GetWorld().AcquireRead();
    ALICE_REQUIRE(view.IsOk());
    auto broken = scene.WorldFromLocal(view.Value(), hand->entity);   // Hand → Arm (no transform) → Root.
    ALICE_REQUIRE(broken.IsErr());
    const Diagnostic& d = broken.Error();
    ALICE_CHECK_STR(d.code, "runtime.component.missing");
    ALICE_CHECK(!d.hint.empty());
    ALICE_CHECK_STR(d.file, "test.scene.yaml");
    ALICE_CHECK_EQ(d.mark.line, LineOf(kTree, "name: Arm"));
    ALICE_CHECK_MSG(d.message.find("'Arm'") != std::string::npos, d.message);
}

namespace {
// N0 → N1 → … as a single chain, one actor per line, each 1 m above its parent. JSON because the
// YAML parser's nesting limit stops far below the loader's hierarchy limit.
std::string DeepChain(usize levels) {
    std::string text = "{\"schema\": \"alice/scene/1\", \"name\": \"Deep\", \"actors\": [";
    for (usize i = 0; i < levels; ++i) {
        text += "\n{\"name\": \"N" + std::to_string(i) + "\", \"transform\": {\"position\": [0, 1, 0]}";
        if (i + 1 < levels) text += ", \"children\": [";
    }
    for (usize i = 0; i < levels; ++i) text += i + 1 < levels ? "}]" : "}";
    return text + "]}\n";
}
}

// Depth is content-controlled: past the limit the subtree is skipped once, located and hinted,
// and everything above it still loads and composes.
ALICE_TEST(RuntimeScene, TooDeepHierarchyIsCutAndExplained) {
    Env env;
    LogCapture logs;
    constexpr usize kExtra = 4;
    doc::Document document;
    document.path = "deep.scene.json";
    document.syntax = doc::Syntax::Json;
    document.text = DeepChain(kMaxSceneHierarchyDepth + kExtra);
    DiagnosticBag parse;
    doc::JsonParseOptions json;
    json.maxDepth = 4096;
    ALICE_REQUIRE_MSG(doc::ParseJson(document.text, document.root, parse, json), Codes(parse));

    DiagnosticBag diagnostics;
    auto loaded = LoadScene(document, env.components, diagnostics, env.Options());
    ALICE_REQUIRE_MSG(loaded.IsOk(), Codes(diagnostics));
    const Scene& scene = *loaded.Value();
    ALICE_CHECK_EQ(static_cast<u64>(scene.Actors().size()), static_cast<u64>(kMaxSceneHierarchyDepth));
    ALICE_CHECK(scene.FindActor(Fmt("N{}", static_cast<u64>(kMaxSceneHierarchyDepth))) == nullptr);

    ALICE_CHECK_EQ(static_cast<u64>(diagnostics.Size()), static_cast<u64>(1));   // Once, not per descendant.
    const Diagnostic* deep = FindDiag(diagnostics, "runtime.scene.hierarchy_too_deep");
    ALICE_REQUIRE_MSG(deep != nullptr, Codes(diagnostics));
    ALICE_CHECK(deep->severity == Severity::Error);
    ALICE_CHECK_STR(deep->file, "deep.scene.json");
    ALICE_CHECK_EQ(deep->mark.line, LineOf(document.text, Fmt("\"N{}\"", static_cast<u64>(kMaxSceneHierarchyDepth))));
    ALICE_CHECK(deep->hint.find("flatten") != std::string::npos);
    const LogRecord* skipped = logs.sink->Find("runtime.scene.actor_skipped", "code", "runtime.scene.hierarchy_too_deep");
    ALICE_REQUIRE(skipped != nullptr);
    bool numericDepth = false;
    for (const LogField& f : skipped->fields)
        if (f.name == "depth" && f.ValueToText() == Fmt("{}", static_cast<u64>(kMaxSceneHierarchyDepth + 1)))
            numericDepth = true;
    ALICE_CHECK(numericDepth);

    // The deepest loaded actor still composes through every ancestor.
    const SceneActor& last = scene.Actors().back();
    auto view = scene.GetWorld().AcquireRead();
    ALICE_REQUIRE(view.IsOk());
    auto m = scene.WorldFromLocal(view.Value(), last.entity);
    ALICE_REQUIRE(m.IsOk());
    ALICE_CHECK_MSG(Near(m.Value()[13], static_cast<f32>(kMaxSceneHierarchyDepth)), Fmt("y = {}", m.Value()[13]));
}

namespace {
constexpr std::string_view kBroken = R"(schema: alice/scene/1
name: Broken
preload:
  - materials/steel.material.yaml
  - sounds/missing.sound.yaml
actors:
  - name: Healthy
    components:
      light: { type: point }
  - name: HalfBroken
    components:
      mesh: { castShadow: false }
      light: { type: directional }
  - name: Typo
    components:
      meshh: { asset: meshes/a.glb }
      collider: { shape: box }
  - name: BadTransform
    transform: { position: 0 }
    children:
      - name: Child
        transform: { position: [0.0, 2.0, 0.0] }
  - name: Healthy
)";
}

// One broken component, actor field or preload entry must not take the rest of the scene with it.
ALICE_TEST(RuntimeScene, PartialFailureKeepsTheRestAndExplainsEveryProblem) {
    Env env;
    LogCapture logs;
    DiagnosticBag diagnostics;
    auto loaded = LoadScene(Parse(kBroken, "broken.scene.yaml"), env.components, diagnostics, env.Options());
    ALICE_REQUIRE_MSG(loaded.IsOk(), Codes(diagnostics));
    const Scene& scene = *loaded.Value();
    ALICE_CHECK_EQ(static_cast<u64>(scene.Actors().size()), static_cast<u64>(6));

    auto view = scene.GetWorld().AcquireRead();
    ALICE_REQUIRE(view.IsOk());
    ALICE_CHECK(Get<Light>(scene, view.Value(), "Healthy", "light") != nullptr);
    ALICE_CHECK(Get<Mesh>(scene, view.Value(), "HalfBroken", "mesh") == nullptr);
    ALICE_CHECK(Get<Light>(scene, view.Value(), "HalfBroken", "light") != nullptr);
    ALICE_CHECK(Get<Collider>(scene, view.Value(), "Typo", "collider") != nullptr);
    const auto* defaulted = Get<Transform>(scene, view.Value(), "BadTransform", "transform");
    ALICE_REQUIRE(defaulted != nullptr);
    ALICE_CHECK(defaulted->position == (Vector3{0, 0, 0}));
    const SceneActor* child = scene.FindActor("Child");
    ALICE_REQUIRE(child != nullptr && child->parent != kNoParent);
    ALICE_CHECK_STR(scene.Actors()[child->parent].name, "BadTransform");
    auto childWorld = scene.WorldFromLocal(view.Value(), child->entity);
    ALICE_REQUIRE(childWorld.IsOk());
    ALICE_CHECK(Near(childWorld.Value()[13], 2));
    ALICE_REQUIRE(scene.Preloads().size() == 2);
    ALICE_CHECK(scene.Preloads()[0].loaded && !scene.Preloads()[1].loaded);

    // Located, coded, hinted: each problem once, at its own line.
    const Diagnostic* missing = FindDiag(diagnostics, "schema.missing_field", "actors[1].components.mesh");
    ALICE_REQUIRE_MSG(missing != nullptr, Codes(diagnostics));
    ALICE_CHECK_EQ(missing->mark.line, LineOf(kBroken, "mesh: { castShadow"));
    const Diagnostic* typo = FindDiag(diagnostics, "schema.unknown_field", "actors[2].components.meshh");
    ALICE_REQUIRE_MSG(typo != nullptr, Codes(diagnostics));
    ALICE_CHECK(typo->hint.find("'mesh'") != std::string::npos);
    const Diagnostic* preload = FindDiag(diagnostics, "runtime.scene.preload_missing", "preload[1]");
    ALICE_REQUIRE_MSG(preload != nullptr, Codes(diagnostics));
    ALICE_CHECK_EQ(preload->mark.line, LineOf(kBroken, "sounds/missing"));
    const Diagnostic* duplicate = FindDiag(diagnostics, "runtime.scene.duplicate_actor_name");
    ALICE_REQUIRE_MSG(duplicate != nullptr, Codes(diagnostics));
    ALICE_CHECK(duplicate->severity == Severity::Warning);
    bool transformReported = false;
    for (const Diagnostic& d : diagnostics.Items()) {
        ALICE_CHECK_MSG(!d.code.empty() && d.mark.Valid() && !d.hint.empty() && !d.file.empty(), d.ToLine());
        // The loader's generic fallback hint is a safety net for foreign diagnostics, never an answer.
        ALICE_CHECK_MSG(d.hint.find("full validation report") == std::string::npos, d.code + ": " + d.hint);
        if (d.path.rfind("actors[3].transform", 0) == 0 && d.severity == Severity::Error) {
            transformReported = true;
            ALICE_CHECK_EQ(d.mark.line, LineOf(kBroken, "position: 0"));
        }
    }
    ALICE_CHECK(transformReported);
    ALICE_CHECK_EQ(static_cast<u64>(std::count_if(diagnostics.Items().begin(), diagnostics.Items().end(),
        [](const Diagnostic& d) { return d.path == "actors[1].components.mesh"; })), static_cast<u64>(1));

    // The same failures as machine-readable log records.
    ALICE_CHECK(logs.sink->Find("runtime.scene.component_skipped", "component", "mesh") != nullptr);
    const LogRecord* skipped = logs.sink->Find("runtime.scene.component_skipped", "component", "meshh");
    ALICE_REQUIRE(skipped != nullptr);
    ALICE_CHECK(skipped->level == LogLevel::Warn);
    ALICE_CHECK(logs.sink->Find("runtime.scene.component_skipped", "code", "schema.unknown_field") != nullptr);
    ALICE_CHECK(logs.sink->Find("runtime.scene.transform_defaulted", "actor", "BadTransform") != nullptr);
    ALICE_CHECK(logs.sink->Find("runtime.scene.preload_failed", "asset", "sounds/missing.sound.yaml") != nullptr);
    ALICE_CHECK(logs.sink->Find("runtime.scene.loaded", "actors", "6") != nullptr);
}

namespace {
struct RecordingPreloader final : IScenePreloader {
    std::shared_ptr<CaptureSink> sink;
    std::vector<std::string> calls;
    std::vector<usize> actorsAlreadyLoaded;
    Status Preload(std::string_view asset, const SourceLocation& source, DiagnosticBag& diagnostics) override {
        calls.emplace_back(asset);
        actorsAlreadyLoaded.push_back(sink->Count("runtime.scene.actor_loaded"));
        if (asset != "b.bin") return Status::Ok();
        Diagnostic& d = diagnostics.Error("test.preload.rejected", "preloader rejected the asset");
        d.file = source.file; d.path = source.path; d.mark = source.mark;
        d.hint = "the test rejects b.bin on purpose";
        return d;
    }
};
constexpr std::string_view kPreload = R"(schema: alice/scene/1
name: Ordered
actors:
  - name: First
  - name: Second
preload:
  - a.yaml
  - b.bin
  - c.png
)";
}

// `preload` is written after `actors` here on purpose: order of processing is the loader's, not the file's.
ALICE_TEST(RuntimeScene, PreloadRunsInOrderBeforeSceneEntry) {
    Env env;
    LogCapture logs;
    RecordingPreloader preloader;
    preloader.sink = logs.sink;
    SceneLoadOptions options = env.Options();
    options.preloader = &preloader;
    DiagnosticBag diagnostics;
    auto loaded = LoadScene(Parse(kPreload), env.components, diagnostics, options);
    ALICE_REQUIRE_MSG(loaded.IsOk(), Codes(diagnostics));

    ALICE_CHECK(preloader.calls == (std::vector<std::string>{"a.yaml", "b.bin", "c.png"}));
    ALICE_CHECK(preloader.actorsAlreadyLoaded == (std::vector<usize>{0, 0, 0}));
    ALICE_CHECK_EQ(static_cast<u64>(logs.sink->Count("runtime.scene.actor_loaded")), static_cast<u64>(2));
    const auto entries = loaded.Value()->Preloads();
    ALICE_REQUIRE(entries.size() == 3);
    ALICE_CHECK(entries[0].loaded && !entries[1].loaded && entries[2].loaded);
    ALICE_CHECK(loaded.Value()->PreloadCache() == nullptr);   // Caller-supplied preloader owns its cache.
    const Diagnostic* rejected = FindDiag(diagnostics, "test.preload.rejected");
    ALICE_REQUIRE(rejected != nullptr);
    ALICE_CHECK_EQ(rejected->mark.line, LineOf(kPreload, "b.bin"));
    ALICE_CHECK_EQ(static_cast<u64>(diagnostics.ErrorCount()), static_cast<u64>(1));   // Reported once.
    ALICE_CHECK(logs.sink->Find("runtime.scene.preload_failed", "code", "test.preload.rejected") != nullptr);
    ALICE_CHECK_EQ(static_cast<u64>(loaded.Value()->Actors().size()), static_cast<u64>(2));
}

ALICE_TEST(RuntimeScene, NonSceneDocumentsFailWithARepairHint) {
    Env env;
    DiagnosticBag diagnostics;
    constexpr std::string_view actor = "schema: alice/actor/1\nname: Lonely\n";
    auto loaded = LoadScene(Parse(actor, "lonely.actor.yaml"), env.components, diagnostics, env.Options());
    ALICE_REQUIRE(loaded.IsErr());
    ALICE_CHECK_STR(loaded.Error().code, "runtime.scene.schema_mismatch");
    ALICE_CHECK_EQ(loaded.Error().mark.line, static_cast<u32>(1));
    ALICE_CHECK(loaded.Error().hint.find("alice/scene/1") != std::string::npos);
    ALICE_CHECK_STR(loaded.Error().file, "lonely.actor.yaml");
    ALICE_CHECK(FindDiag(diagnostics, "runtime.scene.schema_mismatch") != nullptr);

    DiagnosticBag missing;
    auto absent = LoadSceneFile(fs::Join(ALICE_REPO_DIR, "Samples/FirstLight/scenes/absent.scene.yaml"),
                                env.components, missing, env.Options());
    ALICE_REQUIRE(absent.IsErr());
    ALICE_CHECK(!absent.Error().hint.empty() && absent.Error().mark.Valid() && !absent.Error().code.empty());

    // An unfrozen registry cannot host a World: fatal, not partial.
    auto unfrozen = std::make_shared<ComponentRegistry>();
    ALICE_REQUIRE(RegisterCoreComponents(*unfrozen).IsOk());
    DiagnosticBag registry;
    auto rejected = LoadScene(Parse(kTree), unfrozen, registry, env.Options());
    ALICE_REQUIRE(rejected.IsErr());
    ALICE_CHECK_STR(rejected.Error().code, "runtime.registry.not_frozen");
    ALICE_CHECK(rejected.Error().mark.Valid());
}
