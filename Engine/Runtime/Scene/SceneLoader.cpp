// SPDX-License-Identifier: MIT
// Validation runs once per node with the canonical schema codes, then each component is admitted only
// if nothing at its path failed. That keeps one diagnostic per problem (no loader-specific copies of
// schema errors) while still letting every healthy component, actor and child reach the World.
#include "Runtime/Scene/SceneLoader.h"
#include "Runtime/Scene/Components.h"

#include "Foundation/FileSystem.h"
#include "Foundation/Log.h"
#include "Foundation/Math.h"
#include "Foundation/Profiler.h"
#include "Foundation/StringUtil.h"
#include "Schema/Registry.h"
#include "Schema/Validator.h"

#include <cstring>
#include <limits>
#include <map>
#include <optional>

namespace alice::runtime::scene {
namespace {

constexpr std::string_view kSceneSchema = "alice/scene/1";
constexpr std::string_view kActorSchema = "alice/actor/1";
constexpr Mark kFileMark{1, 1, 0};   // File-level failures point at the file, not at invented content.

bool IsTextDocument(const std::string& path) {
    const std::string ext = fs::Extension(path);
    return ext == ".yaml" || ext == ".yml" || ext == ".json";
}

const Diagnostic* FirstError(const DiagnosticBag& bag, usize from = 0) {
    for (usize i = from; i < bag.Items().size(); ++i)
        if (bag.Items()[i].severity == Severity::Error) return &bag.Items()[i];
    return nullptr;
}

// Rule 1: code + location + hint on everything that leaves the loader.
void Complete(Diagnostic& d, const std::string& file, Mark fallback) {
    if (d.file.empty()) d.file = file;
    if (!d.mark.Valid()) d.mark = fallback.Valid() ? fallback : kFileMark;
    if (d.code.empty()) d.code = "runtime.scene.load_failed";
    if (d.hint.empty()) d.hint = Fmt("run 'alice check {}' for the full validation report", d.file);
}

// Directory of the nearest project.yaml above the scene (plus its contentRoot), else the scene's own.
std::string ResolveContentRoot(const std::string& scenePath) {
    if (scenePath.empty()) return ".";
    const std::string sceneDir = fs::ParentPath(scenePath);
    std::string dir = sceneDir;
    for (int depth = 0; depth < 64 && !dir.empty(); ++depth) {
        const std::string project = fs::Join(dir, "project.yaml");
        if (fs::IsFile(project)) {
            doc::Document document;
            DiagnosticBag ignored;   // A broken project file is project loading's diagnostic, not ours.
            std::string root = ".";
            if (doc::LoadDocument(project, document, ignored) && document.root["contentRoot"].IsString())
                root = document.root["contentRoot"].AsString();
            return fs::Join(dir, root);
        }
        const std::string parent = fs::ParentPath(dir);
        if (parent == dir) break;
        dir = parent;
    }
    return sceneDir.empty() ? "." : sceneDir;
}

} // namespace

// ── DocumentPreloader ────────────────────────────────────────────────────────
struct DocumentPreloader::Impl {
    std::string root;
    const schema::Registry* schemas = nullptr;
    std::map<std::string, doc::Document, std::less<>> documents;
};

DocumentPreloader::DocumentPreloader(std::string contentRoot, const schema::Registry* schemas)
    : m_impl(std::make_unique<Impl>()) {
    m_impl->root = std::move(contentRoot);
    m_impl->schemas = schemas ? schemas : &schema::Registry::Global();
}
DocumentPreloader::~DocumentPreloader() = default;
const std::string& DocumentPreloader::ContentRoot() const noexcept { return m_impl->root; }
usize DocumentPreloader::DocumentCount() const noexcept { return m_impl->documents.size(); }
const doc::Document* DocumentPreloader::Find(std::string_view asset) const noexcept {
    const auto it = m_impl->documents.find(asset);
    return it == m_impl->documents.end() ? nullptr : &it->second;
}

Status DocumentPreloader::Preload(std::string_view asset, const SourceLocation& source, DiagnosticBag& diagnostics) {
    if (Find(asset)) return Status::Ok();
    const std::string path = fs::Join(m_impl->root, asset);
    if (!fs::IsFile(path)) {
        Diagnostic d = MakeError("runtime.scene.preload_missing", Fmt("preload asset '{}' does not exist", asset),
            Fmt("create '{}' or fix the entry; preload paths are relative to the content root '{}'", path, m_impl->root));
        d.file = source.file; d.path = source.path; d.mark = source.mark;
        diagnostics.Add(d);
        return d;
    }
    if (!IsTextDocument(path)) return Status::Ok();   // Binary decoding belongs to asset/render layers.

    DiagnosticBag local;
    doc::Document document;
    if (doc::LoadDocument(path, document, local)) {
        const std::string id = document.SchemaId();
        if (const schema::SchemaPtr schema = m_impl->schemas->Find(id)) {
            schema::Validate(document.root, *schema, *m_impl->schemas, local);
        } else {
            Diagnostic& d = local.Error("runtime.scene.preload_unknown_schema",
                Fmt("preloaded document '{}' declares unknown schema '{}'", asset, id));
            d.mark = document.root["schema"].mark.Valid() ? document.root["schema"].mark : kFileMark;
            d.hint = "start the document with a registered 'schema:' line; 'alice schema list' shows them";
        }
    }
    local.SetFileIfEmpty(path);
    local.AttachSnippets(document.text);
    for (Diagnostic& d : local.Items()) Complete(d, path, kFileMark);
    diagnostics.Append(local);
    if (const Diagnostic* error = FirstError(local)) return *error;
    m_impl->documents.emplace(std::string(asset), std::move(document));
    return Status::Ok();
}

// ── Scene ────────────────────────────────────────────────────────────────────
struct Scene::Impl {
    std::string name;
    std::string file;
    std::shared_ptr<const ComponentRegistry> components;
    std::unique_ptr<World> world;
    SceneEnvironment environment;
    std::vector<SceneActor> actors;
    std::vector<usize> actorBySlot;   // EntityId::index → actor index (kNoParent when none).
    std::vector<PreloadEntry> preloads;
    std::unique_ptr<DocumentPreloader> ownedPreloader;
    std::optional<ComponentId> transform;

    const SceneActor* Find(EntityId entity) const noexcept {
        if (entity.index >= actorBySlot.size() || actorBySlot[entity.index] == kNoParent) return nullptr;
        const SceneActor& actor = actors[actorBySlot[entity.index]];
        return actor.entity == entity ? &actor : nullptr;
    }
};

Scene::Scene(std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}
Scene::~Scene() = default;
const std::string& Scene::Name() const noexcept { return m_impl->name; }
const std::string& Scene::File() const noexcept { return m_impl->file; }
World& Scene::GetWorld() noexcept { return *m_impl->world; }
const World& Scene::GetWorld() const noexcept { return *m_impl->world; }
const std::shared_ptr<const ComponentRegistry>& Scene::Components() const noexcept { return m_impl->components; }
const SceneEnvironment& Scene::Environment() const noexcept { return m_impl->environment; }
std::span<const SceneActor> Scene::Actors() const noexcept { return m_impl->actors; }
std::span<const PreloadEntry> Scene::Preloads() const noexcept { return m_impl->preloads; }
const DocumentPreloader* Scene::PreloadCache() const noexcept { return m_impl->ownedPreloader.get(); }
const SceneActor* Scene::FindActor(EntityId entity) const noexcept { return m_impl->Find(entity); }
const SceneActor* Scene::FindActor(std::string_view name) const noexcept {
    for (const SceneActor& actor : m_impl->actors)
        if (actor.name == name) return &actor;
    return nullptr;
}

bool Scene::IsActiveInHierarchy(EntityId entity) const noexcept {
    const SceneActor* actor = m_impl->Find(entity);
    while (actor) {
        if (!actor->active) return false;
        if (actor->parent == kNoParent) return true;
        actor = &m_impl->actors[actor->parent];
    }
    return false;
}

Result<Matrix4> Scene::WorldFromLocal(const WorldReadView& view, EntityId entity) const {
    const SceneActor* actor = m_impl->Find(entity);
    if (!actor) return MakeError("runtime.scene.entity_unknown", "entity was not created by this scene",
        "pass an EntityId taken from this Scene's Actors()");
    if (!m_impl->transform) return MakeError("runtime.component.unknown", "transform is not registered",
        "load the scene with a registry that binds 'transform' (RegisterCoreComponents)");
    // Row-vector math::Mat4 stored row-major has exactly the memory layout of the column-vector,
    // column-major Matrix4 of the same transform, so composing child→root and copying is enough.
    math::Mat4 world;
    for (;;) {
        auto local = view.Get<Transform>(actor->entity, *m_impl->transform);
        if (!local) {
            // The ECS error knows the entity, not the content; point at the actor that broke the chain.
            Diagnostic d = local.Error();
            if (d.file.empty()) d.file = actor->source.file;
            if (d.path.empty() || d.path == "runtime") d.path = actor->source.path;
            if (!d.mark.Valid()) d.mark = actor->source.mark;
            d.message += Fmt(" (transform of actor '{}')", actor->name);
            return d;
        }
        const Transform& t = *local.Value();
        auto f = [](const Vector3& v) {
            return math::Vec3{static_cast<float>(v[0]), static_cast<float>(v[1]), static_cast<float>(v[2])};
        };
        world = world * math::Mat4::TRS(f(t.position), f(t.rotation), f(t.scale));
        if (actor->parent == kNoParent) break;
        actor = &m_impl->actors[actor->parent];
    }
    Matrix4 out;
    static_assert(sizeof(world.m) == sizeof(out));
    std::memcpy(out.data(), &world.m[0][0], sizeof(out));
    return out;
}

// ── Loading ──────────────────────────────────────────────────────────────────
// Named (not in the anonymous namespace) because Scene befriends it to construct the result.
struct SceneBuilder {
public:
    SceneBuilder(const doc::Document& document, const schema::Registry& schemas, DiagnosticBag& out)
        : m_document(document), m_schemas(schemas), m_out(out),
          m_file(document.path.empty() ? std::string("<scene>") : document.path) {}

    Result<std::unique_ptr<Scene>> Run(std::shared_ptr<const ComponentRegistry> components,
                                       const SceneLoadOptions& options) {
        const doc::Value& root = m_document.root;
        if (!root.IsMap()) return Fatal("runtime.scene.not_a_scene", "scene document is not a mapping", root.mark,
            "write a YAML mapping that starts with 'schema: alice/scene/1'");
        if (m_document.SchemaId() != kSceneSchema) {
            const Mark mark = root["schema"].mark.Valid() ? root["schema"].mark : root.mark;
            return Fatal("runtime.scene.schema_mismatch",
                Fmt("expected an alice/scene/1 document, found schema '{}'", m_document.SchemaId()), mark,
                "start the file with 'schema: alice/scene/1' or load it with the loader for its type");
        }
        m_sceneSchema = m_schemas.Find(kSceneSchema);
        m_actorSchema = m_schemas.Find(kActorSchema);
        if (!m_sceneSchema || !m_actorSchema) return Fatal("runtime.registry.schema_unresolved",
            "scene or actor schema is not registered", root.mark,
            "register the core schemas (schema::RegisterCoreSchemas) in the registry passed to the loader");
        auto created = World::Create(components);
        if (!created) return Fatal(created.Error(), root.mark);

        auto impl = std::make_unique<Scene::Impl>();
        impl->file = m_file;
        impl->components = std::move(components);
        impl->world = std::move(created.Value());
        if (auto transform = impl->components->Find("transform")) impl->transform = transform.Value();
        m_scene = impl.get();

        LoadHeader();
        Preload(options);
        LoadActors();   // Scene entry: the first entity is created only after every preload ran.

        ALICE_LOG_INFO("runtime", "runtime.scene.loaded")
            .Msg("scene loaded")
            .F("scene", m_scene->name)
            .F("file", m_file)
            .F("actors", static_cast<u64>(m_scene->actors.size()))
            .F("components", static_cast<u64>(m_componentsLoaded))
            .F("skipped", static_cast<u64>(m_componentsSkipped))
            .F("preloaded", static_cast<u64>(m_preloaded))
            .F("errors", static_cast<u64>(m_errors))
            .F("warnings", static_cast<u64>(m_warnings));
        return std::unique_ptr<Scene>(new Scene(std::move(impl)));
    }

private:
    // ── Diagnostics plumbing ─────────────────────────────────────────────────
    Diagnostic Fatal(Diagnostic d, Mark mark) {
        Complete(d, m_file, mark);
        ALICE_LOG_ERROR("runtime", "runtime.scene.load_failed")
            .Msg(d.message).F("file", m_file).F("code", d.code).F("line", d.mark.line);
        m_out.Add(d);
        return d;
    }
    Diagnostic Fatal(std::string code, std::string message, Mark mark, std::string hint) {
        return Fatal(MakeError(std::move(code), std::move(message), std::move(hint)), mark);
    }

    // Moves a phase's diagnostics out to the caller, completing location, hint and snippet.
    void Flush(DiagnosticBag& local, Mark fallback) {
        local.SetFileIfEmpty(m_file);
        local.AttachSnippets(m_document.text);
        for (Diagnostic& d : local.Items()) {
            Complete(d, m_file, fallback);
            if (d.severity == Severity::Error) ++m_errors;
            else if (d.severity == Severity::Warning) ++m_warnings;
            m_out.Add(std::move(d));
        }
        local.Clear();
    }

    void Validate(const doc::Value& node, const schema::Schema& schema, const std::string& path,
                  DiagnosticBag& local) {
        schema::ValidateOptions options;
        options.maxDiagnostics = std::numeric_limits<usize>::max();   // A cap must not admit bad data.
        schema::Validate(node, schema, m_schemas, local, options, path);
    }

    // The code of the first error at `path` or below it, or empty.
    static std::string ErrorAt(const DiagnosticBag& bag, std::string_view path) {
        for (const Diagnostic& d : bag.Items()) {
            if (d.severity != Severity::Error) continue;
            const std::string_view p = d.path;
            if (p.size() < path.size() || p.substr(0, path.size()) != path) continue;
            if (p.size() == path.size() || p[path.size()] == '.' || p[path.size()] == '[') return d.code;
        }
        return {};
    }

    // Shallow copy without one key so a node is validated alone; marks travel with the values.
    static doc::Value Without(const doc::Value& map, std::string_view key) {
        doc::Value copy = doc::Value::MakeMap();
        copy.mark = map.mark;
        for (const doc::MapEntry& entry : map.Entries())
            if (entry.key != key || (key == "children" && !entry.value.IsSeq()) ||
                (key == "actors" && !entry.value.IsSeq()))
                copy.Set(entry.key, entry.value);
        return copy;
    }

    void Skipped(std::string_view actor, std::string_view component, const SourceLocation& at,
                 std::string_view code) {
        ++m_componentsSkipped;
        ALICE_LOG_WARN("runtime", "runtime.scene.component_skipped")
            .Msg("component was not loaded; the actor keeps its other components")
            .F("actor", actor).F("component", component).F("file", at.file).F("path", at.path)
            .F("line", at.mark.line).F("code", code);
    }

    // ── Phases ───────────────────────────────────────────────────────────────
    void LoadHeader() {
        const doc::Value& root = m_document.root;
        DiagnosticBag local;
        Validate(Without(root, "actors"), *m_sceneSchema, {}, local);
        if (root["name"].IsString()) m_scene->name = root["name"].AsString();
        if (const doc::Value* env = root.Find("environment")) {
            const std::string code = ErrorAt(local, "environment");
            if (code.empty()) {
                const auto decoded = DecodeSceneEnvironment(*env, m_scene->environment,
                                                            {m_file, "environment", env->mark});
                if (!decoded) local.Add(decoded.Error());
            }
            if (!ErrorAt(local, "environment").empty()) {
                ALICE_LOG_WARN("runtime", "runtime.scene.environment_defaulted")
                    .Msg("environment is invalid; schema defaults are used")
                    .F("file", m_file).F("line", env->mark.line).F("code", ErrorAt(local, "environment"));
            }
        }
        m_header = std::move(local);   // Kept until preload so preload entries can consult it.
    }

    void Preload(const SceneLoadOptions& options) {
        const doc::Value* list = m_document.root.Find("preload");
        IScenePreloader* preloader = options.preloader;
        if (list && list->IsSeq() && list->Size() > 0 && !preloader) {
            const std::string root = options.contentRoot.empty() ? ResolveContentRoot(m_document.path)
                                                                 : options.contentRoot;
            m_scene->ownedPreloader = std::make_unique<DocumentPreloader>(root, &m_schemas);
            preloader = m_scene->ownedPreloader.get();
        }
        DiagnosticBag local;
        for (usize i = 0; list && list->IsSeq() && i < list->Size(); ++i) {
            const doc::Value& item = list->At(i);
            PreloadEntry entry;
            entry.asset = item.IsString() ? item.AsString() : item.ToScalarText();
            entry.source = {m_file, Fmt("preload[{}]", static_cast<u64>(i)), item.mark};
            std::string code = ErrorAt(m_header, entry.source.path);
            if (code.empty()) {
                const usize before = local.Size();
                const Status status = preloader->Preload(entry.asset, entry.source, local);
                if (!status && !FirstError(local, before)) local.Add(status.Error());
                if (!status) code = status.Error().code;
                else if (const Diagnostic* error = FirstError(local, before)) code = error->code;
            }
            entry.loaded = code.empty();
            if (entry.loaded) {
                ++m_preloaded;
                ALICE_LOG_DEBUG("runtime", "runtime.scene.preloaded")
                    .Msg("preload asset ready").F("asset", entry.asset).F("file", m_file).F("line", item.mark.line);
            } else {
                ALICE_LOG_WARN("runtime", "runtime.scene.preload_failed")
                    .Msg("preload asset failed; the scene still loads and the asset loads on first use")
                    .F("asset", entry.asset).F("file", m_file).F("line", item.mark.line).F("code", code);
            }
            m_scene->preloads.push_back(std::move(entry));
        }
        Flush(m_header, m_document.root.mark);
        // Preloader diagnostics may belong to other files; Complete() keeps their own file.
        for (Diagnostic& d : local.Items()) {
            Complete(d, m_file, kFileMark);
            if (d.severity == Severity::Error) ++m_errors;
            else if (d.severity == Severity::Warning) ++m_warnings;
            m_out.Add(std::move(d));
        }
    }

    struct Pending {
        const doc::Value* node;
        std::string path;
        usize parent;
        usize depth;   // Roots are 1.
    };

    void LoadActors() {
        const doc::Value* actors = m_document.root.Find("actors");
        if (!actors || !actors->IsSeq()) return;   // A non-list was reported by the header validation.
        // Explicit stack: hierarchy depth is content-controlled and must not reach the call stack.
        std::vector<Pending> stack;
        for (usize i = actors->Size(); i-- > 0;)
            stack.push_back({&actors->At(i), Fmt("actors[{}]", static_cast<u64>(i)), kNoParent, 1});
        while (!stack.empty()) {
            Pending next = std::move(stack.back());
            stack.pop_back();
            if (next.depth > kMaxSceneHierarchyDepth) {
                TooDeep(*next.node, next.path, next.depth);
                continue;
            }
            const usize index = LoadActor(*next.node, next.path, next.parent);
            if (index == kNoParent) continue;   // The subtree cannot be read without its parent mapping.
            if (const doc::Value* children = next.node->Find("children"); children && children->IsSeq()) {
                for (usize i = children->Size(); i-- > 0;)
                    stack.push_back({&children->At(i), Fmt("{}.children[{}]", next.path, static_cast<u64>(i)),
                                     index, next.depth + 1});
            }
        }
    }

    // One diagnostic per skipped subtree root; its descendants are never visited.
    void TooDeep(const doc::Value& node, const std::string& path, usize depth) {
        DiagnosticBag local;
        Diagnostic& d = local.Error("runtime.scene.hierarchy_too_deep",
            Fmt("actor is nested {} levels deep; the loader stops at {}, so it and its children are not loaded",
                static_cast<u64>(depth), static_cast<u64>(kMaxSceneHierarchyDepth)));
        d.mark = node.mark;
        d.path = path;
        d.hint = Fmt("flatten the hierarchy: move this actor under a shallower parent so no chain of "
                     "'children' exceeds {} levels", static_cast<u64>(kMaxSceneHierarchyDepth));
        Flush(local, node.mark);
        ALICE_LOG_ERROR("runtime", "runtime.scene.actor_skipped")
            .Msg("actor hierarchy is too deep; the subtree is not loaded")
            .F("file", m_file).F("path", path).F("line", node.mark.line)
            .F("depth", static_cast<u64>(depth)).F("limit", static_cast<u64>(kMaxSceneHierarchyDepth))
            .F("code", std::string_view("runtime.scene.hierarchy_too_deep"));
    }

    usize LoadActor(const doc::Value& node, const std::string& path, usize parent) {
        DiagnosticBag local;
        const SourceLocation where{m_file, path, node.mark};
        if (!node.IsMap()) {
            Validate(node, *m_actorSchema, path, local);
            Flush(local, node.mark);
            ALICE_LOG_WARN("runtime", "runtime.scene.actor_skipped")
                .Msg("actor is not a mapping; it and its children are not loaded")
                .F("file", m_file).F("path", path).F("line", node.mark.line);
            return kNoParent;
        }
        Validate(Without(node, "children"), *m_actorSchema, path, local);

        auto entity = m_scene->world->CreateEntity(where);
        if (!entity) {
            local.Add(entity.Error());
            Flush(local, node.mark);
            ALICE_LOG_ERROR("runtime", "runtime.scene.actor_skipped")
                .Msg("entity could not be created").F("file", m_file).F("path", path)
                .F("line", node.mark.line).F("code", entity.Error().code);
            return kNoParent;
        }

        SceneActor actor;
        actor.entity = entity.Value();
        actor.parent = parent;
        actor.source = where;
        if (node["name"].IsString()) actor.name = node["name"].AsString();
        if (node["active"].IsBool()) actor.active = node["active"].AsBool();
        for (const doc::Value& tag : node["tags"].Items())
            if (tag.IsString()) actor.tags.push_back(tag.AsString());
        for (const doc::Value& behavior : node["behaviors"].Items())
            if (behavior.IsString()) actor.behaviors.push_back(behavior.AsString());
        CheckName(node, actor.name, local);

        LoadTransform(node, actor, path, local);
        usize loaded = 0;
        if (const doc::Value* components = node.Find("components"); components && components->IsMap()) {
            for (const doc::MapEntry& entry : components->Entries())
                if (LoadComponent(actor, entry, path + ".components." + entry.key, local)) ++loaded;
        }

        const usize index = m_scene->actors.size();
        if (parent != kNoParent) m_scene->actors[parent].children.push_back(index);
        if (m_scene->actorBySlot.size() <= actor.entity.index) m_scene->actorBySlot.resize(actor.entity.index + 1, kNoParent);
        m_scene->actorBySlot[actor.entity.index] = index;
        ALICE_LOG_DEBUG("runtime", "runtime.scene.actor_loaded")
            .Msg("actor entered the world").F("actor", actor.name).F("entity", actor.entity.index)
            .F("parent", parent == kNoParent ? std::string_view{} : std::string_view(m_scene->actors[parent].name))
            .F("components", static_cast<u64>(loaded)).F("file", m_file).F("line", node.mark.line);
        m_scene->actors.push_back(std::move(actor));
        Flush(local, node.mark);
        return index;
    }

    void CheckName(const doc::Value& node, const std::string& name, DiagnosticBag& local) {
        if (name.empty()) return;   // A missing name is the schema's diagnostic.
        const auto [it, inserted] = m_names.emplace(name, node["name"].mark);
        if (inserted) return;
        Diagnostic& d = local.Warning("runtime.scene.duplicate_actor_name",
            Fmt("actor name '{}' is already used in this scene", name));
        d.mark = node["name"].mark;
        d.hint = Fmt("give each actor a unique name; lookups by name return the first one (line {})",
                     it->second.line);
    }

    // Every actor has a transform (schema: implicit); an invalid one falls back to identity so the
    // actor and its children still exist where the hierarchy says.
    void LoadTransform(const doc::Value& node, SceneActor& actor, const std::string& actorPath,
                       DiagnosticBag& local) {
        if (!m_scene->transform) {
            if (!m_reportedUnboundTransform) {
                m_reportedUnboundTransform = true;
                Diagnostic& d = local.Warning("runtime.scene.component_unbound",
                    "the component registry has no 'transform' binding; hierarchy matrices are unavailable");
                d.mark = node.mark;
                d.hint = "register the core bindings with RegisterCoreComponents before Freeze";
            }
            return;
        }
        const std::string path = actorPath + ".transform";
        const doc::Value* value = node.Find("transform");
        const SourceLocation at{m_file, path, value ? value->mark : node.mark};
        std::string code = ErrorAt(local, path);
        if (value && code.empty()) {
            const Status status = m_scene->world->SetComponent(actor.entity, *m_scene->transform, *value, at);
            if (status) { ++m_componentsLoaded; return; }
            local.Add(status.Error());
            code = status.Error().code;
        }
        if (value) {
            ALICE_LOG_WARN("runtime", "runtime.scene.transform_defaulted")
                .Msg("transform is invalid; identity is used so children keep their parent")
                .F("actor", actor.name).F("file", m_file).F("line", at.mark.line).F("code", code);
        }
        const Status fallback = m_scene->world->SetComponent(actor.entity, *m_scene->transform,
                                                             doc::Value::MakeMap(), at);
        if (fallback) ++m_componentsLoaded;
        else local.Add(fallback.Error());
    }

    bool LoadComponent(const SceneActor& actor, const doc::MapEntry& entry, const std::string& path,
                       DiagnosticBag& local) {
        const SourceLocation at{m_file, path, entry.value.mark};
        if (const std::string code = ErrorAt(local, path); !code.empty()) {
            Skipped(actor.name, entry.key, at, code);
            return false;
        }
        const auto component = m_scene->components->Find(entry.key);
        if (!component) {
            // Valid content (the schema accepted the key) that this runtime has no native binding for.
            Diagnostic& d = local.Warning("runtime.scene.component_unbound",
                Fmt("component '{}' has no native binding in this registry", entry.key));
            d.mark = entry.value.mark;
            d.path = path;
            d.hint = Fmt("register a ComponentDescriptor for '{}' (RegisterCoreComponents binds every core "
                         "component) or remove it from the actor", entry.key);
            Skipped(actor.name, entry.key, at, d.code);
            return false;
        }
        const Status status = m_scene->world->SetComponent(actor.entity, component.Value(), entry.value, at);
        if (!status) {
            local.Add(status.Error());
            Skipped(actor.name, entry.key, at, status.Error().code);
            return false;
        }
        ++m_componentsLoaded;
        return true;
    }

    const doc::Document& m_document;
    const schema::Registry& m_schemas;
    DiagnosticBag& m_out;
    std::string m_file;
    schema::SchemaPtr m_sceneSchema, m_actorSchema;
    Scene::Impl* m_scene = nullptr;
    DiagnosticBag m_header;
    std::map<std::string, Mark, std::less<>> m_names;
    bool m_reportedUnboundTransform = false;
    usize m_componentsLoaded = 0, m_componentsSkipped = 0, m_preloaded = 0, m_errors = 0, m_warnings = 0;
};

Result<std::unique_ptr<Scene>> LoadScene(const doc::Document& document,
                                         std::shared_ptr<const ComponentRegistry> components,
                                         DiagnosticBag& diagnostics, const SceneLoadOptions& options) {
    ALICE_PROFILE_ZONE("Scene.Load");
    const schema::Registry& schemas = options.schemas ? *options.schemas : schema::Registry::Global();
    return SceneBuilder(document, schemas, diagnostics).Run(std::move(components), options);
}

Result<std::unique_ptr<Scene>> LoadSceneFile(const std::string& path,
                                             std::shared_ptr<const ComponentRegistry> components,
                                             DiagnosticBag& diagnostics, const SceneLoadOptions& options) {
    doc::Document document;
    DiagnosticBag local;
    if (!doc::LoadDocument(path, document, local)) {
        local.SetFileIfEmpty(path);
        local.AttachSnippets(document.text);
        for (Diagnostic& d : local.Items()) Complete(d, path, kFileMark);
        const Diagnostic* error = FirstError(local);
        Diagnostic fatal = error ? *error : MakeError("runtime.scene.load_failed",
            Fmt("scene file '{}' could not be read", path), "check that the file exists and is valid YAML/JSON");
        Complete(fatal, path, kFileMark);
        ALICE_LOG_ERROR("runtime", "runtime.scene.load_failed")
            .Msg(fatal.message).F("file", path).F("code", fatal.code).F("line", fatal.mark.line);
        diagnostics.Append(local);
        if (!error) diagnostics.Add(fatal);
        return fatal;
    }
    return LoadScene(document, std::move(components), diagnostics, options);
}

} // namespace alice::runtime::scene
