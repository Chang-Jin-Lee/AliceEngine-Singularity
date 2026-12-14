// SPDX-License-Identifier: MIT
// AliceEngine-Singularity — Asset/AssetRef.h
//
// 문서에 적힌 `asset: characters/guest` 가 파일 하나가 되기까지의 규칙을 **한 곳에** 둔다.
//
// 왜 한 곳인가: 같은 이름을 실행기(Play)는 이렇게, 검사기(alice check --assets)는 저렇게 풀면
// "check 는 통과했는데 게임에서는 안 보인다" 가 생긴다. 그래서 해석 순서는 ResolveAssetRef 하나뿐이고,
// Play 와 check 가 둘 다 이것을 부른다. 다른 것은 "파일을 쓸 수 있는가" 를 묻는 판정(usable)뿐이다.
//
// 규칙 전문과 그 이유는 Docs/ASSET_PIPELINE.md 의 "애셋 참조 해석 규칙" 에 있다. 요약:
//   기준점   콘텐츠 루트 = project.yaml 이 있는 폴더 + contentRoot. 참조하는 문서의 위치가 아니다
//   순서     1) 이름에 '.' 이 있으면 콘텐츠 루트 기준 파일
//            2) 그 PC 의 LocalAssets.yaml(프로젝트 폴더의 부모)에 적힌 논리 이름 — 개인 애셋
//            3) 콘텐츠 루트의 Assets/<이름>.vrm, Assets/<이름>.glb — 공개 대체물
//   없으면   check --assets: 오류(asset.ref.missing). fallback 이 있으면 참고, pendingAssets 면 참고
//   순환     불러오기 참조(스키마 필드)만 따라간다. 동사 인자(scene.load 등)는 실행 중 전환이라 뺀다
//   수명     이 모듈은 경로만 낸다. 불러온 데이터는 그것을 쓰는 쪽(Renderer·Audio)의 캐시가 갖는다
#pragma once

#include "Doc/Value.h"
#include "Foundation/Diagnostic.h"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace alice::doc { struct Document; }
namespace alice::schema { class Schema; class Registry; }
namespace alice::verbs { class VerbRegistry; }

namespace alice::asset {

// ── 기준점 ──────────────────────────────────────────────────────────────────

/// project.yaml 에 contentRoot 가 없을 때의 값. alice/project/1 스키마의 기본값과 같아야 한다
/// (AssetRef_Tests 가 둘이 어긋나면 실패한다).
inline constexpr std::string_view kDefaultContentRoot = "Content";

/// 콘텐츠 루트 = 프로젝트 폴더 + contentRoot. projectRoot 는 alice/project/1 문서의 최상위 값.
std::string ContentRootOf(const std::string& projectDir, const doc::Value& projectRoot);

/// 문서 경로에서 위로 올라가며 project.yaml 이 있는 폴더를 찾는다. 없으면 빈 문자열.
std::string FindProjectDir(const std::string& documentPath);

/// 그 PC 의 LocalAssets.yaml 자리. 프로젝트 폴더의 **부모** 하나뿐이다(Games/LocalAssets.yaml).
/// 게임 폴더마다 두게 하면 .gitignore 와 asset_guard 가 지킬 자리가 늘어난다.
std::string LocalAssetsPathFor(const std::string& projectDir);

/// 스키마 검증을 통과한 alice/local-assets/1 문서에서 논리 이름 → 파일 경로 표를 만든다.
/// roots 의 별명({art})을 경로에 풀어 넣는다.
std::map<std::string, std::string> ExpandLocalAssets(const doc::Value& localAssetsRoot);

// ── 해석 ────────────────────────────────────────────────────────────────────

enum class AssetSource : u8 {
    Missing = 0,
    Direct,   ///< 콘텐츠 루트 기준 파일 경로
    Local,    ///< 그 PC 의 LocalAssets.yaml — 개인 애셋. 경로를 진단·로그에 싣지 않는다
    Public,   ///< 콘텐츠 루트의 Assets/<이름>.<확장자> — 공개 대체물
};

const char* ToString(AssetSource source) noexcept;

/// 공개 대체물로 시도하는 확장자. 순서가 우선순위다.
inline constexpr std::string_view kPublicModelExtensions[] = {".vrm", ".glb"};

struct AssetRoots {
    std::string                               contentRoot;
    const std::map<std::string, std::string>* local = nullptr;   ///< 없으면 nullptr
};

/// 후보 파일을 쓸 수 있는가. 없거나 못 쓰면 false — 해석은 다음 후보로 넘어간다.
/// 실행기는 "있고 머리글이 맞는가", 검사기는 "대소문자까지 같은 파일이 있는가" 를 묻는다.
using AssetUsable = std::function<bool(const std::string& path, AssetSource source)>;

struct ResolvedAsset {
    AssetSource source = AssetSource::Missing;
    std::string path;   ///< 찾은 파일. Missing 이면 빈 문자열

    explicit operator bool() const noexcept { return source != AssetSource::Missing; }
};

/// 참조가 콘텐츠 루트 안을 가리키는 상대 표기인가. 절대 경로('/…', 'C:/…'), 역슬래시, ':', '..' 조각이면 false.
/// 스키마의 asset-path 형식 규칙은 이보다 엄격하다('..' 를 어디서든 막는다). ResolveAssetRef 는 false 인 참조를 풀지 않는다.
bool IsContentRelativeRef(std::string_view ref) noexcept;

/// 참조 하나를 파일로 푼다. 순서는 파일 머리의 1) → 2) → 3) 이고 처음 쓸 수 있는 것이 이긴다.
/// usable 을 비우면 "파일이 있는가" 만 본다. 콘텐츠 루트를 벗어나는 참조는 Missing 이다.
ResolvedAsset ResolveAssetRef(std::string_view ref, const AssetRoots& roots, const AssetUsable& usable = {});

// ── 문서 안의 참조 ──────────────────────────────────────────────────────────

enum class AssetRefKind : u8 {
    Load,      ///< 스키마 필드. 문서를 불러올 때 따라간다 → 순환 검사 대상
    Runtime,   ///< 동사 인자(scene.load, audio.play …). 실행 중에 쓰인다 → 실재만 본다
};

struct AssetRefSite {
    std::string  ref;            ///< 문서에 적힌 그대로
    Mark         mark;           ///< 그 값의 위치
    std::string  path;           ///< 문서 안 경로. 예) "actors[0].components.mesh.asset"
    AssetRefKind kind = AssetRefKind::Load;
    bool         hasFallback = false;   ///< 같은 맵에 fallback 이 있다 — 없어도 대신 그릴 것이 있다
};

/// 스키마가 asset-path 형식이라고 한 문자열을 전부 모은다. 문서 순서대로.
/// verbs 를 주면 `do:` 의 동사 인자 안까지 본다(동사마다 인자 스키마가 다르다).
std::vector<AssetRefSite> CollectAssetRefs(const doc::Value&          root,
                                           const schema::Schema&      schema,
                                           const schema::Registry&    schemas,
                                           const verbs::VerbRegistry* verbs = nullptr);

// ── 검사 (alice check --assets) ─────────────────────────────────────────────

/// 문서 묶음의 애셋 참조가 실재하는지, 불러오기 참조가 순환하지 않는지 본다.
///
/// 진단 코드(안정 식별자):
///   asset.ref.missing     오류  가리키는 파일이 없다. 가장 비슷한 실재 파일을 힌트로 준다
///   asset.ref.unreadable  오류  파일은 있으나 쓸 수 없다(LFS 포인터, 잘린 GLB …)
///   asset.ref.cycle       오류  불러오기 참조가 자기 자신으로 돌아온다
///   asset.ref.fallback    참고  없지만 같은 맵의 fallback 이 대신 그려진다(CI 의 개인 모델)
///   asset.ref.pending     참고  없지만 project.yaml 의 pendingAssets 에 "아직 없음" 으로 적혀 있다
///   asset.ref.no_project  경고  위쪽 폴더에 project.yaml 이 없어 기준점을 정할 수 없다
class AssetRefChecker {
public:
    AssetRefChecker(const schema::Registry& schemas, const verbs::VerbRegistry& verbs);
    ~AssetRefChecker();
    AssetRefChecker(const AssetRefChecker&) = delete;
    AssetRefChecker& operator=(const AssetRefChecker&) = delete;

    /// 스키마 검증을 통과한 문서 하나. 진단은 bag 에 쌓고, 불러오기 참조는 순환 검사용으로 기억한다.
    void CheckDocument(const std::string& path, const doc::Document& document, DiagnosticBag& bag);

    /// 지금까지 본 문서에서 출발하는 불러오기 참조의 순환을 찾는다. 검사하지 않은 문서도 따라가 읽는다.
    /// 진단마다 file 이 채워져 있다 — 호출자는 그 파일의 보고에 붙이면 된다.
    void CheckCycles(DiagnosticBag& bag);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace alice::asset
