// SPDX-License-Identifier: MIT
// Play 런타임: 식 평가, derive 순서, 그리고 첫 이식작 PuddingBrake 의 수치 사양.
//
// PuddingBrake 테스트는 MiniGameMatome/PuddingBrake/DESIGN.md 7장 완료 기준을 그대로 옮긴 것이다.
// 기대값(정차 위치)은 원본 설계 문서의 표에서 왔다. 엔진이나 콘텐츠가 바뀌어 0.02m 를 벗어나면 빨갛다.
#include "TestFramework.h"

#include "Doc/YamlParser.h"
#include "Foundation/FileSystem.h"
#include "Play/Eval.h"
#include "Play/Game.h"
#include "Verbs/Expression.h"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <map>

using namespace alice;
using alice::doc::Value;

namespace {

class MapEnv : public play::IEvalEnv {
public:
    std::map<std::string, Value, std::less<>> vars;
    bool Read(std::string_view n, Value& out) const override {
        auto it = vars.find(n);
        if (it == vars.end()) return false;
        out = it->second;
        return true;
    }
    bool Call(std::string_view, std::span<const Value>, Value&, std::string&) const override { return false; }
};

Result<Value> EvalText(std::string_view text, const MapEnv& env) {
    DiagnosticBag bag;
    verbs::ExprPtr e;
    if (!verbs::ParseExpression(text, e, bag)) return bag.Items().front();
    return play::Evaluate(*e, env);
}

std::string GameDir() { return fs::Join(ALICE_REPO_DIR, "Games/PuddingBrake"); }

std::unique_ptr<play::Game> LoadPudding(test::Context& aliceCtx) {
    DiagnosticBag diags;
    auto game = play::Game::Load(GameDir(), diags);
    if (!game) aliceCtx.Fail("Game::Load", diags.ToPretty(), __FILE__, __LINE__);
    return game;
}

f64 Num(const play::Game& g, std::string_view expr) {
    Result<Value> v = g.Query(expr);
    return v ? v.Value().AsFloat() : std::nan("");
}

std::string Str(const play::Game& g, std::string_view expr) {
    Result<Value> v = g.Query(expr);
    return v ? play::ToDisplay(v.Value()) : std::string("<error>");
}

const char* kCourse =
    "Drive*82, -@order == 1, Drive*120, -@order == 2, Drive*74, -*40, Drive*58, -@order == 3, "
    "Drive*74, -*42, Drive*59, -*43, Drive*61";

} // namespace

// ── 평가기 ────────────────────────────────────────────────────────────────
ALICE_TEST(PlayEval, ArithmeticComparisonAndSelect) {
    MapEnv env;
    env.vars["x"] = Value{3.0};
    env.vars["state"] = Value{"drive"};
    ALICE_CHECK_EQ(EvalText("x * 2 + 1", env).Value().AsFloat(), 7.0);
    ALICE_CHECK(EvalText("state == \"drive\" and x > 2", env).Value().AsBool());
    ALICE_CHECK_EQ(EvalText("math.select(x > 5, 10, 20)", env).Value().AsFloat(), 20.0);
    ALICE_CHECK_STR(EvalText("math.select(true, \"a\", \"b\")", env).Value().AsString(), "a");
    ALICE_CHECK_EQ(EvalText("math.clamp(x, 0, 2)", env).Value().AsFloat(), 2.0);
    ALICE_CHECK_STR(play::ToDisplay(EvalText("\"order \" + (x + 1)", env).Value()), "order 4");
}

ALICE_TEST(PlayEval, ShortCircuitSkipsUnknownRightSide) {
    MapEnv env;
    env.vars["ok"] = Value{false};
    // 왼쪽이 결정하면 오른쪽의 모르는 이름을 묻지 않는다.
    ALICE_CHECK(EvalText("ok and missing > 1", env).IsOk());
}

ALICE_TEST(PlayEval, UnknownNameCarriesCodeAndHint) {
    MapEnv env;
    Result<Value> r = EvalText("speed + 1", env);
    ALICE_REQUIRE(r.IsErr());
    ALICE_CHECK_STR(r.Error().code, "play.eval.unknown_name");
    ALICE_CHECK(!r.Error().hint.empty());
}

ALICE_TEST(PlayEval, TypeErrorOnStringArithmetic) {
    MapEnv env;
    env.vars["s"] = Value{"a"};
    Result<Value> r = EvalText("s * 2", env);
    ALICE_REQUIRE(r.IsErr());
    ALICE_CHECK_STR(r.Error().code, "play.eval.type");
    ALICE_CHECK(!r.Error().hint.empty());
}

// ── PuddingBrake: DESIGN.md 7장 완료 기준 ─────────────────────────────────
ALICE_TEST(PuddingBrake, LoadsWithoutDiagnostics) {
    DiagnosticBag diags;
    auto game = play::Game::Load(GameDir(), diags);
    ALICE_REQUIRE_MSG(game != nullptr, diags.ToPretty());
    // 오류·경고는 0. 참고(note)는 허용한다 — 직원 모델(characters/server)은 개인 애셋이라
    // 이 PC 의 LocalAssets.yaml 이 없으면(CI·다른 PC) "fallback 을 그린다" 참고가 하나 나온다.
    ALICE_CHECK_EQ(static_cast<u64>(diags.ErrorCount()), 0u);
    for (const Diagnostic& d : diags.Items()) {
        ALICE_CHECK_MSG(d.severity == Severity::Note && d.code == "play.asset.missing", d.ToPretty());
    }
    ALICE_CHECK(std::fabs(game->FixedDelta() - 1.0 / 60.0) < 1e-12);
}

ALICE_TEST(PuddingBrake, InputTableStopsWithinTwoCentimetres) {
    auto game = LoadPudding(aliceCtx);
    ALICE_REQUIRE(game != nullptr);
    const f64 expected[4] = {4.981, 8.698, 7.751, 10.850};
    const f64 expectedTime[4] = {2.72, 3.48, 4.10, 5.83};
    // 주문마다 도장 상태가 된 순간의 정차 위치를 잰다.
    const char* scripts[4] = {
        "Drive*82",
        "-@order == 1 and state == \"ready\", Drive*120",
        "-@order == 2 and state == \"ready\", Drive*74, -*40, Drive*58",
        "-@order == 3 and state == \"ready\", Drive*74, -*42, Drive*59, -*43, Drive*61",
    };
    for (int i = 0; i < 4; ++i) {
        const std::string until = "state == \"stamp\" and order == " + std::to_string(i);
        play::ReplayResult r = play::RunReplay(*game, scripts[i], until);
        ALICE_REQUIRE_MSG(r.ok, r.error + " / order " + std::to_string(i) + " state=" + Str(*game, "state") +
                                    " reason=" + Str(*game, "failReason"));
        ALICE_CHECK_EQ(Num(*game, "order"), static_cast<f64>(i));
        ALICE_CHECK_MSG(std::fabs(Num(*game, "lastStop") - expected[i]) <= 0.02,
                        "order " + std::to_string(i + 1) + " stop " + Str(*game, "lastStop"));
        ALICE_CHECK_MSG(std::fabs(Num(*game, "t") - expectedTime[i]) <= 0.02,
                        "order " + std::to_string(i + 1) + " time " + Str(*game, "t"));
    }
    play::ReplayResult end = play::RunReplay(*game, "", "state == \"result\"");
    ALICE_REQUIRE(end.ok);
    ALICE_CHECK_EQ(Num(*game, "stamps"), 4.0);
}

ALICE_TEST(PuddingBrake, FullCourseScoreIsStable) {
    auto game = LoadPudding(aliceCtx);
    ALICE_REQUIRE(game != nullptr);
    play::ReplayResult r = play::RunReplay(*game, kCourse, "state == \"result\"");
    ALICE_REQUIRE(r.ok);
    ALICE_CHECK_EQ(Num(*game, "stamps"), 4.0);
    // 점수는 사양 5장 공식. 콘텐츠나 평가 순서가 바뀌면 이 값이 먼저 움직인다.
    ALICE_CHECK_EQ(Num(*game, "score"), 668.0);
    ALICE_CHECK_STR(Str(*game, "resultTitle"), "A1 점심시간 완주!");
}

ALICE_TEST(PuddingBrake, HoldingOrderOneOvershoots) {
    auto game = LoadPudding(aliceCtx);
    ALICE_REQUIRE(game != nullptr);
    play::ReplayResult r = play::RunReplay(*game, "Drive*600", "state == \"fail\"");
    ALICE_REQUIRE(r.ok);
    ALICE_CHECK_STR(Str(*game, "failReason"), "overshoot");
}

ALICE_TEST(PuddingBrake, HoldingOrderThreeSpillsAtTheBump) {
    auto game = LoadPudding(aliceCtx);
    ALICE_REQUIRE(game != nullptr);
    const std::string s = "Drive*82, -@order == 1 and state == \"ready\", Drive*120, "
                          "-@order == 2 and state == \"ready\", Drive*600";
    play::ReplayResult r = play::RunReplay(*game, s, "state == \"fail\"");
    ALICE_REQUIRE(r.ok);
    ALICE_CHECK_STR(Str(*game, "failReason"), "spill");
    // 턱(3.80m)을 지난 뒤 쏟는 위치. 사양 수식을 그대로 푼 참조값(파이썬 모델) 4.510m —
    // 푸딩 스프링·감쇠·턱 충격 계수 중 하나라도 바뀌면 여기가 움직인다.
    ALICE_CHECK_MSG(std::fabs(Num(*game, "lastStop") - 4.5104) <= 0.005, "spill at " + Str(*game, "lastStop"));
}

ALICE_TEST(PuddingBrake, StoppingShortThenWaitingTimesOut) {
    auto game = LoadPudding(aliceCtx);
    ALICE_REQUIRE(game != nullptr);
    play::ReplayResult r = play::RunReplay(*game, "Drive*40", "state == \"fail\"");
    ALICE_REQUIRE(r.ok);
    ALICE_CHECK_STR(Str(*game, "failReason"), "timeout");
    ALICE_CHECK(Num(*game, "lastStop") < 4.55);
}

ALICE_TEST(PuddingBrake, ShortStopThenExtraPushStillDelivers) {
    auto game = LoadPudding(aliceCtx);
    ALICE_REQUIRE(game != nullptr);
    // 초반에 짧게 멈춘 뒤 덧가속해서 배달할 수 있다 (7장 둘째 항목).
    play::ReplayResult r = play::RunReplay(*game, "Drive*40, -@v == 0, -*10, Drive*72", "state != \"drive\"");
    ALICE_REQUIRE(r.ok);
    ALICE_CHECK_STR(Str(*game, "state"), "stamp");
}

ALICE_TEST(PuddingBrake, HeldButtonDoesNotLeakIntoNextOrder) {
    auto game = LoadPudding(aliceCtx);
    ALICE_REQUIRE(game != nullptr);
    // 배달 직후부터 계속 누르고 있어도 새로 누르기 전에는 다음 주문이 출발하지 않는다.
    play::ReplayResult r = play::RunReplay(*game, "Drive*82, -@state == \"stamp\", Drive@state == \"ready\", Drive*60", "");
    ALICE_REQUIRE(r.ok);
    ALICE_CHECK_STR(Str(*game, "state"), "ready");
    ALICE_CHECK_EQ(Num(*game, "x"), 0.0);
}

ALICE_TEST(PuddingBrake, PredictedStopMatchesActualStop) {
    auto game = LoadPudding(aliceCtx);
    ALICE_REQUIRE(game != nullptr);
    // 가는 중 버튼을 떼면 바닥 예상점과 실제 정차점이 0.02m 안에서 같다 (7장 셋째 항목).
    ALICE_REQUIRE(play::RunReplay(*game, "Drive*82", "").ok);
    const f64 predicted = Num(*game, "predict");
    ALICE_REQUIRE(play::RunReplay(*game, "-@v == 0", "").ok);
    ALICE_CHECK_MSG(std::fabs(Num(*game, "x") - predicted) <= 0.02,
                    "predict " + std::to_string(predicted) + " actual " + Str(*game, "x"));
}

ALICE_TEST(PuddingBrake, PauseFreezesTimerAndPosition) {
    auto game = LoadPudding(aliceCtx);
    ALICE_REQUIRE(game != nullptr);
    ALICE_REQUIRE(play::RunReplay(*game, "Drive*30, Drive+Pause*1", "").ok);
    const f64 x = Num(*game, "x"), t = Num(*game, "t");
    ALICE_REQUIRE(play::RunReplay(*game, "Drive*120", "").ok);
    ALICE_CHECK_EQ(Num(*game, "x"), x);
    ALICE_CHECK_EQ(Num(*game, "t"), t);
    ALICE_CHECK(Str(*game, "paused") == "true");
}

ALICE_TEST(PuddingBrake, PuddingLeansBackWhileAccelerating) {
    auto game = LoadPudding(aliceCtx);
    ALICE_REQUIRE(game != nullptr);
    // 30 스텝 가속한 뒤 푸딩 변위. 참조값은 사양 3장 수식을 그대로 푼 파이썬 모델에서 왔다.
    ALICE_REQUIRE(play::RunReplay(*game, "Drive*30", "").ok);
    ALICE_CHECK_MSG(std::fabs(Num(*game, "q") - (-0.373703)) <= 1e-4, "q " + Str(*game, "q"));
    ALICE_CHECK_MSG(std::fabs(Num(*game, "u") - (-0.583398)) <= 1e-4, "u " + Str(*game, "u"));
}

// ── 리뷰에서 나온 회귀 (PR #8) ─────────────────────────────────────────────
namespace {

/// 임시 폴더에 아주 작은 게임을 만든다. sceneExtra 는 actors 아래에 붙는다.
struct MiniGame {
    std::filesystem::path root;   ///< "Games/" 자리 — LocalAssets.yaml 이 여기 온다
    std::filesystem::path dir;    ///< 게임 폴더
    explicit MiniGame(const std::string& sceneExtra, const std::string& behaviorExtra = "") {
        root = std::filesystem::temp_directory_path() /
               ("alice-play-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        dir = root / "Mini";
        std::filesystem::create_directories(dir);
        Write("project.yaml", "schema: alice/project/1\nname: Mini\nversion: 0.1.0\n"
                              "startScene: main.scene.yaml\ncontentRoot: .\n");
        Write("main.scene.yaml", "schema: alice/scene/1\nname: Main\nactors:\n"
                                 "  - name: Director\n    behaviors: [b.behavior.yaml]\n" + sceneExtra);
        Write("b.behavior.yaml", "schema: alice/behavior/1\nname: B\nvariables: { count: 0 }\n" + behaviorExtra +
                                 "rules:\n  - when: \"true\"\n    do:\n      - var.add: { name: count, amount: 1 }\n");
    }
    ~MiniGame() { std::error_code ec; std::filesystem::remove_all(root, ec); }
    /// 머리글만 있는 GLB(유효한 마법 수·버전·길이). 엔진이 불러올 때 보는 것은 머리글뿐이다.
    void WriteGlbHeader(const char* name) const {
        const std::vector<u8> h = {'g', 'l', 'T', 'F', 2, 0, 0, 0, 12, 0, 0, 0};
        const auto u8 = (dir / name).generic_u8string();
        ALICE_ASSERT(fs::WriteBinaryFile(std::string(reinterpret_cast<const char*>(u8.data()), u8.size()), h).IsOk(), "fixture");
    }
    void Write(const char* name, const std::string& text) const {
        const auto u8 = (dir / name).generic_u8string();
        ALICE_ASSERT(fs::WriteTextFile(std::string(reinterpret_cast<const char*>(u8.data()), u8.size()), text).IsOk(),
                     "fixture");
    }
    std::string Path() const {
        const auto u8 = dir.generic_u8string();
        return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
    }
};

bool HasCode(const DiagnosticBag& bag, std::string_view code) {
    for (const Diagnostic& d : bag.Items())
        if (d.code == code) return true;
    return false;
}

} // namespace

ALICE_TEST(PlayReview, MiniGameLoadsClean) {
    MiniGame g("  - name: Box\n    components:\n      primitive: { shape: cube }\n"
               "      bind: { visible: count < 100 }\n");
    DiagnosticBag diags;
    auto game = play::Game::Load(g.Path(), diags);
    ALICE_REQUIRE_MSG(game != nullptr, diags.ToPretty());
}

ALICE_TEST(PlayReview, BindTypoIsAnErrorWithSuggestion) {
    MiniGame g("  - name: Box\n    components:\n      primitive: { shape: cube }\n"
               "      bind: { visible: cuont < 100 }\n");
    DiagnosticBag diags;
    auto game = play::Game::Load(g.Path(), diags);
    ALICE_CHECK(game == nullptr);
    ALICE_REQUIRE(HasCode(diags, "play.name.unknown"));
    ALICE_CHECK(diags.ToPretty().find("count") != std::string::npos);   // 힌트가 맞는 이름을 제안한다
}

ALICE_TEST(PlayReview, TextTemplateTypoIsAnError) {
    MiniGame g("  - name: Label\n    components:\n      text: { text: \"n = {conut}\" }\n");
    DiagnosticBag diags;
    ALICE_CHECK(play::Game::Load(g.Path(), diags) == nullptr);
    ALICE_CHECK(HasCode(diags, "play.name.unknown"));
}

ALICE_TEST(PlayReview, ReplayReportsExpressionErrorWithCode) {
    DiagnosticBag diags;
    auto game = play::Game::Load(GameDir(), diags);
    ALICE_REQUIRE(game != nullptr);
    play::ReplayResult r = play::RunReplay(*game, "Drive*10", "stat == \"stamp\"");
    ALICE_CHECK(!r.ok);
    ALICE_CHECK(r.error.find("play.eval.unknown_name") != std::string::npos);
    ALICE_CHECK_EQ(r.ticks, static_cast<u64>(0));   // 틱을 돌리기 전에 멈춘다
}

ALICE_TEST(PlayReview, CountedStepsRespectMaxTicks) {
    DiagnosticBag diags;
    auto game = play::Game::Load(GameDir(), diags);
    ALICE_REQUIRE(game != nullptr);
    play::ReplayResult r = play::RunReplay(*game, "Drive*100000", "", 10);
    ALICE_CHECK(!r.ok);
    ALICE_CHECK_EQ(r.ticks, static_cast<u64>(10));
}

ALICE_TEST(PlayReview, VariableDeclaredInLaterBehaviorIsKnown) {
    // Director 의 규칙이 두 번째 behavior 에만 있는 변수를 쓴다. 읽는 순서와 무관하게 통과해야 한다.
    MiniGame g("  - name: Late\n    behaviors: [late.behavior.yaml]\n",
               "");
    g.Write("b.behavior.yaml", "schema: alice/behavior/1\nname: B\nvariables: { count: 0 }\nrules:\n"
                               "  - when: \"true\"\n    do:\n      - var.add: { name: lateVar, amount: 1 }\n");
    g.Write("late.behavior.yaml", "schema: alice/behavior/1\nname: Late\nvariables: { lateVar: 0 }\nrules:\n  - when: \"false\"\n    do:\n      - var.set: { name: lateVar, value: 0 }\n");
    DiagnosticBag diags;
    auto game = play::Game::Load(g.Path(), diags);
    ALICE_REQUIRE_MSG(game != nullptr, diags.ToPretty());
}

// ── 모델 애셋 해석 (MON-08) ─────────────────────────────────────────────────
namespace {
const char* kMeshActor =
    "  - name: Box\n    components:\n      mesh: { asset: characters/x, fallback: Fig }\n"
    "    children:\n      - name: Fig\n        components:\n          primitive: { shape: cube }\n";

usize SeverityCount(const DiagnosticBag& bag, std::string_view code, Severity sev) {
    usize n = 0;
    for (const Diagnostic& d : bag.Items())
        if (d.code == code && d.severity == sev) ++n;
    return n;
}
} // namespace

ALICE_TEST(PlayAssets, MissingModelDrawsFallbackWithNote) {
    MiniGame g(kMeshActor);
    DiagnosticBag diags;
    auto game = play::Game::Load(g.Path(), diags);
    ALICE_REQUIRE_MSG(game != nullptr, diags.ToPretty());
    ALICE_CHECK_EQ(static_cast<u64>(SeverityCount(diags, "play.asset.missing", Severity::Note)), 1u);
    play::Frame f;
    game->BuildFrame(f);
    ALICE_CHECK(f.meshes.empty());
    ALICE_CHECK_EQ(static_cast<u64>(f.primitives.size()), 1u);
}

ALICE_TEST(PlayAssets, PublicModelHidesFallback) {
    MiniGame g(kMeshActor);
    std::filesystem::create_directories(g.dir / "Assets" / "characters");
    g.WriteGlbHeader("Assets/characters/x.glb");
    DiagnosticBag diags;
    auto game = play::Game::Load(g.Path(), diags);
    ALICE_REQUIRE(game != nullptr);
    play::Frame f;
    game->BuildFrame(f);
    ALICE_REQUIRE(f.meshes.size() == 1);
    ALICE_CHECK(f.meshes[0].asset.ends_with("Assets/characters/x.glb"));
    ALICE_CHECK(f.primitives.empty());
    ALICE_CHECK_EQ(game->LocalAssetCount(), 0u);
}

ALICE_TEST(PlayAssets, LocalAssetsOverridePublicModel) {
    MiniGame g(kMeshActor);
    std::filesystem::create_directories(g.dir / "Assets" / "characters");
    g.WriteGlbHeader("Assets/characters/x.glb");
    g.WriteGlbHeader("private.vrm");
    // Games/LocalAssets.yaml 자리(게임 폴더의 부모)
    const auto local = (g.root / "LocalAssets.yaml").generic_u8string();
    ALICE_REQUIRE(fs::WriteTextFile(std::string(reinterpret_cast<const char*>(local.data()), local.size()),
                                    "schema: alice/local-assets/1\nroots: { mine: \"" + g.Path() +
                                        "\" }\nassets:\n  characters/x: \"{mine}/private.vrm\"\n").IsOk());
    DiagnosticBag diags;
    auto game = play::Game::Load(g.Path(), diags);
    ALICE_REQUIRE_MSG(game != nullptr, diags.ToPretty());
    play::Frame f;
    game->BuildFrame(f);
    ALICE_REQUIRE(f.meshes.size() == 1);
    ALICE_CHECK(f.meshes[0].asset.ends_with("private.vrm"));
    ALICE_CHECK_EQ(game->LocalAssetCount(), 1u);
}

ALICE_TEST(PlayAssets, MissingModelWithoutFallbackWarns) {
    MiniGame g("  - name: Box\n    components:\n      mesh: { asset: characters/x }\n");
    DiagnosticBag diags;
    auto game = play::Game::Load(g.Path(), diags);
    ALICE_REQUIRE(game != nullptr);
    ALICE_CHECK_EQ(static_cast<u64>(SeverityCount(diags, "play.asset.missing", Severity::Warning)), 1u);
}

ALICE_TEST(PlayAssets, UnreadableModelKeepsFallbackAndWarns) {
    // 있기는 한데 GLB 가 아닌 파일(LFS 포인터 등) — fallback 이 남아야 한다. 숨기면 빈자리만 남는다.
    MiniGame g(kMeshActor);
    std::filesystem::create_directories(g.dir / "Assets" / "characters");
    g.Write("Assets/characters/x.glb", "version https://git-lfs.github.com/spec/v1\n");
    DiagnosticBag diags;
    auto game = play::Game::Load(g.Path(), diags);
    ALICE_REQUIRE(game != nullptr);
    ALICE_CHECK(HasCode(diags, "play.asset.invalid"));
    play::Frame f;
    game->BuildFrame(f);
    ALICE_CHECK(f.meshes.empty());
    ALICE_CHECK_EQ(static_cast<u64>(f.primitives.size()), 1u);
}

ALICE_TEST(PlayAssets, FallbackTypoIsAnErrorWithSuggestion) {
    MiniGame g("  - name: Box\n    components:\n      mesh: { asset: characters/x, fallback: Fgi }\n"
               "    children:\n      - name: Fig\n        components:\n          primitive: { shape: cube }\n");
    DiagnosticBag diags;
    play::Game::Load(g.Path(), diags);
    bool found = false;
    for (const Diagnostic& d : diags.Items()) {
        if (d.code == "play.asset.fallback_unknown") found = d.severity == Severity::Error && d.hint.find("Fig") != std::string::npos;
    }
    ALICE_CHECK(found);
}

// ── HUSH HONK!: DESIGN.md '판정과 점수' · '첫 곡' · '구현 인계' ───────────────
// 두 번째 이식작. 기대값(1240/1200/240/340점, 65/140/250ms, 1.75초)은 전부 원본 기획서에서 왔다.
// 200Hz 고정 스텝이라 한 틱이 5ms — 리플레이 'Honk*1' 을 정확한 밀리초에 놓을 수 있다.
namespace {

std::string HushDir() { return fs::Join(ALICE_REPO_DIR, "Games/HushHonk"); }

std::unique_ptr<play::Game> LoadHush(test::Context& aliceCtx) {
    DiagnosticBag diags;
    auto game = play::Game::Load(HushDir(), diags);
    if (!game) aliceCtx.Fail("Game::Load", diags.ToPretty(), __FILE__, __LINE__);
    return game;
}

/// 시작 확정(0ms) 뒤 주어진 곡 시각(ms, 5 의 배수)마다 경적을 한 틱 누르는 리플레이.
std::string PressesAt(const std::vector<int>& ms) {
    std::string s = "Start*1";
    int prev = 0;
    for (int t : ms) {
        const int gap = (t - prev) / 5 - 1;
        if (gap > 0) s += ", -*" + std::to_string(gap);
        s += ", Honk*1";
        prev = t;
    }
    return s;
}

const std::vector<int> kHornCenters = {1000, 1500, 2500, 3000, 4000, 5000, 5500, 7000, 8000, 8500};

struct HushRecord { f64 score, perfects, nears, offs, misses, hushes, wakes; std::string medal; };

HushRecord Record(const play::Game& g) {
    return {Num(g, "score"), Num(g, "perfects"), Num(g, "nears"), Num(g, "offs"), Num(g, "misses"),
            Num(g, "hushes"), Num(g, "wakes"), Str(g, "medal")};
}

} // namespace

ALICE_TEST(HushHonk, LoadsWithoutDiagnostics) {
    DiagnosticBag diags;
    auto game = play::Game::Load(HushDir(), diags);
    ALICE_REQUIRE_MSG(game != nullptr, diags.ToPretty());
    ALICE_CHECK_MSG(diags.Items().empty(), diags.ToPretty());
    ALICE_CHECK(std::fabs(game->FixedDelta() - 1.0 / 200.0) < 1e-12);
}

ALICE_TEST(HushHonk, ChartIsSixteenBeatsAtLeast500msApart) {
    // '제작 검증에서 박 중심 간격 500ms 미만을 걸러낸다' — 차트를 고치다 겹치는 슬롯을 만들면 여기서 빨갛다.
    auto game = LoadHush(aliceCtx);
    ALICE_REQUIRE(game != nullptr);
    ALICE_REQUIRE(Num(*game, "table.count(\"chart\")") == 16.0);
    int honks = 0;
    f64 prev = -1e9;
    for (int i = 0; i < 16; ++i) {
        const f64 ms = Num(*game, "table.get(\"chart\", " + std::to_string(i) + ", \"ms\")");
        ALICE_CHECK_MSG(ms == std::floor(ms), "정수 밀리초여야 한다: " + std::to_string(ms));
        ALICE_CHECK_MSG(ms - prev >= 500, "박 " + std::to_string(i + 1) + " 간격 " + std::to_string(ms - prev));
        prev = ms;
        honks += Str(*game, "table.get(\"chart\", " + std::to_string(i) + ", \"cue\")") == "honk";
    }
    ALICE_CHECK_EQ(honks, 10);
    ALICE_CHECK_EQ(Num(*game, "table.get(\"songs\", 0, \"horns\")"), 10.0);
}

ALICE_TEST(HushHonk, DesignTableFourInputs) {
    struct Case { const char* name; std::string replay; HushRecord expect; };
    // 정답 입력 + 3박(쉼) 2000ms. 리터럴로 적는다 — vector::insert 는 GCC 15 -Warray-bounds 오탐을 낸다.
    const std::vector<int> withWake = {1000, 1500, 2000, 2500, 3000, 4000, 5000, 5500, 7000, 8000, 8500};
    const Case cases[] = {
        // H 중심에만 → 10정박 · 6쉼 · 1240점 · 골드
        {"정답", PressesAt(kHornCenters), {1240, 10, 0, 0, 0, 6, 0, "gold"}},
        // 같은 입력 + 2.00초 → 10정박 · 5쉼 · 1회 깨움 · 1200점
        {"깨움 추가", PressesAt(withWake), {1200, 10, 0, 0, 0, 5, 1, "bronze"}},
        // 무입력 → 6쉼 · 240점 · 클리어 기준 미달
        {"무입력", "Start*1", {240, 0, 0, 0, 10, 6, 0, ""}},
        // 1.00초에 누르고 끝까지 유지 → 1정박 · 6쉼 · 340점
        {"길게 누르기", "Start*1, -*199, Honk*2000", {340, 1, 0, 0, 9, 6, 0, ""}},
    };
    for (const Case& c : cases) {
        auto game = LoadHush(aliceCtx);
        ALICE_REQUIRE(game != nullptr);
        play::ReplayResult r = play::RunReplay(*game, c.replay, "state == \"result\"");
        ALICE_REQUIRE_MSG(r.ok, std::string(c.name) + ": " + r.error);
        const HushRecord got = Record(*game);
        const std::string tag = std::string(c.name) + " score=" + Str(*game, "score") + " perfects=" +
                                Str(*game, "perfects") + " hushes=" + Str(*game, "hushes") + " wakes=" +
                                Str(*game, "wakes") + " medal=" + got.medal;
        ALICE_CHECK_MSG(got.score == c.expect.score, tag);
        ALICE_CHECK_MSG(got.perfects == c.expect.perfects && got.nears == c.expect.nears && got.offs == c.expect.offs, tag);
        ALICE_CHECK_MSG(got.misses == c.expect.misses && got.hushes == c.expect.hushes && got.wakes == c.expect.wakes, tag);
        ALICE_CHECK_MSG(got.medal == c.expect.medal, tag);
        // '8.75초에 마지막 슬롯을 닫고 결과를 표시한다'
        // 200Hz 라 1750틱 = 8750ms. 부동소수 곱 대신 틱 수(정수)로 비교한다.
        ALICE_CHECK_MSG(Num(*game, "songTick") == 1750.0, tag + " songTick=" + Str(*game, "songTick"));
    }
}

ALICE_TEST(HushHonk, MedalThresholdsFollowTheDesign) {
    // '12슬롯 성공으로 브론즈, 16슬롯 성공으로 실버, 16슬롯 성공과 경적 전부 정박으로 골드'.
    // 위 표의 네 입력은 성공 16·15·7·6 이라 브론즈 경계(12)와 실버/골드 경계를 짚지 못한다 — 여기서 짚는다.
    // 쉼 6개는 누르지 않으면 전부 쉿(성공)이므로 성공 = 6 + 정박으로 친 경적 수.
    struct Case { const char* name; std::vector<int> presses; f64 score; f64 success; const char* medal; };
    const Case cases[] = {
        {"성공 12 → 브론즈", {1000, 1500, 2500, 3000, 4000, 5000}, 840, 12, "bronze"},
        {"성공 11 → 미달", {1000, 1500, 2500, 3000, 4000}, 740, 11, ""},
        // 마지막 경적만 +100ms(근접) — 성공 16 이지만 경적 전부 정박이 아니다
        {"성공 16 · 근접 1 → 실버", {1000, 1500, 2500, 3000, 4000, 5000, 5500, 7000, 8000, 8600}, 1200, 16, "silver"},
    };
    for (const Case& c : cases) {
        auto game = LoadHush(aliceCtx);
        ALICE_REQUIRE(game != nullptr);
        play::ReplayResult r = play::RunReplay(*game, PressesAt(c.presses), "state == \"result\"");
        ALICE_REQUIRE_MSG(r.ok, std::string(c.name) + ": " + r.error);
        const std::string tag = std::string(c.name) + " score=" + Str(*game, "score") + " success=" +
                                Str(*game, "success") + " medal=" + Str(*game, "medal");
        ALICE_CHECK_MSG(Num(*game, "score") == c.score, tag);
        ALICE_CHECK_MSG(Num(*game, "success") == c.success, tag);
        ALICE_CHECK_MSG(Str(*game, "medal") == c.medal, tag);
    }
}

ALICE_TEST(HushHonk, TimingWindowBoundaries) {
    // 65ms 이하 정박, 140ms 이하 근접, 그 밖은 엇박. 이르거나 늦거나 같다. 1박 중심 = 1000ms.
    struct Case { int at; const char* judge; };
    const Case cases[] = {
        {1000, "perfect"}, {935, "perfect"}, {1065, "perfect"}, {930, "near"}, {1070, "near"},
        {860, "near"}, {1140, "near"}, {855, "off"}, {1145, "off"},
        {750, "off"},   // 슬롯은 중심 전 250ms 를 포함한다
    };
    for (const Case& c : cases) {
        auto game = LoadHush(aliceCtx);
        ALICE_REQUIRE(game != nullptr);
        ALICE_REQUIRE(play::RunReplay(*game, PressesAt({c.at}), "").ok);
        ALICE_CHECK_MSG(Str(*game, "lastJudge") == c.judge,
                        std::to_string(c.at) + "ms → " + Str(*game, "lastJudge") + " (기대 " + c.judge + ")");
        ALICE_CHECK_EQ(Num(*game, "lastJudgeSlot"), 0.0);
    }
}

ALICE_TEST(HushHonk, SlotEdgesFollowTheDesign) {
    // 745ms: 아직 어느 슬롯도 열리지 않았다 → 무시. 판정이 남지 않는다.
    {
        auto game = LoadHush(aliceCtx);
        ALICE_REQUIRE(game != nullptr);
        ALICE_REQUIRE(play::RunReplay(*game, PressesAt({745}), "").ok);
        ALICE_CHECK_STR(Str(*game, "lastJudge"), "");
        ALICE_CHECK_STR(Str(*game, "judged"), "false");
    }
    // 1250ms: 1박 슬롯은 중심 후 250ms 를 제외한다 → 1박은 놓침으로 닫히고, 입력은 2박(1500ms) 슬롯의 엇박이다.
    {
        auto game = LoadHush(aliceCtx);
        ALICE_REQUIRE(game != nullptr);
        ALICE_REQUIRE(play::RunReplay(*game, PressesAt({1250}), "").ok);
        ALICE_CHECK_EQ(Num(*game, "misses"), 1.0);
        ALICE_CHECK_EQ(Num(*game, "offs"), 1.0);
        ALICE_CHECK_EQ(Num(*game, "lastJudgeSlot"), 1.0);
    }
    // 한 슬롯은 한 번만 판정한다 — 정박 뒤 같은 슬롯 안의 두 번째 누름은 아무것도 바꾸지 않는다.
    {
        auto game = LoadHush(aliceCtx);
        ALICE_REQUIRE(game != nullptr);
        ALICE_REQUIRE(play::RunReplay(*game, PressesAt({1000, 1100}), "").ok);
        ALICE_CHECK_EQ(Num(*game, "perfects"), 1.0);
        ALICE_CHECK_EQ(Num(*game, "nears"), 0.0);
        ALICE_CHECK_EQ(Num(*game, "score"), 100.0);
    }
}

ALICE_TEST(HushHonk, PressAtExactly1750WakesTheCat) {
    // '입력 시각이 정확히 1.75초면 2박이 닫힌 뒤 3박 쉼에 들어가므로 깼다!'
    auto game = LoadHush(aliceCtx);
    ALICE_REQUIRE(game != nullptr);
    ALICE_REQUIRE(play::RunReplay(*game, PressesAt({1000, 1500, 1750}), "").ok);
    ALICE_CHECK_STR(Str(*game, "lastJudge"), "wake");
    ALICE_CHECK_EQ(Num(*game, "lastJudgeSlot"), 2.0);
    ALICE_CHECK_EQ(Num(*game, "firstWakeMs"), 1750.0);
    // 5ms 이르면 아직 2박 슬롯(이미 판정함)이라 무시된다.
    auto early = LoadHush(aliceCtx);
    ALICE_REQUIRE(early != nullptr);
    ALICE_REQUIRE(play::RunReplay(*early, PressesAt({1000, 1500, 1745}), "state == \"result\"").ok);
    ALICE_CHECK_EQ(Num(*early, "wakes"), 0.0);
}

ALICE_TEST(HushHonk, PauseKeepsTheSameRecord) {
    // '일시정지 전후의 동일 기록' — 정답 입력 중간(1.25초)에 2초간 멈췄다 풀어도 결과가 같다.
    // 멈추는 틱은 게임 틱으로 세고, 푸는 틱은 세지 않는다. 그래서 Pause*1 … Pause*1 이 '-*1' 한 칸을 대신한다.
    std::string s = PressesAt(kHornCenters);
    const std::string head = "Start*1, -*199, Honk*1, -*99";   // 1000ms 누르고 1500ms 직전까지
    ALICE_REQUIRE(s.rfind(head, 0) == 0);
    s = "Start*1, -*199, Honk*1, -*49, Pause*1, -*400, Pause*1, -*49" + s.substr(head.size());
    auto game = LoadHush(aliceCtx);
    ALICE_REQUIRE(game != nullptr);
    ALICE_REQUIRE(play::RunReplay(*game, "Start*1, -*199, Honk*1, -*49, Pause*1, -*100", "").ok);
    const f64 frozen = Num(*game, "songTick");
    ALICE_CHECK_STR(Str(*game, "paused"), "true");
    ALICE_REQUIRE(play::RunReplay(*game, "Honk*1, -*1, Honk*1, -*100", "").ok);   // 멈춘 동안의 경적은 판정되지 않는다
    ALICE_CHECK_EQ(Num(*game, "songTick"), frozen);
    ALICE_CHECK_EQ(Num(*game, "perfects"), 1.0);

    auto paused = LoadHush(aliceCtx);
    ALICE_REQUIRE(paused != nullptr);
    play::ReplayResult r = play::RunReplay(*paused, s, "state == \"result\"");
    ALICE_REQUIRE_MSG(r.ok, r.error);
    const HushRecord got = Record(*paused);
    ALICE_CHECK_EQ(got.score, 1240.0);
    ALICE_CHECK_EQ(got.perfects, 10.0);
    ALICE_CHECK_STR(got.medal, "gold");
    ALICE_CHECK_EQ(r.ticks, static_cast<u64>(1751 + 401));   // 멈춘 401 틱만큼만 길다
}

ALICE_TEST(HushHonk, ButtonHeldAcrossResumeIsNotAPress) {
    // '시작·재개 때 이미 눌린 버튼은 모두 뗀 뒤 다시 누르면 받는다' — 멈춘 사이 눌러 둔 경적을 쥔 채 재개하면
    // 1박 중심(1000ms)을 지나도 판정이 없다.
    auto game = LoadHush(aliceCtx);
    ALICE_REQUIRE(game != nullptr);
    ALICE_REQUIRE(play::RunReplay(*game, "Start*1, -*100, Pause*1, -*20, Honk*20, Honk+Pause*1, Honk*200", "").ok);
    ALICE_CHECK_STR(Str(*game, "paused"), "false");
    ALICE_CHECK(Num(*game, "songMs") > 1250);
    ALICE_CHECK_EQ(Num(*game, "perfects"), 0.0);
    ALICE_CHECK_EQ(Num(*game, "misses"), 1.0);
}

ALICE_TEST(HushHonk, FocusLossPausesTheSongClock) {
    // '초점 상실에서 자동 일시정지한다' — app.focused. 돌아와도 저절로 풀리지 않는다(Esc 로 계속).
    auto game = LoadHush(aliceCtx);
    ALICE_REQUIRE(game != nullptr);
    ALICE_REQUIRE(play::RunReplay(*game, "Start*1, -*50", "").ok);
    game->SetFocused(false);
    ALICE_REQUIRE(play::RunReplay(*game, "-*100", "").ok);
    ALICE_CHECK_STR(Str(*game, "paused"), "true");
    // 초점을 잃은 그 틱은 Esc 를 누른 틱처럼 한 번 더 센다(규칙은 틱 시작 스냅샷을 읽는다). 그 뒤로는 멈춘다.
    ALICE_CHECK_EQ(Num(*game, "songTick"), 51.0);
    game->SetFocused(true);
    ALICE_REQUIRE(play::RunReplay(*game, "-*100", "").ok);
    ALICE_CHECK_STR(Str(*game, "paused"), "true");
    ALICE_REQUIRE(play::RunReplay(*game, "Pause*1, -*10", "").ok);
    ALICE_CHECK_STR(Str(*game, "paused"), "false");
    ALICE_CHECK_EQ(Num(*game, "songTick"), 61.0);   // 푸는 틱은 세지 않는다
}

ALICE_TEST(HushHonk, RetryStartsANewClockAtOnce) {
    // '결과에서 재시작을 눌러 새 곡 시계가 0.5초 안에 시작' — 누른 바로 다음 틱부터 시계가 돈다.
    auto game = LoadHush(aliceCtx);
    ALICE_REQUIRE(game != nullptr);
    ALICE_REQUIRE(play::RunReplay(*game, PressesAt({1000}), "state == \"result\"").ok);
    ALICE_REQUIRE(play::RunReplay(*game, "Start*1, -*1", "").ok);
    ALICE_CHECK_STR(Str(*game, "state"), "play");
    ALICE_CHECK_EQ(Num(*game, "songTick"), 1.0);
    ALICE_CHECK_EQ(Num(*game, "score"), 0.0);
    ALICE_CHECK_EQ(Num(*game, "perfects"), 0.0);
}

// ── repeat: 표의 행마다 액터를 펼친다 (HushHonk 의 큐 16개) ─────────────────
namespace {
const char* kRowsTable = "tables:\n  rows:\n    - v: 1\n    - v: 2\n    - v: 3\n";
}

ALICE_TEST(PlayRepeat, OneActorPerRowWithItsOwnIndex) {
    MiniGame g("  - name: Dot\n    repeat: rows\n    components:\n      primitive: { shape: cube }\n"
               "      bind:\n        position:\n          - repeat.get(\"v\")\n          - repeat.index\n          - 0\n"
               "    children:\n      - name: Only1\n        components:\n          primitive: { shape: sphere }\n"
               "          bind: { visible: repeat.index == 1 }\n",
               kRowsTable);
    DiagnosticBag diags;
    auto game = play::Game::Load(g.Path(), diags);
    ALICE_REQUIRE_MSG(game != nullptr, diags.ToPretty());
    play::Frame f;
    game->BuildFrame(f);
    ALICE_REQUIRE_MSG(f.primitives.size() == 4, "큐브 3 + 둘째 행의 자식 하나");
    int cubes = 0;
    for (const play::DrawPrimitive& p : f.primitives) {
        if (p.shape == "sphere") {
            ALICE_CHECK_EQ(p.world.m[3][0], 2.0f);   // 자식은 부모 행(둘째)의 위치를 따른다
            continue;
        }
        ALICE_CHECK_EQ(p.world.m[3][0], static_cast<float>(cubes + 1));
        ALICE_CHECK_EQ(p.world.m[3][1], static_cast<float>(cubes));
        ++cubes;
    }
    ALICE_CHECK_EQ(cubes, 3);
    ALICE_CHECK(game->RuntimeDiagnostics().Items().empty());
}

ALICE_TEST(PlayRepeat, UnknownTableIsAnErrorWithSuggestion) {
    MiniGame g("  - name: Dot\n    repeat: rowz\n    components:\n      primitive: { shape: cube }\n", kRowsTable);
    DiagnosticBag diags;
    ALICE_CHECK(play::Game::Load(g.Path(), diags) == nullptr);
    bool found = false;
    for (const Diagnostic& d : diags.Items()) {
        if (d.code != "play.repeat.unknown_table") continue;
        found = true;
        ALICE_CHECK(d.hint.find("rows") != std::string::npos);
        ALICE_CHECK(d.mark.Valid());
        ALICE_CHECK(d.file.ends_with("main.scene.yaml"));
    }
    ALICE_CHECK(found);
}

ALICE_TEST(PlayRepeat, IndexOutsideRepeatIsAnError) {
    MiniGame g("  - name: Box\n    components:\n      primitive: { shape: cube }\n"
               "      bind: { visible: repeat.index == 0 }\n", kRowsTable);
    DiagnosticBag diags;
    ALICE_CHECK(play::Game::Load(g.Path(), diags) == nullptr);
    bool found = false;
    for (const Diagnostic& d : diags.Items()) {
        if (d.code != "play.repeat.outside") continue;
        found = true;
        ALICE_CHECK(d.hint.find("repeat:") != std::string::npos);
        ALICE_CHECK(d.mark.Valid());
    }
    ALICE_CHECK(found);
}

ALICE_TEST(PlayRepeat, NestedRepeatIsAnError) {
    MiniGame g("  - name: Outer\n    repeat: rows\n    children:\n      - name: Inner\n        repeat: rows\n", kRowsTable);
    DiagnosticBag diags;
    ALICE_CHECK(play::Game::Load(g.Path(), diags) == nullptr);
    usize n = 0;
    for (const Diagnostic& d : diags.Items()) {
        if (d.code == "play.repeat.nested") {
            ++n;
            ALICE_CHECK(!d.hint.empty());
            ALICE_CHECK(d.mark.Valid());
            ALICE_CHECK(d.file.ends_with("main.scene.yaml"));
        }
    }
    ALICE_CHECK_EQ(static_cast<u64>(n), 1u);   // 바깥 행 수만큼 반복하지 않는다 — 위치가 같은 같은 실수다
}
