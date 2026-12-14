// SPDX-License-Identifier: MIT
// AliceEngine-Singularity — Runtime/Engine/FrameLoop.cpp
//
// 계약은 헤더에 있다. 여기서 지키는 것은 순서다:
// 시계 → 클램프(로그) → BeginFrame → 스텝들 → 렌더 → EndFrame.
// EndFrame 이 예산 검사를 하므로 존 "Frame" 은 EndFrame 전에 닫혀야 한다.
#include "Runtime/Engine/FrameLoop.h"

#include "Foundation/Log.h"
#include "Foundation/Profiler.h"
#include "Foundation/Time.h"

#include <cmath>

namespace alice::runtime {

namespace {

constexpr const char* kChannel = "runtime";

// 초 → 나노초. 음수·NaN·u64 넘침은 0 으로 돌려 호출자가 거부하게 한다.
u64 SecondsToNanos(f64 seconds) noexcept {
    if (!std::isfinite(seconds) || seconds <= 0.0) return 0;
    const f64 ns = std::round(seconds * 1e9);
    if (ns >= 1.8e19) return 0;
    return static_cast<u64>(ns);
}

} // namespace

u64 SteadyFrameClock::NowNanos() noexcept { return SteadyNanos(); }

Result<FrameLoop> FrameLoop::Create(const FrameLoopConfig& config, IFrameClock& clock) {
    const u64 stepNs = SecondsToNanos(config.fixedDeltaSeconds);
    if (stepNs == 0) {
        return MakeError("runtime.loop.invalid_fixed_delta",
                         "fixed step must be a finite positive duration of at least 1ns",
                         "project.yaml 의 simulation.tickRate 를 양의 정수로 두거나 "
                         "fixedDeltaSeconds 를 1.0/60.0 같은 양수로 주십시오");
    }
    const u64 maxDeltaNs = SecondsToNanos(config.maxFrameDeltaSeconds);
    if (maxDeltaNs < stepNs) {
        return MakeError("runtime.loop.invalid_clamp",
                         "max frame delta must be finite and at least one fixed step",
                         "maxFrameDeltaSeconds 를 fixedDeltaSeconds 이상으로 주십시오 (기본 0.1 = 100ms)");
    }
    return FrameLoop(config, clock, stepNs, maxDeltaNs);
}

FrameLoop::FrameLoop(const FrameLoopConfig& config, IFrameClock& clock, u64 stepNs, u64 maxDeltaNs) noexcept
    : m_config(config), m_clock(&clock), m_stepNs(stepNs), m_maxDeltaNs(maxDeltaNs) {}

FrameTiming FrameLoop::Advance(const FrameCallbacks& callbacks) {
    FrameTiming t;
    t.frameIndex = m_frameIndex;

    const u64 now = m_clock->NowNanos();
    if (m_started && now > m_lastNs) t.rawDeltaNs = now - m_lastNs;
    m_lastNs  = now;
    m_started = true;

    t.deltaNs = t.rawDeltaNs;
    Log::SetFrame(m_frameIndex);
    if (t.deltaNs > m_maxDeltaNs) {
        t.deltaNs = m_maxDeltaNs;
        t.clamped = true;
        ++m_clampCount;
        ALICE_LOG_WARN(kChannel, "runtime.frame.delta_clamped")
            .Msg("프레임 경과 시간이 상한을 넘어 잘랐다 (브레이크포인트·창 끌기·끊김)")
            .F("rawMs", NanosToMillis(t.rawDeltaNs))
            .F("clampedMs", NanosToMillis(t.deltaNs))
            .F("droppedMs", NanosToMillis(t.rawDeltaNs - t.deltaNs))
            .F("fixedStepMs", NanosToMillis(m_stepNs))
            .F("frame", m_frameIndex);
    }

    Profiler::BeginFrame(m_frameIndex);
    {
        ScopedZone frameZone(kFrameZone);
        m_accumulatorNs += t.deltaNs;
        while (m_accumulatorNs >= m_stepNs) {
            {
                ScopedZone stepZone(kSimulationZone);
                if (callbacks.simulate) callbacks.simulate(FixedStep{m_stepCount, m_config.fixedDeltaSeconds});
            }
            m_accumulatorNs -= m_stepNs;
            ++m_stepCount;
            ++t.steps;
        }
        t.alpha = static_cast<f64>(m_accumulatorNs) / static_cast<f64>(m_stepNs);
        {
            ScopedZone renderZone(kRenderZone);
            if (callbacks.render) callbacks.render(t);
        }
    }
    Profiler::EndFrame();

    ++m_frameIndex;
    return t;
}

std::vector<AppliedBudget> ApplyProjectBudgets(const doc::Value& projectRoot, DiagnosticBag& diagnostics) {
    std::vector<AppliedBudget> applied;
    Profiler::ClearBudgets();
    const doc::Value* budgets = projectRoot.IsMap() ? projectRoot.Find("budgets") : nullptr;
    if (!budgets || budgets->IsNull()) return applied;
    if (!budgets->IsMap()) {
        Diagnostic& d = diagnostics.Error("runtime.budget.not_map", "budgets must be a map of zone name to milliseconds");
        d.mark = budgets->mark;
        d.path = "budgets";
        d.hint = "budgets: { Frame: 16.6, Render: 8.0 } 처럼 존 이름과 밀리초를 짝지어 쓰십시오";
        return applied;
    }
    for (const doc::MapEntry& e : budgets->Entries()) {
        if (!e.value.IsNumber()) {
            Diagnostic& d = diagnostics.Error("runtime.budget.not_number",
                                              "budget for zone '" + e.key + "' is not a number");
            d.mark = e.value.mark;
            d.path = "budgets." + e.key;
            d.hint = "밀리초를 숫자로 쓰십시오. 예) " + e.key + ": 16.6 (따옴표·단위 없이)";
            continue;
        }
        const f64 ms = e.value.AsFloat();
        if (!std::isfinite(ms) || ms <= 0.0) {
            Diagnostic& d = diagnostics.Error("runtime.budget.non_positive",
                                              "budget for zone '" + e.key + "' must be a finite positive millisecond value");
            d.mark = e.value.mark;
            d.path = "budgets." + e.key;
            d.hint = "0 이하 예산은 매 프레임 초과로 잡혀 로그가 잡음이 됩니다. 60fps 한 프레임이면 16.6 처럼 양수를 쓰고, "
                     "예산을 끄려면 이 줄을 지우십시오";
            continue;
        }
        Profiler::SetBudgetMs(e.key, ms);
        applied.push_back(AppliedBudget{e.key, ms});
    }
    return applied;
}

} // namespace alice::runtime
