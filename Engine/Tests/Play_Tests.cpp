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

// ── animator: 포즈 이름과 시각을 렌더러에 넘긴다 (MON-09 S5) ─────────────────
ALICE_TEST(PlayAnimator, AnimatorFillsPoseAndScaledTime) {
    MiniGame g("  - name: Guest\n    components:\n      mesh: { asset: characters/x }\n"
               "      animator: { pose: idle, speed: 2 }\n"
               "  - name: Statue\n    components:\n      mesh: { asset: characters/x }\n");
    std::filesystem::create_directories(g.dir / "Assets" / "characters");
    g.WriteGlbHeader("Assets/characters/x.glb");
    DiagnosticBag diags;
    auto game = play::Game::Load(g.Path(), diags);
    ALICE_REQUIRE_MSG(game != nullptr, diags.ToPretty());
    for (int i = 0; i < 30; ++i) game->Tick({});
    play::Frame f;
    game->BuildFrame(f);
    ALICE_REQUIRE(f.meshes.size() == 2);
    ALICE_CHECK_EQ(f.meshes[0].pose, std::string("idle"));
    // 시각 = 게임 시간(틱 × 고정 스텝) × speed. 벽시계가 아니라서 리플레이마다 같다.
    const double expected = static_cast<double>(game->TickCount()) * game->FixedDelta() * 2.0;
    ALICE_CHECK(expected > 0);
    ALICE_CHECK(std::abs(f.meshes[0].poseTime - expected) < 1e-9);
    // animator 가 없는 모델은 지금처럼 정적이다.
    ALICE_CHECK(f.meshes[1].pose.empty());
    ALICE_CHECK_EQ(f.meshes[1].poseTime, 0.0);
}

ALICE_TEST(PlayAnimator, BindPoseFollowsState) {
    MiniGame g("  - name: Server\n    components:\n      mesh: { asset: characters/x }\n"
               "      animator: { pose: idle }\n"
               "      bind: { pose: 'math.select(count > 3, \"walk\", \"idle\")' }\n");
    std::filesystem::create_directories(g.dir / "Assets" / "characters");
    g.WriteGlbHeader("Assets/characters/x.glb");
    DiagnosticBag diags;
    auto game = play::Game::Load(g.Path(), diags);
    ALICE_REQUIRE_MSG(game != nullptr, diags.ToPretty());
    play::Frame f;
    game->BuildFrame(f);
    ALICE_REQUIRE(f.meshes.size() == 1);
    ALICE_CHECK_EQ(f.meshes[0].pose, std::string("idle"));
    for (int i = 0; i < 5; ++i) game->Tick({});   // count 가 매 틱 1 씩 오른다
    game->BuildFrame(f);
    ALICE_REQUIRE(f.meshes.size() == 1);
    ALICE_CHECK_EQ(f.meshes[0].pose, std::string("walk"));
}

ALICE_TEST(PlayAnimator, BindPoseTypoIsAnError) {
    MiniGame g("  - name: Server\n    components:\n      mesh: { asset: characters/x }\n"
               "      animator: { pose: idle }\n"
               "      bind: { pose: 'math.select(cuont > 3, \"walk\", \"idle\")' }\n");
    DiagnosticBag diags;
    ALICE_CHECK(play::Game::Load(g.Path(), diags) == nullptr);
    ALICE_REQUIRE(HasCode(diags, "play.name.unknown"));
    ALICE_CHECK(diags.ToPretty().find("count") != std::string::npos);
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
