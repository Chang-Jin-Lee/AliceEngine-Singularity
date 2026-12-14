// SPDX-License-Identifier: MIT
// AlicePlayer 가 손으로 짠 누산기 대신 Runtime FrameLoop 위에서 게임을 굴린다.
// 그 전환이 판정을 바꾸지 않는다는 증거: 들쭉날쭉한 렌더 프레임으로 루프를 돌린 게임과
// Tick 을 그냥 N 번 부른 게임이 **비트 단위로** 같은 상태에 있어야 한다.
// 고정 스텝의 존재 이유가 이것이다 — 판정은 스텝 수와 입력에만 달렸고 프레임 모양과는 무관하다.
#include "TestFramework.h"

#include "Foundation/FileSystem.h"
#include "Play/Eval.h"
#include "Play/Game.h"
#include "Runtime/Engine/FrameLoop.h"

#include <set>
#include <string>

using namespace alice;
using namespace alice::runtime;

namespace {

// 리플레이 "Drive*82, -..." 와 같은 입력: 처음 82 스텝 동안 Drive 를 누르고 그 뒤로 뗀다.
std::set<std::string> InputAt(u64 step) {
    if (step < 82) return {"Drive"};
    return {};
}

std::unique_ptr<play::Game> Load(test::Context& aliceCtx) {
    DiagnosticBag diags;
    auto game = play::Game::Load(fs::Join(ALICE_REPO_DIR, "Games/PuddingBrake"), diags);
    if (!game) aliceCtx.Fail("Game::Load", diags.ToPretty(), __FILE__, __LINE__);
    return game;
}

} // namespace

ALICE_TEST(PuddingBrake, FrameLoopWithJitteryFramesMatchesDirectTicksBitForBit) {
    auto looped = Load(aliceCtx);
    auto direct = Load(aliceCtx);
    ALICE_REQUIRE(looped && direct);

    // 3ms~40ms 로 흔들리는 프레임, 중간에 0.5초 멈춤(클램프) 한 번. 합계 ~5초.
    const u64 frameMs[] = {7, 23, 16, 17, 40, 3, 11, 33, 16, 500, 9, 21, 16, 16, 28, 5};
    ManualFrameClock clock;
    FrameLoopConfig config;
    config.fixedDeltaSeconds = looped->FixedDelta();
    Result<FrameLoop> loop = FrameLoop::Create(config, clock);
    ALICE_REQUIRE(loop);

    FrameCallbacks cb;
    cb.simulate = [&](const FixedStep& s) { looped->Tick(InputAt(s.stepIndex)); };
    loop->Advance(cb);
    for (int round = 0; round < 20; ++round) {
        for (u64 ms : frameMs) {
            clock.Advance(ms * 1'000'000);
            loop->Advance(cb);
        }
    }
    ALICE_CHECK(loop->ClampCount() > 0);   // 클램프가 끼어든 경로도 판정을 바꾸지 않는다
    const u64 steps = loop->StepCount();
    ALICE_REQUIRE(steps > 82);

    for (u64 i = 0; i < steps; ++i) direct->Tick(InputAt(i));

    ALICE_CHECK_EQ(looped->TickCount(), direct->TickCount());
    for (const char* name : {"x", "v", "t", "q", "u", "order", "lastStop", "predict"}) {
        Result<doc::Value> a = looped->Query(name);
        Result<doc::Value> b = direct->Query(name);
        ALICE_REQUIRE_MSG(a && b, name);
        // 근사 비교가 아니다. 같은 스텝·같은 입력이면 같은 비트여야 한다.
        ALICE_CHECK_MSG(a.Value().AsFloat() == b.Value().AsFloat(),
                        std::string(name) + " looped " + play::ToDisplay(a.Value()) +
                            " direct " + play::ToDisplay(b.Value()));
    }
    ALICE_CHECK_STR(play::ToDisplay(looped->Query("state").Value()),
                    play::ToDisplay(direct->Query("state").Value()));
}
