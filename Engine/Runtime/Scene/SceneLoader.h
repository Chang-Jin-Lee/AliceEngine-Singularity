// SPDX-License-Identifier: MIT
// The point where text becomes a running world: alice/scene/1 → World. Loading is partial on purpose:
// one broken component must not hide the rest of the scene from the person or AI repairing it, so
// every skipped piece is reported (diagnostic + structured log) and everything else still loads.
#pragma once

#include "Doc/Document.h"
#include "Runtime/RenderView.h"
#include "Runtime/World.h"

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace alice::schema { class Registry; }

namespace alice::runtime::scene {

struct SceneEnvironment;   // Runtime/Scene/Components.h

// Called once per `preload` entry, in document order, before the loader creates any entity.
// Append every diagnostic to the bag; return the first error (or Ok). A failure never stops the scene.
class IScenePreloader {
public:
    virtual ~IScenePreloader() = default;
    virtual Status Preload(std::string_view asset, const SourceLocation& source, DiagnosticBag& diagnostics) = 0;
};

// Default preloader. Text documents (.yaml/.yml/.json) are parsed and schema-validated now and kept,
// so the first frame does not hit the disk or the parser; other files are only checked for existence
// because decoding binaries belongs to the asset/render layers.
class DocumentPreloader final : public IScenePreloader {
public:
    // Paths are joined to contentRoot. Null schemas means schema::Registry::Global().
    explicit DocumentPreloader(std::string contentRoot, const schema::Registry* schemas = nullptr);
    ~DocumentPreloader() override;
    Status Preload(std::string_view asset, const SourceLocation& source, DiagnosticBag& diagnostics) override;

    const std::string& ContentRoot() const noexcept;
    // The parsed document for a preloaded text asset, or null (not preloaded, failed, or binary).
    const doc::Document* Find(std::string_view asset) const noexcept;
    usize DocumentCount() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

struct SceneLoadOptions {
    // Base for preload paths. Empty: directory of the nearest project.yaml above the scene file
    // (plus its contentRoot), else the scene file's directory.
    std::string contentRoot;
    // Null: the scene owns a DocumentPreloader over contentRoot. Not owned; must outlive the load call.
    IScenePreloader* preloader = nullptr;
    // Validates scene/actor structure. Null means schema::Registry::Global(). Should match the registry
    // the ComponentRegistry was frozen with.
    std::shared_ptr<const schema::Registry> schemas;
};

inline constexpr usize kNoParent = static_cast<usize>(-1);

// Deepest actor nesting the loader builds (roots are depth 1). Every actor keeps its document path,
// whose length grows with depth, and hierarchy queries walk to the root, so an unbounded depth from a
// generated document would cost O(depth²) memory. Text files cannot get near this (the YAML/JSON
// parsers stop at 64 levels, about 31 actor levels); deeper subtrees are skipped with
// runtime.scene.hierarchy_too_deep.
inline constexpr usize kMaxSceneHierarchyDepth = 256;

// Per-actor data the ECS deliberately does not hold (see Docs/ARCHITECTURE.md: names, tags and
// hierarchy are not ad-hoc string components). Indices refer to Scene::Actors().
struct SceneActor {
    EntityId entity;
    std::string name;
    std::vector<std::string> tags;
    bool active = true;                    // The actor's own flag; see Scene::IsActiveInHierarchy.
    usize parent = kNoParent;
    std::vector<usize> children;
    std::vector<std::string> behaviors;    // Content-relative paths; executed by the rule runtime.
    SourceLocation source;                 // The actor mapping in the scene document.
};

struct PreloadEntry {
    std::string asset;
    SourceLocation source;
    bool loaded = false;
};

class Scene {
public:
    ~Scene();
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;

    const std::string& Name() const noexcept;
    const std::string& File() const noexcept;
    World& GetWorld() noexcept;
    const World& GetWorld() const noexcept;
    const std::shared_ptr<const ComponentRegistry>& Components() const noexcept;
    const SceneEnvironment& Environment() const noexcept;

    // Depth-first document order; parents always precede their children.
    std::span<const SceneActor> Actors() const noexcept;
    // First actor with this name (names should be unique; duplicates are reported at load).
    const SceneActor* FindActor(std::string_view name) const noexcept;
    const SceneActor* FindActor(EntityId entity) const noexcept;

    // Every preload entry in document order, whether or not it succeeded.
    std::span<const PreloadEntry> Preloads() const noexcept;
    // The scene-owned default preloader, or null when the caller supplied one.
    const DocumentPreloader* PreloadCache() const noexcept;

    // Own flag AND every ancestor's flag. False for entities this scene did not create.
    bool IsActiveInHierarchy(EntityId entity) const noexcept;
    // worldFromLocal = parent * T * Ry(yaw) * Rx(pitch) * Rz(roll) * S, column-major, column vectors,
    // left-handed (+Y up, +Z forward). Reads committed transforms through the caller's lease.
    Result<Matrix4> WorldFromLocal(const WorldReadView& view, EntityId entity) const;

private:
    friend struct SceneBuilder;
    struct Impl;
    explicit Scene(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};

// Fails (and appends the same diagnostic) only when no scene can exist: not an alice/scene/1 mapping,
// or an unusable registry. Otherwise returns the scene and appends one diagnostic per problem; check
// diagnostics.HasErrors() for a strict policy. Components missing from `components` are skipped.
Result<std::unique_ptr<Scene>> LoadScene(const doc::Document& document,
                                         std::shared_ptr<const ComponentRegistry> components,
                                         DiagnosticBag& diagnostics, const SceneLoadOptions& options = {});

// Reads and parses the file first; parse failures are fatal because there is no document to load.
Result<std::unique_ptr<Scene>> LoadSceneFile(const std::string& path,
                                             std::shared_ptr<const ComponentRegistry> components,
                                             DiagnosticBag& diagnostics, const SceneLoadOptions& options = {});

} // namespace alice::runtime::scene
