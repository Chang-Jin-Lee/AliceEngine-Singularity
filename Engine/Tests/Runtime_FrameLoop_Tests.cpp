// SPDX-License-Identifier: MIT
// 프레임 루프: 가짜 시계 열 하나가 정확히 몇 스텝을 내는지, 클램프가 언제 걸리고 무엇을 남기는지,
// 프로파일러 프레임과 project.yaml budgets 가 실제로 물렸는지.
// 시계를 주입하므로 이 파일의 어떤 테스트도 잠들지 않는다. 같은 시계 열이면 결과가 항상 같다.
#include "TestFramework.h"

#include "Doc/Document.h"
#include "Foundation/Log.h"
#include "Foundation/Profiler.h"
#include "Foundation/Time.h"
#include "Runtime/Engine/FrameLoop.h"
#include "Schema/Registry.h"
#include "Schema/Validator.h"

#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <vector>

using namespace alice;
using namespace alice::runtime;

namespace {

constexpr u64 kMs = 1'000'000;

class RecordSink : public ILogSink {
public:
    void Write(const LogRecord& record) override { records.push_back(record); }
    std::vector<LogRecord> records;
};

// 테스트 러너의 기본 싱크·레벨을 잠시 바꾸고 되돌린다. 다른 테스트로 로그가 새지 않게.
struct LogCapture {
    std::shared_ptr<RecordSink> sink = std::make_shared<RecordSink>();
    LogLevel previous = Log::GetLevel();
    LogCapture() {
        Log::RemoveAllSinks();
        Log::AddSink(sink);
        Log::SetLevel(LogLevel::Trace);
    }
    ~LogCapture() {
        Log::RemoveAllSinks();
        Log::SetLevel(previous);
    }
    std::vector<const LogRecord*> Events(std::string_view event) const {
        std::vector<const LogRecord*> out;
        for (const LogRecord& r : sink->records) if (r.event == event) out.push_back(&r);
        return out;
    }
};

const LogField* FieldOf(const LogRecord& r, std::string_view name) {
    for (const LogField& f : r.fields) if (f.name == name) return &f;
    return nullptr;
}

FrameLoop MakeLoop(IFrameClock& clock, f64 fixed, u32 maxSteps = 6) {
    FrameLoopConfig config;
    config.fixedDeltaSeconds = fixed;
    config.maxStepsPerFrame = maxSteps;
    Result<FrameLoop> loop = FrameLoop::Create(config, clock);
    ALICE_ASSERT(loop.IsOk(), "test loop config must be valid");
    return std::move(loop.Value());
}

// 프로파일러는 존 시간을 실제 시계(SteadyNanos)로 잰다 — 주입할 수 없다(Foundation 계약).
// 그래서 예산 테스트만은 실제 시간을 쓴다. 잠들지 않고 정해진 시간만큼 돈다.
void SpinFor(u64 ns) {
    const u64 start = SteadyNanos();
    while (SteadyNanos() - start < ns) {}
}

} // namespace

// ── 고정 스텝 ─────────────────────────────────────────────────────────────
ALICE_TEST(FrameLoop, DefaultsAreSixtyHertzAndSixStepClamp) {
    const FrameLoopConfig config;
    ALICE_CHECK_EQ(config.fixedDeltaSeconds, 1.0 / 60.0);
    ALICE_CHECK_EQ(config.maxStepsPerFrame, 6u);
    ManualFrameClock clock;
    Result<FrameLoop> loop = FrameLoop::Create(config, clock);
    ALICE_REQUIRE(loop);
    ALICE_CHECK_EQ(loop->FixedStepNs(), static_cast<u64>(16'666'667));
    ALICE_CHECK_EQ(loop->MaxFrameDeltaNs(), static_cast<u64>(6 * 16'666'667));   // ~100ms
}

ALICE_TEST(FrameLoop, StepCountAndAlphaFollowFakeClock) {
    ManualFrameClock clock(5 * kMs);   // 0 이 아닌 시작점 — 첫 프레임이 절대 시각을 경과로 오해하면 빨갛다
    FrameLoop loop = MakeLoop(clock, 0.010, 10);   // 상한 100ms — 아래 99ms 프레임은 자르지 않는다

    std::vector<u64> stepIndices;
    std::vector<f64> stepDeltas;
    std::vector<FrameTiming> rendered;
    FrameCallbacks cb;
    cb.simulate = [&](const FixedStep& s) { stepIndices.push_back(s.stepIndex); stepDeltas.push_back(s.deltaSeconds); };
    cb.render = [&](const FrameTiming& t) { rendered.push_back(t); };

    // 경과(ms):         첫 프레임, 25,  4,   1,   99
    // 누산 후 스텝:      0,        2,   0,   1,   9
    // 남은 누산(ms):     0,        5,   9,   0,   9
    const u64 advance[5] = {0, 25 * kMs, 4 * kMs, 1 * kMs, 99 * kMs};
    const u32 expectedSteps[5] = {0, 2, 0, 1, 9};
    const f64 expectedAlpha[5] = {0.0, 0.5, 0.9, 0.0, 0.9};
    for (int i = 0; i < 5; ++i) {
        clock.Advance(advance[i]);
        const FrameTiming t = loop.Advance(cb);
        ALICE_CHECK_EQ(t.frameIndex, static_cast<u64>(i));
        ALICE_CHECK_EQ(t.steps, expectedSteps[i]);
        ALICE_CHECK_EQ(t.rawDeltaNs, advance[i]);
        ALICE_CHECK_MSG(std::fabs(t.alpha - expectedAlpha[i]) < 1e-12,
                        "frame " + std::to_string(i) + " alpha " + std::to_string(t.alpha));
        ALICE_CHECK(t.alpha >= 0.0 && t.alpha < 1.0);
        ALICE_CHECK(!t.clamped);
    }
    ALICE_CHECK_EQ(loop.StepCount(), static_cast<u64>(12));
    ALICE_CHECK_EQ(loop.AccumulatedNs(), 9 * kMs);
    ALICE_REQUIRE(stepIndices.size() == 12u);
    for (usize i = 0; i < stepIndices.size(); ++i) {
        ALICE_CHECK_EQ(stepIndices[i], static_cast<u64>(i));
        ALICE_CHECK_EQ(stepDeltas[i], 0.010);   // 설정값 그대로. 반올림한 나노초를 되돌린 값이 아니다
    }
    // 렌더는 프레임마다 정확히 한 번, 스텝이 끝난 뒤의 기록을 본다.
    ALICE_REQUIRE(rendered.size() == 5u);
    ALICE_CHECK_EQ(rendered[4].steps, 9u);
    ALICE_CHECK_EQ(rendered[4].alpha, 0.9);
}

ALICE_TEST(FrameLoop, HighRefreshFramesKeepRemainderAcrossFrames) {
    // 144Hz 화면에서 60Hz 판정: 1000 프레임 = 6.944444 초 → floor(6944444000 / 16666667) = 416 스텝.
    // 남은 시간을 프레임마다 버리는 구현이면 0 스텝이 된다.
    ManualFrameClock clock;
    FrameLoop loop = MakeLoop(clock, 1.0 / 60.0);
    const FrameCallbacks none;
    loop.Advance(none);
    for (int i = 0; i < 1000; ++i) {
        clock.Advance(6'944'444);
        loop.Advance(none);
    }
    ALICE_CHECK_EQ(loop.StepCount(), static_cast<u64>(416));
    ALICE_CHECK_EQ(loop.AccumulatedNs(), static_cast<u64>(6'944'444'000ull - 416ull * 16'666'667ull));
    ALICE_CHECK_EQ(loop.FrameIndex(), static_cast<u64>(1001));
}

ALICE_TEST(FrameLoop, BackwardsClockCountsAsZero) {
    ManualFrameClock clock(100 * kMs);
    FrameLoop loop = MakeLoop(clock, 0.010);
    const FrameCallbacks none;
    loop.Advance(none);
    clock.Set(50 * kMs);   // 뒤로 간 시계: u64 빼기가 넘쳐 수십억 스텝이 되면 안 된다
    const FrameTiming back = loop.Advance(none);
    ALICE_CHECK_EQ(back.rawDeltaNs, 0u);
    ALICE_CHECK_EQ(back.steps, 0u);
    clock.Advance(20 * kMs);   // 새 기준점(50ms)에서 다시 센다
    ALICE_CHECK_EQ(loop.Advance(none).steps, 2u);
}

// ── 클램프 ────────────────────────────────────────────────────────────────
ALICE_TEST(FrameLoop, ClampTriggersOnceAndLogsNumericRecord) {
    LogCapture capture;
    ManualFrameClock clock;
    FrameLoop loop = MakeLoop(clock, 1.0 / 60.0);   // 기본 상한 6 스텝 = 100,000,002ns
    const FrameCallbacks none;
    loop.Advance(none);

    clock.Advance(100 * kMs);   // 상한(100,000,002ns)보다 짧으면 자르지 않는다
    const FrameTiming edge = loop.Advance(none);
    ALICE_CHECK(!edge.clamped);
    ALICE_CHECK(capture.Events("runtime.frame.delta_clamped").empty());

    clock.Advance(5000 * kMs);   // 브레이크포인트에서 5초 멈췄다
    const FrameTiming stall = loop.Advance(none);
    ALICE_CHECK(stall.clamped);
    ALICE_CHECK_EQ(stall.rawDeltaNs, 5000 * kMs);
    ALICE_CHECK_EQ(stall.deltaNs, static_cast<u64>(6 * 16'666'667));
    // 300 스텝이 아니라 상한만큼만. 앞 프레임의 남은 시간(16666665ns)과 합쳐 6 스텝.
    ALICE_CHECK_EQ(stall.steps, 6u);
    ALICE_CHECK_EQ(loop.ClampCount(), static_cast<u64>(1));

    const auto records = capture.Events("runtime.frame.delta_clamped");
    ALICE_REQUIRE(records.size() == 1u);
    const LogRecord& r = *records[0];
    ALICE_CHECK(r.level == LogLevel::Warn);
    ALICE_CHECK_STR(std::string(r.channel), "runtime");
    ALICE_CHECK_EQ(r.frame, static_cast<u64>(2));   // Log::SetFrame 이 클램프 전에 프레임을 맞췄다
    const LogField* raw = FieldOf(r, "rawMs");
    const LogField* clamped = FieldOf(r, "clampedMs");
    const LogField* dropped = FieldOf(r, "droppedMs");
    const LogField* frame = FieldOf(r, "frame");
    ALICE_REQUIRE(raw && clamped && dropped && frame);
    // 숫자는 숫자로 — 문자열이면 AI 쪽 집계가 안 된다.
    ALICE_CHECK(raw->type == LogField::Type::Float && std::fabs(raw->f - 5000.0) < 1e-9);
    ALICE_CHECK(clamped->type == LogField::Type::Float && std::fabs(clamped->f - 100.000002) < 1e-9);
    ALICE_CHECK(dropped->type == LogField::Type::Float && std::fabs(dropped->f - 4899.999998) < 1e-9);
    ALICE_CHECK(frame->type == LogField::Type::Int && frame->i == 2);

    clock.Advance(16 * kMs);
    ALICE_CHECK(!loop.Advance(none).clamped);
    ALICE_CHECK_EQ(capture.Events("runtime.frame.delta_clamped").size(), 1u);
}

ALICE_TEST(FrameLoop, CreateRejectsBadConfigWithCodeAndHint) {
    ManualFrameClock clock;
    struct Case { f64 fixed; u32 maxSteps; const char* code; };
    const Case cases[] = {
        {0.0, 6, "runtime.loop.invalid_fixed_delta"},
        {-1.0 / 60.0, 6, "runtime.loop.invalid_fixed_delta"},
        {std::numeric_limits<f64>::quiet_NaN(), 6, "runtime.loop.invalid_fixed_delta"},
        {1e-12, 6, "runtime.loop.invalid_fixed_delta"},
        {1.0 / 60.0, 0, "runtime.loop.invalid_clamp"},
        {1e10, 6, "runtime.loop.invalid_clamp"},   // 6 × 1e19ns 는 u64 를 넘친다
    };
    for (const Case& c : cases) {
        FrameLoopConfig config;
        config.fixedDeltaSeconds = c.fixed;
        config.maxStepsPerFrame = c.maxSteps;
        Result<FrameLoop> loop = FrameLoop::Create(config, clock);
        ALICE_REQUIRE_MSG(loop.IsErr(), c.code);
        ALICE_CHECK_STR(loop.Error().code, c.code);
        ALICE_CHECK(!loop.Error().hint.empty());
    }
}

ALICE_TEST(FrameLoop, ClampedFrameRunsExactlyMaxSteps) {
    // 상한을 초로 받아 반올림하면 8 × 1/60 = 133,333,333ns < 8 × 16,666,667 = 133,333,336ns 라,
    // 남은 시간이 3ns 미만인 채로 클램프되면 7 스텝만 돈다. 상한은 스텝 수 그대로여야 한다.
    for (u64 carry : {0ull, 1ull, 2ull, 3ull, 16'666'666ull}) {
        ManualFrameClock clock;
        FrameLoop loop = MakeLoop(clock, 1.0 / 60.0, 8);
        const FrameCallbacks none;
        loop.Advance(none);
        clock.Advance(carry);
        ALICE_REQUIRE(loop.Advance(none).steps == 0u);
        clock.Advance(10'000 * kMs);
        const FrameTiming stall = loop.Advance(none);
        ALICE_CHECK(stall.clamped);
        ALICE_CHECK_MSG(stall.steps == 8u, "carry " + std::to_string(carry) + "ns → " + std::to_string(stall.steps));
    }
}

// ── 프로파일러 ────────────────────────────────────────────────────────────
ALICE_TEST(FrameLoop, ProfilerFramesAndZonesAreWired) {
    Profiler::Reset();
    Profiler::SetEnabled(true);
    ManualFrameClock clock;
    FrameLoop loop = MakeLoop(clock, 0.010);
    FrameCallbacks cb;
    cb.audio = [](const FrameTiming&) {};
    loop.Advance(cb);
    clock.Advance(10 * kMs);
    loop.Advance(cb);
    clock.Advance(30 * kMs);
    loop.Advance(cb);   // 프레임 2: 스텝 3

    FrameData frame;
    ALICE_REQUIRE(Profiler::LatestFrame(frame));
    ALICE_CHECK_EQ(frame.frameIndex, static_cast<u64>(2));
    ALICE_CHECK_EQ(Log::Frame(), static_cast<u64>(2));
    i32 frameZone = -1;
    u32 simulation = 0, audio = 0, render = 0;
    for (usize i = 0; i < frame.zones.size(); ++i) {
        if (std::string_view(frame.zones[i].name) == kFrameZone) frameZone = static_cast<i32>(i);
    }
    ALICE_REQUIRE(frameZone >= 0);
    for (const ZoneRecord& z : frame.zones) {
        const std::string_view name = z.name;
        if (name == kSimulationZone) { ++simulation; ALICE_CHECK_EQ(z.parent, frameZone); }
        if (name == kAudioZone) { ++audio; ALICE_CHECK_EQ(z.parent, frameZone); }
        if (name == kRenderZone) { ++render; ALICE_CHECK_EQ(z.parent, frameZone); }
    }
    ALICE_CHECK_EQ(audio, 1u);
    ALICE_CHECK_EQ(simulation, 3u);   // 스텝마다 존 하나 — 예산은 프레임 안의 합으로 걸린다
    ALICE_CHECK_EQ(render, 1u);
    ALICE_CHECK_EQ(Profiler::Stats().sampleCount, 3u);
    Profiler::Reset();
}

ALICE_TEST(FrameLoop, PresentRunsAfterEndFrameSoVsyncWaitIsNotBudgeted) {
    // vsync Present 는 16ms 가까이 막힌다. 예산 존 안에 있으면 Frame: 16.6 / Render: 8 이 매 프레임 넘는다.
    LogCapture capture;
    Profiler::Reset();
    Profiler::SetEnabled(true);
    Profiler::ClearBudgets();
    Profiler::SetBudgetMs(kFrameZone, 5.0);
    Profiler::SetBudgetMs(kRenderZone, 5.0);

    ManualFrameClock clock;
    FrameLoop loop = MakeLoop(clock, 0.010);
    std::vector<std::string> order;
    bool presentSawClosedFrame = false;
    FrameCallbacks cb;
    cb.audio = [&](const FrameTiming&) { order.push_back("audio"); };
    cb.render = [&](const FrameTiming&) { order.push_back("render"); };
    cb.present = [&](const FrameTiming& t) {
        order.push_back("present");
        FrameData closed;
        presentSawClosedFrame = Profiler::LatestFrame(closed) && closed.frameIndex == t.frameIndex;
        SpinFor(30 * kMs);   // 오래 걸리는 가짜 Present — 예산 5ms 의 여섯 배
    };
    const u64 before = Profiler::BudgetViolationCount();
    loop.Advance(cb);
    ALICE_CHECK(presentSawClosedFrame);
    ALICE_CHECK_EQ(Profiler::BudgetViolationCount() - before, static_cast<u64>(0));
    ALICE_CHECK(capture.Events("perf.budget.exceeded").empty());
    ALICE_REQUIRE(order.size() == 3u);
    ALICE_CHECK_STR(order[0], "audio");
    ALICE_CHECK_STR(order[1], "render");
    ALICE_CHECK_STR(order[2], "present");
    Profiler::ClearBudgets();
    Profiler::Reset();
}

// ── 예산 주입 ─────────────────────────────────────────────────────────────
ALICE_TEST(FrameLoop, ProjectBudgetsAreInjectedAndBadEntriesDiagnosed) {
    const char* text =
        "schema: alice/project/1\n"
        "name: BudgetProbe\n"
        "startScene: scenes/main.scene.yaml\n"
        "budgets:\n"
        "  Frame: 0.001\n"
        "  Render: 100000\n"
        "  Physics: \"2ms\"\n"
        "  Audio: 0\n";
    doc::Document project;
    DiagnosticBag parse;
    ALICE_REQUIRE_MSG(doc::ParseDocument(text, doc::Syntax::Yaml, "project.yaml", project, parse), parse.ToPretty());

    LogCapture capture;
    Profiler::Reset();
    Profiler::SetEnabled(true);
    Profiler::SetBudgetMs("Stale", 0.0);   // 문서가 정본이다 — 주입 전에 있던 예산은 사라져야 한다

    DiagnosticBag diags;
    const std::vector<AppliedBudget> applied = ApplyProjectBudgets(project.root, diags);
    ALICE_REQUIRE(applied.size() == 2u);
    ALICE_CHECK_STR(applied[0].zone, "Frame");
    ALICE_CHECK_EQ(applied[0].budgetMs, 0.001);
    ALICE_CHECK_STR(applied[1].zone, "Render");
    ALICE_CHECK_EQ(applied[1].budgetMs, 100000.0);

    // 진단 품질: 코드 + 위치(그 값의 줄) + 문서 경로 + 고치는 법.
    ALICE_REQUIRE(diags.ErrorCount() == 2u);
    const Diagnostic& notNumber = diags.Items()[0];
    ALICE_CHECK_STR(notNumber.code, "runtime.budget.not_number");
    ALICE_CHECK_EQ(notNumber.mark.line, 7u);
    ALICE_CHECK_STR(notNumber.path, "budgets.Physics");
    ALICE_CHECK(notNumber.hint.find("Physics: 16.6") != std::string::npos);
    const Diagnostic& nonPositive = diags.Items()[1];
    ALICE_CHECK_STR(nonPositive.code, "runtime.budget.below_minimum");
    ALICE_CHECK_EQ(nonPositive.mark.line, 8u);
    ALICE_CHECK_STR(nonPositive.path, "budgets.Audio");
    ALICE_CHECK(!nonPositive.hint.empty());

    // 주입된 예산이 루프의 존에 실제로 걸린다: Frame 은 넘고, Render 는 안 넘고, Stale 은 지워졌다.
    ManualFrameClock clock;
    FrameLoop loop = MakeLoop(clock, 0.010);
    const u64 before = Profiler::BudgetViolationCount();
    FrameCallbacks cb;
    cb.render = [](const FrameTiming&) {
        ScopedZone stale("Stale");
        SpinFor(20'000);   // 20µs > Frame 예산 1µs. 분해능(QPC 100ns)보다 충분히 길다
    };
    loop.Advance(cb);
    ALICE_CHECK_EQ(Profiler::BudgetViolationCount() - before, static_cast<u64>(1));
    const auto exceeded = capture.Events("perf.budget.exceeded");
    ALICE_REQUIRE(exceeded.size() == 1u);
    const LogField* zone = FieldOf(*exceeded[0], "zone");
    ALICE_REQUIRE(zone != nullptr);
    ALICE_CHECK_STR(zone->str, "Frame");

    Profiler::ClearBudgets();
    Profiler::Reset();
}

ALICE_TEST(FrameLoop, BudgetsThatAreNotAMapAreDiagnosed) {
    doc::Document project;
    DiagnosticBag parse;
    ALICE_REQUIRE(doc::ParseDocument("schema: alice/project/1\nbudgets: 16.6\n", doc::Syntax::Yaml,
                                     "project.yaml", project, parse));
    DiagnosticBag diags;
    ALICE_CHECK(ApplyProjectBudgets(project.root, diags).empty());
    ALICE_REQUIRE(diags.ErrorCount() == 1u);
    ALICE_CHECK_STR(diags.Items()[0].code, "runtime.budget.not_map");
    ALICE_CHECK_EQ(diags.Items()[0].mark.line, 2u);
    ALICE_CHECK(!diags.Items()[0].hint.empty());

    DiagnosticBag none;   // budgets 가 없으면 조용히 아무것도 안 한다
    ALICE_REQUIRE(doc::ParseDocument("schema: alice/project/1\n", doc::Syntax::Yaml, "p.yaml", project, parse));
    ALICE_CHECK(ApplyProjectBudgets(project.root, none).empty());
    ALICE_CHECK(none.Empty());
    Profiler::ClearBudgets();
}

ALICE_TEST(FrameLoop, SchemaAndRuntimeAgreeOnBudgetMinimum) {
    // 플레이어는 예산 진단에 실패하면 시작하지 않는다. 그러니 alice check(스키마)가 통과시킨 문서를
    // 런타임이 거부하면 안 된다 — 둘의 하한이 같아야 한다.
    struct Case { const char* value; bool ok; };
    const Case cases[] = {{"16.6", true}, {"0.001", true}, {"0.0009", false}, {"0", false}, {"-1", false}};
    const schema::Registry& registry = schema::Registry::Global();
    const schema::SchemaPtr projectSchema = registry.Find("alice/project/1");
    ALICE_REQUIRE(projectSchema != nullptr);
    for (const Case& c : cases) {
        const std::string text = std::string("schema: alice/project/1\nname: P\nstartScene: s.scene.yaml\n"
                                             "budgets:\n  Frame: ") + c.value + "\n";
        doc::Document project;
        DiagnosticBag parse;
        ALICE_REQUIRE(doc::ParseDocument(text, doc::Syntax::Yaml, "project.yaml", project, parse));
        DiagnosticBag checked;
        const bool schemaOk = schema::Validate(project.root, *projectSchema, registry, checked);
        DiagnosticBag applied;
        ApplyProjectBudgets(project.root, applied);
        ALICE_CHECK_MSG(schemaOk == c.ok, std::string("schema verdict for ") + c.value + ": " + checked.ToPretty());
        ALICE_CHECK_MSG(!applied.HasErrors() == c.ok, std::string("runtime verdict for ") + c.value);
    }
    Profiler::ClearBudgets();
}
