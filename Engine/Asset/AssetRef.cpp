// SPDX-License-Identifier: MIT
// 애셋 참조 해석과 검사. 규칙의 이유는 AssetRef.h 머리와 Docs/ASSET_PIPELINE.md 에 있다.
#include "Asset/AssetRef.h"

#include "Asset/Gltf.h"
#include "Doc/Document.h"
#include "Foundation/FileSystem.h"
#include "Foundation/StringUtil.h"
#include "Schema/Registry.h"
#include "Schema/Schema.h"
#include "Schema/Validator.h"
#include "Verbs/Verb.h"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <set>

namespace alice::asset {
namespace {

using doc::Value;

constexpr std::string_view kProjectSchema = "alice/project/1";
constexpr std::string_view kLocalAssetsSchema = "alice/local-assets/1";

bool IsAbsolute(std::string_view p) {
    return (!p.empty() && p.front() == '/') || (p.size() >= 2 && p[1] == ':');
}

/// "a/./b/../c" → "a/c". 그래프의 열쇠다 — 같은 파일을 가리키는 두 표기가 같은 문자열이 되어야
/// 순환을 찾는다. 파일시스템을 묻지 않는다(없는 파일도 이름은 정규화한다).
std::string LexicalNormal(std::string_view p) {
    const std::u8string_view u(reinterpret_cast<const char8_t*>(p.data()), p.size());
    const std::u8string n = std::filesystem::path(u).lexically_normal().generic_u8string();
    std::string out(reinterpret_cast<const char*>(n.data()), n.size());
    if (out.size() > 1 && out.back() == '/' && !(out.size() == 3 && out[1] == ':')) out.pop_back();
    return out.empty() ? std::string(".") : out;
}

/// root 아래의 file 을 root 기준 상대 경로로. root 밖이면 빈 문자열.
std::string RelativeTo(const std::string& root, const std::string& file) {
    const std::string r = LexicalNormal(root);
    const std::string f = LexicalNormal(file);
    if (r == ".") return (IsAbsolute(f) || f.starts_with("..")) ? std::string{} : f;
    if (f.size() > r.size() && f.compare(0, r.size(), r) == 0 && f[r.size()] == '/') return f.substr(r.size() + 1);
    return {};
}

bool IsModelFile(std::string_view path) {
    const std::string ext = fs::Extension(std::string(path));
    return ext == ".glb" || ext == ".vrm";
}

bool IsDocumentFile(std::string_view path) {
    const std::string ext = fs::Extension(std::string(path));
    return ext == ".yaml" || ext == ".yml" || ext == ".json";
}

std::string JoinPath(const std::string& base, std::string_view key) {
    return base.empty() ? std::string(key) : base + "." + std::string(key);
}

// ── 스키마를 따라 asset-path 문자열을 모은다 ──────────────────────────────────
class RefCollector {
public:
    RefCollector(const schema::Registry& schemas, const verbs::VerbRegistry* verbs) : m_schemas(schemas), m_verbs(verbs) {}

    void Walk(const Value& v, const schema::Schema& s, const std::string& path, AssetRefKind kind, bool fallback) {
        using schema::Type;
        switch (s.type) {
            case Type::Ref:
                if (schema::SchemaPtr target = m_schemas.Find(s.refId)) Walk(v, *target, path, kind, fallback);
                return;
            case Type::Union:
                // 검증기가 받아들인 첫 옵션을 따라간다. 검증을 통과한 문서만 오므로 하나는 맞는다.
                for (const schema::SchemaPtr& option : s.options) {
                    DiagnosticBag scratch;
                    if (option && schema::Validate(v, *option, m_schemas, scratch)) {
                        Walk(v, *option, path, kind, fallback);
                        return;
                    }
                }
                return;
            case Type::String:
                if (s.format == schema::TextFormat::AssetPath && v.IsString() && !v.AsString().empty()) {
                    out.push_back({v.AsString(), v.mark, path, kind, fallback});
                }
                return;
            case Type::Seq:
                if (!v.IsSeq() || !s.items) return;
                for (usize i = 0; i < v.Size(); ++i) {
                    Walk(v.At(i), *s.items, path + "[" + std::to_string(i) + "]", kind, false);
                }
                return;
            case Type::Map: WalkMap(v, s, path, kind); return;
            default: return;
        }
    }

    std::vector<AssetRefSite> out;

private:
    void WalkMap(const Value& v, const schema::Schema& s, const std::string& path, AssetRefKind kind) {
        if (!v.IsMap()) return;
        // 같은 맵의 fallback 은 "이 애셋이 없을 때 대신 그릴 것" 이다(mesh.fallback). 그 맵의 참조만 선택적이 된다.
        const Value* fb = v.Find("fallback");
        const bool hasFallback = fb && fb->IsString() && !fb->AsString().empty();
        for (const doc::MapEntry& e : v.Entries()) {
            const std::string at = JoinPath(path, e.key);
            if (const schema::Field* f = s.FindField(e.key); f && f->type) {
                Walk(e.value, *f->type, at, kind, hasFallback);
                continue;
            }
            if (!s.additionalFields) continue;
            if (s.additionalFieldType) {
                Walk(e.value, *s.additionalFieldType, at, kind, false);
                continue;
            }
            // 타입 없는 열린 맵 = 동작({ "<동사>": {인자} }). 인자 스키마는 동사가 갖는다.
            // 동사 인자는 실행 중에 쓰이므로 Runtime — 순환 검사에서 빠진다(scene.load 로 자기 씬을 다시 여는 건 정상).
            if (!m_verbs || v.Size() != 1) continue;
            if (const verbs::Verb* verb = m_verbs->Find(e.key); verb && verb->args) {
                Walk(e.value, *verb->args, at, AssetRefKind::Runtime, false);
            }
        }
    }

    const schema::Registry&    m_schemas;
    const verbs::VerbRegistry* m_verbs;
};

} // namespace

// ── 기준점 ──────────────────────────────────────────────────────────────────

std::string ContentRootOf(const std::string& projectDir, const doc::Value& projectRoot) {
    const Value* cr = projectRoot.Find("contentRoot");
    const std::string sub = (cr && cr->IsString()) ? cr->AsString() : std::string(kDefaultContentRoot);
    return fs::Join(projectDir, sub);
}

std::string FindProjectDir(const std::string& documentPath) {
    const std::string start = LexicalNormal(documentPath);
    const bool relative = !IsAbsolute(start);
    std::string dir = fs::ParentPath(start);
    // 깊이 제한은 심볼릭 링크 고리 같은 사고에 대한 보험이다. 실제 폴더는 이만큼 깊지 않다.
    for (int depth = 0; depth < 128; ++depth) {
        if (dir.empty()) {
            // 상대 경로가 끝까지 올라왔으면 현재 폴더가 마지막 후보다. 절대 경로면 루트를 지났다.
            return (relative && fs::IsFile("project.yaml")) ? std::string(".") : std::string{};
        }
        if (fs::IsFile(fs::Join(dir, "project.yaml"))) return dir;
        const std::string up = fs::ParentPath(dir);
        if (up == dir) return {};
        dir = up;
    }
    return {};
}

std::string LocalAssetsPathFor(const std::string& projectDir) {
    // "." 의 부모는 ".." 다. ParentPath 는 이름만 자르므로 정규화한 뒤 계산한다.
    const std::string dir = LexicalNormal(projectDir);
    const std::string parent = (dir == ".") ? std::string("..") : fs::ParentPath(dir);
    return fs::Join(parent.empty() ? std::string(".") : parent, "LocalAssets.yaml");
}

std::map<std::string, std::string> ExpandLocalAssets(const doc::Value& root) {
    std::map<std::string, std::string> roots;
    if (const Value* r = root.Find("roots")) {
        for (const doc::MapEntry& e : r->Entries()) roots[e.key] = e.value.AsString();
    }
    std::map<std::string, std::string> out;
    if (const Value* a = root.Find("assets")) {
        for (const doc::MapEntry& e : a->Entries()) {
            std::string p = e.value.AsString();
            for (const auto& [k, v] : roots) {
                const std::string token = "{" + k + "}";
                // 치환한 값 안에 같은 토큰이 다시 있어도 끝나게, 치환한 자리 뒤에서 이어 찾는다.
                for (usize at = p.find(token); at != std::string::npos; at = p.find(token, at + v.size())) {
                    p.replace(at, token.size(), v);
                }
            }
            out[e.key] = p;
        }
    }
    return out;
}

// ── 해석 ────────────────────────────────────────────────────────────────────

bool IsContentRelativeRef(std::string_view ref) noexcept {
    if (ref.empty() || ref.front() == '/') return false;
    if (ref.find('\\') != std::string_view::npos || ref.find(':') != std::string_view::npos) return false;
    for (usize start = 0; start <= ref.size();) {
        const usize slash = ref.find('/', start);
        const usize end = slash == std::string_view::npos ? ref.size() : slash;
        if (ref.substr(start, end - start) == "..") return false;
        start = end + 1;
    }
    return true;
}

const char* ToString(AssetSource source) noexcept {
    switch (source) {
        case AssetSource::Missing: return "missing";
        case AssetSource::Direct:  return "direct";
        case AssetSource::Local:   return "local";
        case AssetSource::Public:  return "public";
    }
    return "?";
}

ResolvedAsset ResolveAssetRef(std::string_view ref, const AssetRoots& roots, const AssetUsable& usable) {
    // 콘텐츠 루트를 벗어나는 참조는 풀지 않는다. 스키마의 asset-path 형식 검사가 먼저 막지만, 이 함수는
    // 검증을 거치지 않은 입력(에디터·도구·후속 호출자)도 받는다. 루트가 비어 있으면 Join 이 'C:/…', '/…' 를
    // 그대로 돌려주므로, 기준점 규칙은 호출자가 아니라 여기서 지킨다.
    if (!IsContentRelativeRef(ref)) return {};
    auto ok = [&](const std::string& path, AssetSource source) {
        return usable ? usable(path, source) : fs::IsFile(path);
    };
    const std::string name(ref);
    // 1) 확장자가 있으면 파일 경로다. 논리 이름(characters/guest)에는 점이 없다.
    if (name.find('.') != std::string::npos) {
        const std::string direct = fs::Join(roots.contentRoot, name);
        if (ok(direct, AssetSource::Direct)) return {AssetSource::Direct, direct};
    }
    // 2) 그 PC 의 개인 애셋. 공개 대체물보다 먼저 — 같은 게임이 이 PC 에서는 원본으로 돈다.
    if (roots.local) {
        if (auto it = roots.local->find(name); it != roots.local->end() && ok(it->second, AssetSource::Local)) {
            return {AssetSource::Local, it->second};
        }
    }
    // 3) 공개 대체물. 저장소에 CREDITS.md 와 함께 들어 있는 것.
    for (std::string_view ext : kPublicModelExtensions) {
        const std::string pub = fs::Join(roots.contentRoot, "Assets/" + name + std::string(ext));
        if (ok(pub, AssetSource::Public)) return {AssetSource::Public, pub};
    }
    return {};
}

std::vector<AssetRefSite> CollectAssetRefs(const doc::Value& root, const schema::Schema& schema,
                                           const schema::Registry& schemas, const verbs::VerbRegistry* verbs) {
    RefCollector c(schemas, verbs);
    c.Walk(root, schema, {}, AssetRefKind::Load, false);
    return std::move(c.out);
}

// ── 검사 ────────────────────────────────────────────────────────────────────

struct AssetRefChecker::Impl {
    struct Project {
        bool                               ok = false;
        std::string                        contentRoot;   ///< 정규화한 콘텐츠 루트
        std::map<std::string, std::string> local;
        std::set<std::string>              pending;
        std::set<std::string>              files;         ///< 콘텐츠 루트 기준, 대소문자 그대로
        std::vector<std::string>           fileList;      ///< 제안 후보(정렬됨)
        std::vector<std::string>           fileNames;     ///< fileList 의 파일 이름만, 같은 순서. 한 번만 만든다
        std::vector<std::string>           logicalNames;  ///< 공개 모델 이름 + LocalAssets 의 키
    };

    struct Edge {
        std::string to;           ///< 정규화한 대상 문서
        std::string contentRoot;  ///< 출발 문서의 콘텐츠 루트 — 순환을 짧게 보여줄 때 쓴다
        Mark        mark;
        std::string fieldPath;
    };

    struct Rejected {
        AssetSource source;
        std::string message;
        std::string hint;
    };

    const schema::Registry&    schemas;
    const verbs::VerbRegistry& verbs;
    std::map<std::string, Project>           projects;   ///< 프로젝트 폴더 → 문맥
    std::map<std::string, std::vector<Edge>> edges;      ///< 정규화한 문서 → 불러오기 참조
    std::map<std::string, std::string>       display;    ///< 정규화한 문서 → 진단에 쓸 경로
    std::map<std::string, std::string>       texts;      ///< 정규화한 문서 → 원문(스니펫용)
    std::set<std::string>                    walked;

    Impl(const schema::Registry& s, const verbs::VerbRegistry& v) : schemas(s), verbs(v) {}

    Project* ProjectFor(const std::string& documentPath) {
        const std::string dir = FindProjectDir(documentPath);
        if (dir.empty()) return nullptr;
        auto [it, inserted] = projects.try_emplace(LexicalNormal(dir));
        Project& p = it->second;
        if (!inserted) return p.ok ? &p : nullptr;

        doc::Document pd;
        DiagnosticBag scratch;   // project.yaml 자체의 오류는 그 문서를 검사할 때 나온다
        if (!doc::LoadDocument(fs::Join(dir, "project.yaml"), pd, scratch) || pd.SchemaId() != kProjectSchema) return nullptr;
        p.ok = true;
        p.contentRoot = LexicalNormal(ContentRootOf(dir, pd.root));
        if (const Value* pending = pd.root.Find("pendingAssets"); pending && pending->IsSeq()) {
            for (usize i = 0; i < pending->Size(); ++i) {
                if (pending->At(i).IsString()) p.pending.insert(pending->At(i).AsString());
            }
        }
        LoadLocal(dir, p);
        for (const std::string& f : fs::ListFiles(p.contentRoot, {}, true)) {
            const std::string rel = RelativeTo(p.contentRoot, f);
            if (rel.empty()) continue;
            p.files.insert(rel);
            p.fileList.push_back(rel);
            if (rel.starts_with("Assets/") && IsModelFile(rel)) {
                const std::string logical = rel.substr(7, rel.size() - 7 - fs::Extension(rel).size());
                p.logicalNames.push_back(logical);
            }
        }
        std::sort(p.fileList.begin(), p.fileList.end());
        p.fileNames.reserve(p.fileList.size());
        for (const std::string& f : p.fileList) p.fileNames.push_back(fs::FileName(f));
        for (const auto& [k, _] : p.local) p.logicalNames.push_back(k);
        return &p;
    }

    void LoadLocal(const std::string& projectDir, Project& p) {
        const std::string path = LocalAssetsPathFor(projectDir);
        if (!fs::IsFile(path)) return;   // CI·다른 PC: 개인 애셋 없음. 공개 대체물로 판정한다
        doc::Document d;
        DiagnosticBag scratch;
        if (!doc::LoadDocument(path, d, scratch) || d.SchemaId() != kLocalAssetsSchema) return;
        schema::SchemaPtr s = schemas.Find(kLocalAssetsSchema);
        if (!s || !schema::Validate(d.root, *s, schemas, scratch)) return;
        p.local = ExpandLocalAssets(d.root);
    }

    /// 판정은 실행기와 같은 ResolveAssetRef 로 한다. 다른 점은 "있다" 의 뜻뿐이다:
    /// 콘텐츠 루트 안은 대소문자까지 같아야 한다(Windows 에서만 돌고 Linux CI 에서 깨지는 일을 막는다).
    ResolvedAsset Resolve(const std::string& ref, const Project& p, std::vector<Rejected>& rejected) const {
        AssetRoots roots{p.contentRoot, &p.local};
        return ResolveAssetRef(ref, roots, [&](const std::string& path, AssetSource source) {
            if (source == AssetSource::Local) {
                if (!fs::IsFile(path)) return false;
            } else if (!p.files.count(RelativeTo(p.contentRoot, path))) {
                return false;
            }
            if (IsModelFile(path)) {
                if (Status s = ProbeGlb(path); !s) {
                    rejected.push_back({source, s.Error().message, s.Error().hint});
                    return false;
                }
            }
            return true;
        });
    }

    /// 없는 참조에 붙일 "가장 비슷한 실재 파일". 셋을 차례로 본다.
    ///   1) 문서 폴더 기준으로는 있다 — 기준점을 착각한 가장 흔한 실수
    ///   2) 콘텐츠 루트 전체에서 편집 거리가 가까운 경로(논리 이름이면 논리 이름 중에서)
    ///   3) 파일 이름만 가까운 것 — 폴더를 잘못 적은 경우
    std::string Suggest(const std::string& ref, const std::string& documentPath, const Project& p) const {
        const bool logical = ref.find('.') == std::string::npos;
        if (!logical) {
            const std::string beside = RelativeTo(p.contentRoot, fs::Join(fs::ParentPath(LexicalNormal(documentPath)), ref));
            if (!beside.empty() && p.files.count(beside)) return beside;
        }
        if (logical) return ClosestMatch(ref, p.logicalNames);
        if (std::string near = ClosestMatch(ref, p.fileList); !near.empty()) return near;
        const std::string nearName = ClosestMatch(fs::FileName(ref), p.fileNames);
        if (nearName.empty()) return {};
        for (usize i = 0; i < p.fileNames.size(); ++i) {
            if (p.fileNames[i] == nearName) return p.fileList[i];
        }
        return {};
    }

    /// 문서 하나를 훑는다. bag 이 null 이면 순환 검사용으로 간선만 모은다(검사 대상이 아닌 문서).
    void Visit(const std::string& path, const doc::Document& document, DiagnosticBag* bag) {
        const std::string key = LexicalNormal(path);
        walked.insert(key);
        if (bag) display[key] = path;
        texts[key] = document.text;
        edges.try_emplace(key);

        const std::string id = document.SchemaId();
        schema::SchemaPtr s = schemas.Find(id);
        if (!s) return;
        const std::vector<AssetRefSite> sites = CollectAssetRefs(document.root, *s, schemas, &verbs);
        if (sites.empty()) return;

        Project* p = ProjectFor(path);
        if (!p) {
            if (!bag) return;
            Diagnostic& d = bag->Warning("asset.ref.no_project",
                                         "위쪽 폴더에 project.yaml 이 없어 애셋 참조의 기준점을 정할 수 없다");
            d.file = path;
            d.mark = sites.front().mark;
            d.path = sites.front().path;
            d.hint = "애셋 경로는 콘텐츠 루트(project.yaml 이 있는 폴더 + contentRoot) 기준이다. "
                     "이 문서를 프로젝트 폴더 안에 두고 그 폴더를 검사하라";
            return;
        }

        const bool isProject = id == kProjectSchema;
        for (const AssetRefSite& site : sites) {
            // pendingAssets 는 "아직 없음" 의 선언이지 참조가 아니다.
            if (isProject && site.path.starts_with("pendingAssets")) continue;
            std::vector<Rejected> rejected;
            const ResolvedAsset found = Resolve(site.ref, *p, rejected);
            if (found) {
                if (site.kind == AssetRefKind::Load && IsDocumentFile(found.path)) {
                    edges[key].push_back({LexicalNormal(found.path), p->contentRoot, site.mark, site.path});
                }
                continue;
            }
            if (!bag) continue;
            Report(*bag, path, site, *p, rejected);
        }
    }

    void Report(DiagnosticBag& bag, const std::string& path, const AssetRefSite& site, const Project& p,
                const std::vector<Rejected>& rejected) const {
        const bool logical = site.ref.find('.') == std::string::npos;
        auto fill = [&](Diagnostic& d) {
            d.file = path;
            d.mark = site.mark;
            d.path = site.path;
        };
        if (!rejected.empty()) {
            // 개인 경로는 메시지에 싣지 않는다(로그·CI 출력으로 새지 않게) — 논리 이름과 출처만.
            const Rejected& r = rejected.front();
            Diagnostic& d = bag.Error("asset.ref.unreadable",
                                      r.source == AssetSource::Local
                                          ? Fmt("'{}' 의 개인 애셋 파일을 쓸 수 없다", site.ref)
                                          : Fmt("'{}' 파일을 쓸 수 없다: {}", site.ref, r.message));
            fill(d);
            d.hint = r.source == AssetSource::Local ? "LocalAssets.yaml 이 가리키는 파일을 확인하라. " + r.hint : r.hint;
            return;
        }
        if (p.pending.count(site.ref)) {
            Diagnostic& d = bag.Note("asset.ref.pending", Fmt("'{}' 는 아직 없다고 project.yaml 에 선언되어 있다", site.ref));
            fill(d);
            d.hint = "파일을 추가하면 project.yaml 의 pendingAssets 에서 지워라";
            return;
        }
        if (site.hasFallback) {
            Diagnostic& d = bag.Note("asset.ref.fallback", Fmt("'{}' 가 없어 fallback 을 그린다", site.ref));
            fill(d);
            d.hint = Fmt("이 PC 에 개인 애셋이 없는 것이면 정상이다. 공개 모델은 Assets/{}.vrm(또는 .glb)에 "
                         "CREDITS.md 와 함께 두고, 개인 모델은 LocalAssets.yaml 의 assets 에 '{}: <경로>' 를 적는다",
                         site.ref, site.ref);
            return;
        }
        Diagnostic& d = bag.Error("asset.ref.missing", Fmt("'{}' 가 가리키는 애셋이 없다", site.ref));
        fill(d);
        const std::string near = Suggest(site.ref, path, p);
        std::string hint = near.empty() ? std::string{} : Fmt("'{}' 을(를) 뜻했는가? ", near);
        if (logical) {
            hint += Fmt("논리 이름이다. 공개 모델은 Assets/{}.vrm(또는 .glb)에 CREDITS.md 와 함께 두고, "
                        "개인 모델은 LocalAssets.yaml 에 적은 뒤 같은 맵에 fallback 을 둔다",
                        site.ref);
        } else {
            hint += Fmt("경로는 이 문서의 폴더가 아니라 콘텐츠 루트 '{}' 기준이다. "
                        "아직 만들지 않은 파일이면 project.yaml 의 pendingAssets 에 적어라",
                        p.contentRoot);
        }
        d.hint = std::move(hint);
    }

    void EnsureVisited(const std::string& key) {
        if (walked.count(key)) return;
        walked.insert(key);
        doc::Document d;
        DiagnosticBag scratch;
        if (!doc::LoadDocument(key, d, scratch)) return;
        Visit(key, d, nullptr);
    }

    std::string Show(const std::string& node, const std::string& contentRoot) const {
        const std::string rel = RelativeTo(contentRoot, node);
        if (!rel.empty()) return rel;
        auto it = display.find(node);
        return it != display.end() ? it->second : node;
    }

    void CheckCycles(DiagnosticBag& bag) {
        std::vector<std::string> roots(walked.begin(), walked.end());   // set 이라 이미 정렬돼 있다
        std::map<std::string, int> color;   // 0 처음 · 1 지금 경로 위 · 2 끝남
        std::vector<std::string> stack;
        std::set<std::string> seen;

        std::function<void(const std::string&)> visit = [&](const std::string& node) {
            color[node] = 1;
            stack.push_back(node);
            EnsureVisited(node);
            const std::vector<Edge> out = edges[node];   // 사본: 아래 재귀가 edges 에 새 열쇠를 넣는다
            for (const Edge& e : out) {
                const int c = color[e.to];
                if (c == 1) {
                    ReportCycle(bag, node, e, stack, seen);
                } else if (c == 0) {
                    visit(e.to);
                }
            }
            stack.pop_back();
            color[node] = 2;
        };
        for (const std::string& r : roots) {
            if (color[r] == 0) visit(r);
        }
    }

    void ReportCycle(DiagnosticBag& bag, const std::string& from, const Edge& e, const std::vector<std::string>& stack,
                     std::set<std::string>& seen) const {
        const auto begin = std::find(stack.begin(), stack.end(), e.to);
        std::vector<std::string> ring(begin, stack.end());
        // 같은 고리를 어느 문서에서 출발해 찾았든 한 번만 보고한다.
        std::vector<std::string> canon = ring;
        std::rotate(canon.begin(), std::min_element(canon.begin(), canon.end()), canon.end());
        if (!seen.insert(Join(canon, "\n")).second) return;

        std::string chain;
        for (const std::string& n : ring) chain += Show(n, e.contentRoot) + " → ";
        chain += Show(e.to, e.contentRoot);

        auto it = display.find(from);
        Diagnostic d;
        d.severity = Severity::Error;
        d.code = "asset.ref.cycle";
        d.message = Fmt("불러오기 참조가 순환한다: {}", chain);
        d.file = it != display.end() ? it->second : from;
        d.mark = e.mark;
        d.path = e.fieldPath;
        d.hint = Fmt("'{}' 를 불러오면 다시 이 문서를 불러오게 되어 끝나지 않는다. 고리의 참조 하나를 지워라. "
                     "실행 중에 넘어가는 것이면 필드 대신 동사(scene.load 등)를 써라 — 동사 인자는 순환 검사에서 빠진다",
                     Show(e.to, e.contentRoot));
        DiagnosticBag one;
        one.Add(std::move(d));
        if (auto t = texts.find(from); t != texts.end()) one.AttachSnippets(t->second);
        bag.Append(one);
    }
};

AssetRefChecker::AssetRefChecker(const schema::Registry& schemas, const verbs::VerbRegistry& verbs)
    : m_impl(std::make_unique<Impl>(schemas, verbs)) {}

AssetRefChecker::~AssetRefChecker() = default;

void AssetRefChecker::CheckDocument(const std::string& path, const doc::Document& document, DiagnosticBag& bag) {
    m_impl->Visit(path, document, &bag);
}

void AssetRefChecker::CheckCycles(DiagnosticBag& bag) { m_impl->CheckCycles(bag); }

} // namespace alice::asset
