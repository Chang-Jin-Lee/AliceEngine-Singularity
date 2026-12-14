// SPDX-License-Identifier: MIT
// 애셋 참조 해석 규칙(ALI-03). 규칙 전문은 Docs/ASSET_PIPELINE.md 의 "애셋 참조 해석 규칙".
//
// 여기서 지키는 것:
//   - 해석 순서(파일 → 개인 → 공개)가 실행기와 검사기에서 같다 — 둘 다 ResolveAssetRef 를 부른다
//   - 없는 애셋은 오류이고, 진단에 코드·위치·힌트(가장 비슷한 실재 파일)가 다 있다
//   - 불러오기 참조의 순환은 잡고, 동사 인자(scene.load)의 순환은 잡지 않는다
//   - 개인 애셋이 없는 곳(CI)에서는 공개 대체물·fallback 으로 통과한다
#include "TestFramework.h"

#include "Asset/AssetRef.h"
#include "Doc/Document.h"
#include "Foundation/FileSystem.h"
#include "Schema/Registry.h"
#include "Schema/Validator.h"
#include "Verbs/Verb.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>

using namespace alice;

namespace {

std::string U8(const std::filesystem::path& p) {
    const auto u = p.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

/// UTF-8 문자열 → path. MSVC 의 path(std::string) 은 ANSI 코드 페이지로 읽어 한글 이름을 깨뜨린다.
std::filesystem::path FromU8(const std::string& s) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

/// 임시 폴더에 프로젝트 하나. root 는 "Games/" 자리(LocalAssets.yaml 이 놓이는 곳), dir 은 프로젝트 폴더.
struct TempProject {
    std::filesystem::path root;
    std::filesystem::path dir;

    explicit TempProject(const std::string& projectExtra = "") {
        static std::atomic<int> serial{0};
        root = std::filesystem::temp_directory_path() /
               ("alice-assetref-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
                std::to_string(serial++));
        dir = root / "Proj";
        Write("project.yaml", "schema: alice/project/1\nname: Proj\nstartScene: scenes/main.scene.yaml\n"
                              "contentRoot: .\n" + projectExtra);
    }
    ~TempProject() {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }
    void Write(const std::string& rel, const std::string& text) const {
        std::filesystem::create_directories((dir / FromU8(rel)).parent_path());
        ALICE_ASSERT(fs::WriteTextFile(U8(dir / FromU8(rel)), text).IsOk(), "fixture");
    }
    /// 머리글만 있는 GLB. 검사기와 실행기가 보는 것은 머리글뿐이다.
    void WriteGlb(const std::string& rel) const {
        std::filesystem::create_directories((dir / FromU8(rel)).parent_path());
        const std::vector<u8> h = {'g', 'l', 'T', 'F', 2, 0, 0, 0, 12, 0, 0, 0};
        ALICE_ASSERT(fs::WriteBinaryFile(U8(dir / FromU8(rel)), h).IsOk(), "fixture");
    }
    void WriteLocalAssets(const std::string& text) const {
        ALICE_ASSERT(fs::WriteTextFile(U8(root / "LocalAssets.yaml"), text).IsOk(), "fixture");
    }
    std::string Path(const std::string& rel = {}) const { return U8(rel.empty() ? dir : dir / FromU8(rel)); }
    std::string RootPath() const { return U8(root); }
};

/// alice check --assets 와 같은 순서: 파싱 → 스키마 → 애셋 참조, 끝에 순환.
/// 스키마 오류가 있으면 테스트의 문서가 틀린 것이므로 그것도 bag 에 남긴다.
DiagnosticBag CheckTree(const std::string& dir) {
    const schema::Registry& schemas = schema::Registry::Global();
    asset::AssetRefChecker checker(schemas, verbs::VerbRegistry::Global());
    DiagnosticBag all;
    std::vector<std::string> files = fs::ListFiles(dir, ".yaml", true);
    std::sort(files.begin(), files.end());
    for (const std::string& f : files) {
        doc::Document d;
        DiagnosticBag bag;
        if (!doc::LoadDocument(f, d, bag)) {
            all.Append(bag);
            continue;
        }
        schema::SchemaPtr s = schemas.Find(d.SchemaId());
        if (s && schema::Validate(d.root, *s, schemas, bag)) checker.CheckDocument(f, d, bag);
        bag.AttachSnippets(d.text);
        all.Append(bag);
    }
    checker.CheckCycles(all);
    return all;
}

usize Count(const DiagnosticBag& bag, std::string_view code) {
    return static_cast<usize>(std::count_if(bag.Items().begin(), bag.Items().end(),
                                            [&](const Diagnostic& d) { return d.code == code; }));
}

const Diagnostic* First(const DiagnosticBag& bag, std::string_view code) {
    for (const Diagnostic& d : bag.Items())
        if (d.code == code) return &d;
    return nullptr;
}

constexpr const char* kScene = "schema: alice/scene/1\nname: Main\n";

} // namespace

// ── 기준점 ──────────────────────────────────────────────────────────────────

ALICE_TEST(AssetRef, DefaultContentRootMatchesSchema) {
    // 실행기·검사기가 쓰는 기본값이 `alice schema show alice/project/1` 이 AI 에게 말하는 값과 같아야 한다.
    schema::SchemaPtr project = schema::Registry::Global().Find("alice/project/1");
    ALICE_REQUIRE(project != nullptr);
    const schema::Field* f = project->FindField("contentRoot");
    ALICE_REQUIRE(f != nullptr);
    ALICE_CHECK_STR(f->defaultValue.AsString(), std::string(asset::kDefaultContentRoot));

    doc::Value none = doc::Value::MakeMap();
    ALICE_CHECK_STR(asset::ContentRootOf("Games/X", none), "Games/X/Content");
    doc::Value dot = doc::Value::MakeMap();
    dot.Set("contentRoot", doc::Value{"."});
    ALICE_CHECK(asset::ContentRootOf("Games/X", dot).starts_with("Games/X"));
}

ALICE_TEST(AssetRef, LocalAssetsLiveBesideTheProjectFolder) {
    ALICE_CHECK_STR(asset::LocalAssetsPathFor("Games/PuddingBrake"), "Games/LocalAssets.yaml");
    ALICE_CHECK_STR(asset::LocalAssetsPathFor("Games/PuddingBrake/"), "Games/LocalAssets.yaml");
    ALICE_CHECK_STR(asset::LocalAssetsPathFor("."), "../LocalAssets.yaml");
}

ALICE_TEST(AssetRef, FindProjectDirWalksUp) {
    TempProject p;
    p.Write("scenes/deep/x.scene.yaml", kScene);
    const std::string found = asset::FindProjectDir(p.Path("scenes/deep/x.scene.yaml"));
    ALICE_CHECK_STR(found, p.Path());
    ALICE_CHECK_STR(asset::FindProjectDir(p.Path("project.yaml")), p.Path());
}

ALICE_TEST(AssetRef, ExpandLocalAssetsSubstitutesRoots) {
    doc::Document d;
    DiagnosticBag bag;
    ALICE_REQUIRE(doc::ParseDocument("schema: alice/local-assets/1\nroots: { art: D:/Art }\n"
                                     "assets:\n  characters/a: \"{art}/A.vrm\"\n  characters/b: E:/B.vrm\n",
                                     doc::Syntax::Yaml, "mem.yaml", d, bag));
    const auto m = asset::ExpandLocalAssets(d.root);
    ALICE_CHECK_STR(m.at("characters/a"), "D:/Art/A.vrm");
    ALICE_CHECK_STR(m.at("characters/b"), "E:/B.vrm");
}

// ── 해석 순서 ───────────────────────────────────────────────────────────────

ALICE_TEST(AssetRef, ResolveOrderIsFileThenLocalThenPublic) {
    TempProject p;
    p.WriteGlb("Assets/characters/x.glb");
    p.WriteGlb("Assets/characters/x.vrm");
    p.WriteGlb("private/x.vrm");
    std::map<std::string, std::string> local;
    asset::AssetRoots roots{p.Path(), &local};

    // 공개 대체물: .vrm 이 .glb 보다 먼저
    asset::ResolvedAsset r = asset::ResolveAssetRef("characters/x", roots);
    ALICE_CHECK(r.source == asset::AssetSource::Public);
    ALICE_CHECK(r.path.ends_with("Assets/characters/x.vrm"));

    // 개인 애셋이 있으면 공개 대체물을 이긴다
    local["characters/x"] = p.Path("private/x.vrm");
    r = asset::ResolveAssetRef("characters/x", roots);
    ALICE_CHECK(r.source == asset::AssetSource::Local);

    // 개인 경로가 이 PC 에 없으면 공개 대체물로 내려간다
    local["characters/x"] = p.Path("private/none.vrm");
    ALICE_CHECK(asset::ResolveAssetRef("characters/x", roots).source == asset::AssetSource::Public);

    // 점이 있으면 콘텐츠 루트 기준 파일
    r = asset::ResolveAssetRef("Assets/characters/x.glb", roots);
    ALICE_CHECK(r.source == asset::AssetSource::Direct);

    ALICE_CHECK(!asset::ResolveAssetRef("characters/nobody", roots));
}

ALICE_TEST(AssetRef, ResolveNeverLeavesTheContentRoot) {
    // 해석 함수는 검증 안 된 입력도 받는다(에디터·도구). 콘텐츠 루트 밖의 실재 파일이라도 풀지 않는다.
    TempProject p;
    ALICE_ASSERT(fs::WriteBinaryFile(U8(p.root / "secret.glb"), {'g', 'l', 'T', 'F', 2, 0, 0, 0, 12, 0, 0, 0}).IsOk(),
                 "fixture");
    const std::string outside = U8(p.root / "secret.glb");
    ALICE_REQUIRE(fs::IsFile(outside));
    asset::AssetRoots roots{p.Path(), nullptr};
    ALICE_CHECK(!asset::ResolveAssetRef("../secret.glb", roots));
    ALICE_CHECK(!asset::ResolveAssetRef("Assets/../../secret.glb", roots));
    // 루트가 비면 Join 이 절대 경로를 그대로 돌려준다 — 그래도 풀지 않는다.
    asset::AssetRoots bare{"", nullptr};
    ALICE_CHECK_MSG(!asset::ResolveAssetRef(outside, bare), outside);

    ALICE_CHECK(asset::IsContentRelativeRef("meshes/plane.glb"));
    ALICE_CHECK(asset::IsContentRelativeRef("characters/guest"));
    ALICE_CHECK(asset::IsContentRelativeRef("a..b/c.yaml"));   // '..' 조각이 아니다
    ALICE_CHECK(!asset::IsContentRelativeRef(""));
    ALICE_CHECK(!asset::IsContentRelativeRef("/etc/model.glb"));
    ALICE_CHECK(!asset::IsContentRelativeRef("C:/Users/me/model.glb"));
    ALICE_CHECK(!asset::IsContentRelativeRef("meshes\\plane.glb"));
    ALICE_CHECK(!asset::IsContentRelativeRef(".."));
    ALICE_CHECK(!asset::IsContentRelativeRef("a/../../b.glb"));
}

// ── 문서 안의 참조 ──────────────────────────────────────────────────────────

ALICE_TEST(AssetRef, CollectSeesFieldsAndVerbArguments) {
    doc::Document d;
    DiagnosticBag bag;
    ALICE_REQUIRE(doc::ParseDocument(
        "schema: alice/scene/1\nname: S\npreload: [sounds/a.sound.yaml]\nactors:\n"
        "  - name: A\n    behaviors: [behaviors/b.behavior.yaml]\n    components:\n"
        "      mesh: { asset: characters/x, fallback: Fig, materials: [materials/m.material.yaml] }\n",
        doc::Syntax::Yaml, "mem.yaml", d, bag));
    const schema::Registry& reg = schema::Registry::Global();
    auto sites = asset::CollectAssetRefs(d.root, *reg.Find("alice/scene/1"), reg, &verbs::VerbRegistry::Global());
    ALICE_REQUIRE_MSG(sites.size() == 4u, std::to_string(sites.size()));
    ALICE_CHECK_STR(sites[0].ref, "sounds/a.sound.yaml");
    ALICE_CHECK_STR(sites[0].path, "preload[0]");
    ALICE_CHECK_STR(sites[1].path, "actors[0].behaviors[0]");
    ALICE_CHECK_STR(sites[2].path, "actors[0].components.mesh.asset");
    ALICE_CHECK(sites[2].hasFallback);
    ALICE_CHECK(!sites[3].hasFallback);   // materials 는 fallback 이 대신하지 않는다
    for (const auto& s : sites) ALICE_CHECK(s.kind == asset::AssetRefKind::Load);

    doc::Document b;
    ALICE_REQUIRE(doc::ParseDocument("schema: alice/behavior/1\nname: B\nrules:\n  - when: \"true\"\n    do:\n"
                                     "      - audio.play: { sound: sounds/a.sound.yaml }\n",
                                     doc::Syntax::Yaml, "b.yaml", b, bag));
    sites = asset::CollectAssetRefs(b.root, *reg.Find("alice/behavior/1"), reg, &verbs::VerbRegistry::Global());
    ALICE_REQUIRE(sites.size() == 1u);
    ALICE_CHECK(sites[0].kind == asset::AssetRefKind::Runtime);
    ALICE_CHECK_STR(sites[0].path, "rules[0].do[0].audio.play.sound");
}

// ── 검사: 없는 애셋 ─────────────────────────────────────────────────────────

ALICE_TEST(AssetRefCheck, MissingAssetDiagnosticHasCodeMarkAndSuggestion) {
    // 진단 품질 테스트: 코드·심각도·파일·줄·열·문서 경로·힌트(가장 비슷한 실재 파일)가 다 맞아야 한다.
    TempProject p;
    p.Write("sounds/jump.sound.yaml", "schema: alice/sound/1\nname: Jump\nvariations:\n"
                                      "  - synth: { freq: [440, 880] }\n");
    p.Write("scenes/main.scene.yaml", std::string(kScene) +
                                          "preload:\n"
                                          "  - sounds/jupm.sound.yaml\n");
    const DiagnosticBag bag = CheckTree(p.Path());
    ALICE_REQUIRE_MSG(Count(bag, "asset.ref.missing") == 1u, bag.ToPretty());
    const Diagnostic& d = *First(bag, "asset.ref.missing");
    ALICE_CHECK(d.severity == Severity::Error);
    ALICE_CHECK(d.file.ends_with("scenes/main.scene.yaml"));
    ALICE_CHECK_EQ(d.mark.line, 4u);
    ALICE_CHECK_EQ(d.mark.column, 5u);
    ALICE_CHECK_STR(d.path, "preload[0]");
    ALICE_CHECK_STR(d.snippet, "  - sounds/jupm.sound.yaml");
    ALICE_CHECK_MSG(d.hint.find("'sounds/jump.sound.yaml'") != std::string::npos, d.hint);
    ALICE_CHECK_MSG(d.hint.find("콘텐츠 루트") != std::string::npos, d.hint);
}

ALICE_TEST(AssetRefCheck, DocumentRelativePathSuggestsTheRootRelativeOne) {
    // 기준점을 문서 폴더로 착각한 경우 — 실재 파일을 콘텐츠 루트 기준으로 고쳐 적게 한다.
    TempProject p;
    p.Write("scenes/b.behavior.yaml", "schema: alice/behavior/1\nname: B\nrules:\n  - when: \"true\"\n    do:\n"
                                      "      - log.write: { message: hi }\n");
    p.Write("scenes/main.scene.yaml", std::string(kScene) + "actors:\n  - name: A\n    behaviors: [b.behavior.yaml]\n");
    const DiagnosticBag bag = CheckTree(p.Path());
    const Diagnostic* d = First(bag, "asset.ref.missing");
    ALICE_REQUIRE_MSG(d != nullptr, bag.ToPretty());
    ALICE_CHECK_MSG(d->hint.find("'scenes/b.behavior.yaml'") != std::string::npos, d->hint);
}

ALICE_TEST(AssetRefCheck, CaseMismatchIsMissingOnEveryPlatform) {
    // Windows 파일시스템은 대소문자를 무시하지만 Linux CI 는 아니다. 검사는 어디서나 같은 답을 낸다.
    TempProject p;
    p.Write("sounds/Jump.sound.yaml", "schema: alice/sound/1\nname: Jump\nvariations:\n"
                                      "  - synth: { freq: [440, 880] }\n");
    p.Write("scenes/main.scene.yaml", std::string(kScene) + "preload: [sounds/jump.sound.yaml]\n");
    const DiagnosticBag bag = CheckTree(p.Path());
    const Diagnostic* d = First(bag, "asset.ref.missing");
    ALICE_REQUIRE_MSG(d != nullptr, bag.ToPretty());
    ALICE_CHECK_MSG(d->hint.find("'sounds/Jump.sound.yaml'") != std::string::npos, d->hint);
}

ALICE_TEST(AssetRefCheck, VerbArgumentsAreCheckedToo) {
    TempProject p;
    p.Write("behaviors/b.behavior.yaml", "schema: alice/behavior/1\nname: B\nrules:\n  - when: \"true\"\n    do:\n"
                                         "      - audio.play: { sound: sounds/ghost.sound.yaml }\n");
    p.Write("scenes/main.scene.yaml", std::string(kScene) + "actors:\n  - name: A\n    behaviors: [behaviors/b.behavior.yaml]\n");
    const DiagnosticBag bag = CheckTree(p.Path());
    const Diagnostic* d = First(bag, "asset.ref.missing");
    ALICE_REQUIRE_MSG(d != nullptr, bag.ToPretty());
    ALICE_CHECK(d->file.ends_with("behaviors/b.behavior.yaml"));
    ALICE_CHECK_EQ(d->mark.line, 6u);
    ALICE_CHECK(!d->hint.empty());
}

ALICE_TEST(AssetRefCheck, FallbackAndPendingAreNotesNotErrors) {
    TempProject p("pendingAssets: [meshes/later.mesh]\n");
    p.Write("scenes/main.scene.yaml", std::string(kScene) +
                                          "actors:\n  - name: Server\n    components:\n"
                                          "      mesh: { asset: characters/server, fallback: Fig }\n"
                                          "    children:\n      - name: Fig\n        components:\n"
                                          "          primitive: { shape: cube }\n"
                                          "  - name: Crate\n    components:\n      mesh: { asset: meshes/later.mesh }\n");
    const DiagnosticBag bag = CheckTree(p.Path());
    ALICE_CHECK_MSG(!bag.HasErrors(), bag.ToPretty());
    ALICE_CHECK_EQ(Count(bag, "asset.ref.fallback"), 1u);
    ALICE_CHECK_EQ(Count(bag, "asset.ref.pending"), 1u);
    for (const Diagnostic& d : bag.Items()) ALICE_CHECK_MSG(!d.hint.empty(), d.code);
}

ALICE_TEST(AssetRefCheck, PublicFallbackPassesWithoutLocalAssets) {
    // CI 에는 LocalAssets.yaml 이 없다. 공개 대체물이 있으면 그것으로 통과해야 한다.
    TempProject p;
    p.WriteGlb("Assets/characters/guest.vrm");
    p.Write("scenes/main.scene.yaml", std::string(kScene) +
                                          "actors:\n  - name: G\n    components:\n      mesh: { asset: characters/guest }\n");
    const DiagnosticBag bag = CheckTree(p.Path());
    ALICE_CHECK_MSG(bag.Empty(), bag.ToPretty());
}

ALICE_TEST(AssetRefCheck, LocalAssetsAreUsedAndTheirPathsNeverPrinted) {
    TempProject p;
    p.Write("scenes/main.scene.yaml", std::string(kScene) +
                                          "actors:\n  - name: G\n    components:\n      mesh: { asset: characters/me }\n");
    p.Write("secret-place/me.vrm", "version https://git-lfs.github.com/spec/v1\n");   // 있지만 GLB 가 아니다
    p.WriteLocalAssets("schema: alice/local-assets/1\nroots: { mine: \"" + p.Path() +
                       "\" }\nassets:\n  characters/me: \"{mine}/secret-place/me.vrm\"\n");
    DiagnosticBag bag = CheckTree(p.Path());
    const Diagnostic* d = First(bag, "asset.ref.unreadable");
    ALICE_REQUIRE_MSG(d != nullptr, bag.ToPretty());
    ALICE_CHECK(d->message.find("secret-place") == std::string::npos);
    ALICE_CHECK(d->hint.find("secret-place") == std::string::npos);
    ALICE_CHECK(!d->hint.empty());

    p.WriteGlb("secret-place/me.vrm");
    bag = CheckTree(p.Path());
    ALICE_CHECK_MSG(bag.Empty(), bag.ToPretty());
}

ALICE_TEST(AssetRefCheck, UnreadablePublicModelIsAnError) {
    TempProject p;
    p.Write("Assets/characters/x.glb", "version https://git-lfs.github.com/spec/v1\n");
    p.Write("scenes/main.scene.yaml", std::string(kScene) +
                                          "actors:\n  - name: X\n    components:\n      mesh: { asset: characters/x }\n");
    const DiagnosticBag bag = CheckTree(p.Path());
    const Diagnostic* d = First(bag, "asset.ref.unreadable");
    ALICE_REQUIRE_MSG(d != nullptr, bag.ToPretty());
    ALICE_CHECK(d->severity == Severity::Error);
    ALICE_CHECK(!d->hint.empty());
}

ALICE_TEST(AssetRefCheck, DocumentOutsideAProjectWarnsOnce) {
    TempProject p;
    const std::string lone = p.RootPath() + "/lone.scene.yaml";
    ALICE_REQUIRE(fs::WriteTextFile(lone, std::string(kScene) + "preload: [a/b.yaml, c/d.yaml]\n").IsOk());
    doc::Document d;
    DiagnosticBag bag;
    ALICE_REQUIRE(doc::LoadDocument(lone, d, bag));
    asset::AssetRefChecker checker(schema::Registry::Global(), verbs::VerbRegistry::Global());
    checker.CheckDocument(lone, d, bag);
    ALICE_CHECK_EQ(Count(bag, "asset.ref.no_project"), 1u);
    ALICE_CHECK(!bag.HasErrors());
}

// ── 검사: 순환 ──────────────────────────────────────────────────────────────

ALICE_TEST(AssetRefCheck, PreloadCycleIsAnErrorAtTheClosingReference) {
    TempProject p;
    p.Write("scenes/a.scene.yaml", std::string(kScene) + "preload: [scenes/b.scene.yaml]\n");
    p.Write("scenes/b.scene.yaml", std::string(kScene) + "preload:\n  - scenes/a.scene.yaml\n");
    p.Write("scenes/main.scene.yaml", kScene);
    const DiagnosticBag bag = CheckTree(p.Path());
    ALICE_REQUIRE_MSG(Count(bag, "asset.ref.cycle") == 1u, bag.ToPretty());   // 고리 하나는 한 번만
    const Diagnostic& d = *First(bag, "asset.ref.cycle");
    ALICE_CHECK(d.severity == Severity::Error);
    // a 에서 출발해 b 를 거쳐 a 로 돌아오는 참조(b 의 4번째 줄)가 고리를 닫는다.
    ALICE_CHECK(d.file.ends_with("scenes/b.scene.yaml"));
    ALICE_CHECK_EQ(d.mark.line, 4u);
    ALICE_CHECK_STR(d.path, "preload[0]");
    ALICE_CHECK_STR(d.snippet, "  - scenes/a.scene.yaml");
    ALICE_CHECK_MSG(d.message.find("scenes/a.scene.yaml → scenes/b.scene.yaml → scenes/a.scene.yaml") != std::string::npos,
                    d.message);
    ALICE_CHECK(d.hint.find("scene.load") != std::string::npos);
}

ALICE_TEST(AssetRefCheck, SelfPreloadIsACycle) {
    TempProject p;
    p.Write("scenes/main.scene.yaml", std::string(kScene) + "preload: [scenes/main.scene.yaml]\n");
    const DiagnosticBag bag = CheckTree(p.Path());
    ALICE_CHECK_EQ(Count(bag, "asset.ref.cycle"), 1u);
}

ALICE_TEST(AssetRefCheck, DiamondIsNotACycle) {
    // a → b → d, a → c → d. d 에 두 번 닿지만 고리는 없다. "이미 본 문서" 와 "지금 경로 위의 문서" 를
    // 하나로 다루면 두 번째 길에서 d 를 고리로 오인한다.
    TempProject p;
    p.Write("scenes/a.scene.yaml", std::string(kScene) + "preload: [scenes/b.scene.yaml, scenes/c.scene.yaml]\n");
    p.Write("scenes/b.scene.yaml", std::string(kScene) + "preload: [scenes/d.scene.yaml]\n");
    p.Write("scenes/c.scene.yaml", std::string(kScene) + "preload: [scenes/d.scene.yaml]\n");
    p.Write("scenes/d.scene.yaml", kScene);
    p.Write("scenes/main.scene.yaml", std::string(kScene) + "preload: [scenes/a.scene.yaml, scenes/d.scene.yaml]\n");
    const DiagnosticBag bag = CheckTree(p.Path());
    ALICE_CHECK_MSG(bag.Empty(), bag.ToPretty());
}

ALICE_TEST(AssetRefCheck, KoreanPathsResolveAndSuggest) {
    // 한글 폴더·파일 이름. Windows 에서 path(std::string) 은 ANSI 로 읽혀 한글이 깨진다 — 해석·정규화·
    // 목록이 전부 UTF-8 로 같은 문자열을 내야 있는 파일을 있다고 하고, 오타에 실재 이름을 제안한다.
    TempProject p;
    p.Write("장면/보조.scene.yaml", kScene);
    p.Write("scenes/main.scene.yaml", std::string(kScene) + "preload: [장면/보조.scene.yaml]\n");
    DiagnosticBag bag = CheckTree(p.Path());
    ALICE_CHECK_MSG(bag.Empty(), bag.ToPretty());

    p.Write("scenes/main.scene.yaml", std::string(kScene) + "preload: [장면/보죠.scene.yaml]\n");
    bag = CheckTree(p.Path());
    const Diagnostic* d = First(bag, "asset.ref.missing");
    ALICE_REQUIRE_MSG(d != nullptr, bag.ToPretty());
    ALICE_CHECK_MSG(d->hint.find("'장면/보조.scene.yaml'") != std::string::npos, d->hint);
}

ALICE_TEST(AssetRefCheck, CycleThroughAnUncheckedDocumentIsFound) {
    // 문서 하나만 검사해도 그 문서가 불러오는 것들을 따라가 고리를 찾는다.
    TempProject p;
    p.Write("scenes/a.scene.yaml", std::string(kScene) + "preload: [scenes/b.scene.yaml]\n");
    p.Write("scenes/b.scene.yaml", std::string(kScene) + "preload: [scenes/a.scene.yaml]\n");
    doc::Document d;
    DiagnosticBag bag;
    ALICE_REQUIRE(doc::LoadDocument(p.Path("scenes/a.scene.yaml"), d, bag));
    asset::AssetRefChecker checker(schema::Registry::Global(), verbs::VerbRegistry::Global());
    checker.CheckDocument(p.Path("scenes/a.scene.yaml"), d, bag);
    checker.CheckCycles(bag);
    ALICE_CHECK_EQ(Count(bag, "asset.ref.cycle"), 1u);
}

ALICE_TEST(AssetRefCheck, SceneLoadBackToItselfIsNotACycle) {
    // FirstLight 처럼 behavior 가 scene.load 로 자기 씬을 다시 여는 것은 실행 중 전환이다.
    TempProject p;
    p.Write("behaviors/b.behavior.yaml", "schema: alice/behavior/1\nname: B\nrules:\n  - when: \"true\"\n    do:\n"
                                         "      - scene.load: { scene: scenes/main.scene.yaml }\n");
    p.Write("scenes/main.scene.yaml", std::string(kScene) + "actors:\n  - name: A\n    behaviors: [behaviors/b.behavior.yaml]\n");
    const DiagnosticBag bag = CheckTree(p.Path());
    ALICE_CHECK_MSG(bag.Empty(), bag.ToPretty());
}

// ── 저장소의 콘텐츠 ─────────────────────────────────────────────────────────

ALICE_TEST(AssetRefCheck, RepositoryContentHasNoMissingAssets) {
    // CI 와 같은 조건(LocalAssets.yaml 없음 가정)에서 Samples·Games 가 오류 없이 통과해야 한다.
    // FirstLight 의 미디어는 pendingAssets 로, PuddingBrake 의 개인 직원 모델은 fallback 으로 참고만 난다.
    for (const char* sub : {"Samples", "Games"}) {
        const DiagnosticBag bag = CheckTree(fs::Join(ALICE_REPO_DIR, sub));
        ALICE_CHECK_MSG(!bag.HasErrors(), bag.ToPretty());
    }
    const DiagnosticBag first = CheckTree(fs::Join(ALICE_REPO_DIR, "Samples/FirstLight"));
    ALICE_CHECK_EQ(Count(first, "asset.ref.missing"), 0u);
    ALICE_CHECK(Count(first, "asset.ref.pending") > 0u);
}
