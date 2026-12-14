// SPDX-License-Identifier: MIT
// AliceEngine-Singularity — Runtime/Engine/FrameLoop.h
//
// 판정은 고정 스텝이어야 재현되고, 그림은 가변 프레임이어야 부드럽다. 그 둘을 섞는 곳이 여기다.
//
// 왜 엔진 계층에 두는가: 첫 이식작(PuddingBrake)의 플레이어가 누산기·클램프를 손으로 짜 두었다.
// 호스트(창 플레이어, 에디터 Play, 헤드리스 리플레이)마다 같은 코드를 다시 짜면 클램프 값과
// 남은 시간 처리 방식이 조금씩 어긋나고, 같은 입력이 호스트마다 다른 스텝 수를 낸다.
//
// 무엇을 하지 않는가:
//   • OS 메시지 펌프·창 수명은 호스트 몫이다. 루프는 "한 프레임 진행"만 안다(Advance).
//   • 렌더 제출은 콜백 뒤에 있다. RHI·Render 를 모른다 (CMake 의 Runtime 헤더 검사가 막는다).
//   • 시계를 직접 읽지 않는다. IFrameClock 을 주입받아, 테스트는 잠들지 않고 결정적으로 돈다.
//
// 한 번의 Advance:
//   1. 시계 차이를 잰다. 첫 호출은 기준점만 잡고 0 으로 친다.
//   2. maxStepsPerFrame × 스텝을 넘으면 자르고 "runtime.frame.delta_clamped" 를 남긴다.
//      브레이크포인트 한 번, 창 끌기 한 번에 수백 스텝이 몰아쳐 물리가 폭발하지 않게.
//   3. Profiler::BeginFrame → 존 "Frame" ( "Simulation" × 스텝 수, "Audio", "Render" ) → EndFrame.
//      project.yaml 의 budgets 가 이 존 이름에 걸린다 (ApplyProjectBudgets).
//   4. EndFrame **뒤에** present. vsync 대기는 일이 아니라 기다림이라 예산에 넣지 않는다.
//   남은 시간 / 스텝 = alpha. 렌더는 이전·현재 상태를 alpha 로 보간할 수 있다.
//
// 누산은 정수 나노초다. 부동소수 누적 오차 때문에 같은 시계 열이 다른 스텝 수를 내지 않게.
#pragma once

#include "Doc/Value.h"
#include "Foundation/Diagnostic.h"
#include "Foundation/Result.h"

#include <functional>
#include <string>
#include <vector>

namespace alice::runtime {

// ── 시계 ───────────────────────────────────────────────────────────────────
/// 루프가 읽는 유일한 시간원. 단조 증가 나노초여야 한다(뒤로 가면 그 프레임은 0 으로 친다).
class IFrameClock {
public:
    virtual ~IFrameClock() = default;
    virtual u64 NowNanos() noexcept = 0;
};

/// 실제 플레이용. Foundation 의 steady_clock.
class SteadyFrameClock final : public IFrameClock {
public:
    u64 NowNanos() noexcept override;
};

/// 테스트·헤드리스용. 사람이 시간을 민다 — 잠들지 않는다.
class ManualFrameClock final : public IFrameClock {
public:
    explicit ManualFrameClock(u64 startNs = 0) noexcept : m_now(startNs) {}
    u64  NowNanos() noexcept override { return m_now; }
    void Advance(u64 ns) noexcept { m_now += ns; }
    void Set(u64 ns) noexcept { m_now = ns; }

private:
    u64 m_now;
};

// ── 설정과 콜백 ───────────────────────────────────────────────────────────
struct FrameLoopConfig {
    /// 고정 스텝(초). 규칙·물리가 이 간격으로만 돈다. project.yaml simulation.tickRate 의 역수.
    f64 fixedDeltaSeconds = 1.0 / 60.0;
    /// 한 프레임에 돌릴 수 있는 최대 스텝 수 = 델타 클램프. 경과가 이 × 스텝을 넘으면 넘는 부분을 버린다.
    /// 상한을 초가 아니라 스텝으로 두는 이유: 초를 나노초로 반올림하면 n·스텝보다 몇 ns 짧아져
    /// 클램프된 프레임이 n-1 스텝만 도는 경우가 생긴다. 스텝으로 두면 클램프된 프레임은 정확히 n 스텝이다.
    /// 기본 6 = 60Hz 에서 100ms. 베이스 엔진의 presentMs 가 100ms 에서 포화된 것이 이 상한 때문이었다
    /// — 측정치가 상한에 붙어 있으면 클램프를 의심하라.
    u32 maxStepsPerFrame = 6;
};

/// 고정 스텝 하나.
struct FixedStep {
    u64 stepIndex    = 0;   ///< 루프 생성 이후 0 부터 센 전체 스텝 번호
    f64 deltaSeconds = 0;   ///< 항상 config.fixedDeltaSeconds 그대로 (반올림한 나노초가 아니라)
};

/// 한 프레임의 시간 기록. 렌더 콜백과 Advance 반환값이 같은 것을 본다.
struct FrameTiming {
    u64  frameIndex = 0;
    u64  rawDeltaNs = 0;     ///< 시계가 말한 경과
    u64  deltaNs    = 0;     ///< 클램프 뒤 실제로 누산한 경과
    u32  steps      = 0;     ///< 이번 프레임에 돈 고정 스텝 수
    f64  alpha      = 0;     ///< 남은 누산 / 스텝, [0, 1). 렌더 보간 계수
    bool clamped    = false;
};

/// 호스트가 꽂는 갈래. 비어 있는 콜백은 건너뛴다. 한 프레임의 호출 순서:
///   simulate × steps → audio → render → (Profiler::EndFrame) → present
/// render 는 그래픽 API 를 모른다 — 호스트가 자기 렌더러로 제출한다.
/// present 는 프로파일러 프레임 밖이다: vsync 로 막히는 시간이 Frame·Render 예산을 매 프레임 넘기지 않게.
struct FrameCallbacks {
    std::function<void(const FixedStep&)>   simulate;
    std::function<void(const FrameTiming&)> audio;
    std::function<void(const FrameTiming&)> render;
    std::function<void(const FrameTiming&)> present;
};

/// 프로파일러 존 이름. project.yaml budgets 의 키로 쓴다. 바꾸면 사용자 예산이 조용히 끊긴다.
inline constexpr const char* kFrameZone      = "Frame";
inline constexpr const char* kSimulationZone = "Simulation";
inline constexpr const char* kAudioZone      = "Audio";
inline constexpr const char* kRenderZone     = "Render";

/// 예산 하한(ms). 이보다 작은 예산은 매 프레임 초과라 로그가 잡음이 된다.
/// Schema/CoreSchemas.cpp 의 project.budgets Min 과 같은 값이어야 check 와 실행이 같은 판정을 낸다.
inline constexpr f64 kMinBudgetMs = 0.001;

// ── 루프 ───────────────────────────────────────────────────────────────────
class FrameLoop {
public:
    /// 설정을 검사한다. 시계는 루프보다 오래 살아야 한다(빌려 쓴다).
    ///   runtime.loop.invalid_fixed_delta — 0 이하·NaN·1ns 미만 스텝
    ///   runtime.loop.invalid_clamp       — maxStepsPerFrame 이 0 이거나 n·스텝이 u64 를 넘친다
    static Result<FrameLoop> Create(const FrameLoopConfig& config, IFrameClock& clock);

    /// 한 프레임 진행. simulate 를 0..maxStepsPerFrame 번, audio·render·present 를 정확히 한 번씩 부른다.
    FrameTiming Advance(const FrameCallbacks& callbacks);

    u64 FrameIndex() const noexcept { return m_frameIndex; }   ///< 다음 Advance 의 프레임 번호
    u64 StepCount() const noexcept { return m_stepCount; }
    u64 ClampCount() const noexcept { return m_clampCount; }
    u64 AccumulatedNs() const noexcept { return m_accumulatorNs; }
    u64 FixedStepNs() const noexcept { return m_stepNs; }
    u64 MaxFrameDeltaNs() const noexcept { return m_maxDeltaNs; }
    const FrameLoopConfig& Config() const noexcept { return m_config; }

private:
    FrameLoop(const FrameLoopConfig& config, IFrameClock& clock, u64 stepNs) noexcept;

    FrameLoopConfig m_config;
    IFrameClock*    m_clock;
    u64             m_stepNs;
    u64             m_maxDeltaNs;
    u64             m_accumulatorNs = 0;
    u64             m_lastNs        = 0;
    bool            m_started       = false;
    u64             m_frameIndex    = 0;
    u64             m_stepCount     = 0;
    u64             m_clampCount    = 0;
};

// ── 예산 ───────────────────────────────────────────────────────────────────
struct AppliedBudget {
    std::string zone;
    f64         budgetMs = 0;
};

/// project 문서 루트의 budgets 를 Profiler 에 주입한다. **문서가 예산의 정본**이라 먼저 기존 예산을 지운다.
/// 잘못된 항목은 건너뛰고 진단(코드·위치·고치는 법)을 남긴다. 나머지는 그대로 적용한다.
///   runtime.budget.not_map      — budgets 가 맵이 아니다
///   runtime.budget.not_number   — 값이 숫자가 아니다
///   runtime.budget.below_minimum — kMinBudgetMs 미만·무한대 (매 프레임 초과로 로그가 잡음이 된다)
std::vector<AppliedBudget> ApplyProjectBudgets(const doc::Value& projectRoot, DiagnosticBag& diagnostics);

} // namespace alice::runtime
