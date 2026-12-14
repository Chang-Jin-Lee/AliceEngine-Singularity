// SPDX-License-Identifier: MIT
// AlicePlayer 의 한 프레임(Play/Driver)을 창 없이 지킨다.
//
// 창 플레이어 Main.cpp 에는 OS 에 닿는 부분(메시지 펌프·키 상태·D3D·WinMM)만 남았고, 그 사이의 순서는
// FrameDriver 가 정한다. 여기서 가짜 호스트로 그 순서를 고정한다:
//   • 입력은 프레임마다 한 번 읽고, 그 프레임의 모든 스텝이 같은 입력을 본다
//   • 스텝 → 소리 → 그리기 → (프로파일러 프레임 닫힘) → present
//   • 보이지 않아도 판정과 소리는 계속되고, 그리기·present 만 멈춘다
// 그리고 흔들리는 프레임·클램프가 끼어도 게임 상태가 "같은 입력으로 같은 횟수 Tick" 과 비트 단위로 같다.
#include "TestFramework.h"

#include "Foundation/FileSystem.h"
#include "Foundation/Profiler.h"
#include "Play/Driver.h"
#include "Play/Eval.h"
#include "Play/Game.h"
#include "Runtime/Engine/FrameLoop.h"

#include <set>
#include <string>
#include <vector>

using namespace alice;
using namespace alice::runtime;

namespace {

std::unique_ptr<play::Game> Load(test::Context& aliceCtx) {
    DiagnosticBag diags;
    auto game = play::Game::Load(fs::Join(ALICE_REPO_DIR, "Games/PuddingBrake"), diags);
    if (!game) aliceCtx.Fail("Game::Load", diags.ToPretty(), __FILE__, __LINE__);
    return game;
}

FrameLoop MakeLoop(IFrameClock& clock, const play::Game& game) {
    FrameLoopConfig config;
    config.fixedDeltaSeconds = game.FixedDelta();
    config.maxStepsPerFrame = 8;   // AlicePlayer 와 같은 상한
    Result<FrameLoop> loop = FrameLoop::Create(config, clock);
    ALICE_ASSERT(loop.IsOk(), "player loop config must be valid");
    return std::move(loop.Value());
}

constexpr u64 kMs = 1'000'000;

} // namespace

ALICE_TEST(PlayDriver, HostFrameOrderAndPresentOutsideProfilerFrame) {
    auto game = Load(aliceCtx);
    ALICE_REQUIRE(game != nullptr);
    Profiler::Reset();
    Profiler::SetEnabled(true);
    ManualFrameClock clock;
    FrameLoop loop = MakeLoop(clock, *game);

    std::vector<std::string> events;
    bool presentAfterEndFrame = true;
    bool drewAfterTicks = true;
    play::HostHooks hooks;
    hooks.sampleInput = [&] { events.push_back("input"); return std::set<std::string>{"Drive"}; };
    hooks.visible = [] { return true; };
    hooks.playSound = [&](const play::SoundRequest&) { events.push_back("sound"); };
    hooks.updateAudio = [&] { events.push_back("audio"); };
    hooks.draw = [&](const play::Frame&) {
        events.push_back("draw");
        drewAfterTicks = drewAfterTicks && game->TickCount() == loop.StepCount();
    };
    hooks.present = [&] {
        events.push_back("present");
        FrameData closed;
        presentAfterEndFrame = presentAfterEndFrame && Profiler::LatestFrame(closed) &&
                               closed.frameIndex == loop.FrameIndex();   // 번호는 present 뒤에 오른다
    };
    play::FrameDriver driver(*game, loop, std::move(hooks));

    driver.RunFrame();
    clock.Advance(40 * kMs);   // 2 스텝
    const FrameTiming t = driver.RunFrame();
    ALICE_CHECK_EQ(t.steps, 2u);
    ALICE_CHECK(drewAfterTicks);
    ALICE_CHECK(presentAfterEndFrame);

    // 프레임마다: input, (sound)*, audio, draw, present. 입력은 스텝 수와 무관하게 한 번.
    std::vector<std::string> compact;
    for (const std::string& e : events) if (e != "sound") compact.push_back(e);
    const std::vector<std::string> expected = {"input", "audio", "draw", "present",
                                               "input", "audio", "draw", "present"};
    ALICE_REQUIRE(compact.size() == expected.size());
    for (usize i = 0; i < expected.size(); ++i) ALICE_CHECK_STR(compact[i], expected[i]);
    Profiler::Reset();
}

ALICE_TEST(PlayDriver, HiddenWindowKeepsSimulatingAndSoundingButSkipsDrawAndPresent) {
    auto game = Load(aliceCtx);
    ALICE_REQUIRE(game != nullptr);
    ManualFrameClock clock;
    FrameLoop loop = MakeLoop(clock, *game);

    u32 draws = 0, presents = 0, sounds = 0;
    play::HostHooks hooks;
    hooks.sampleInput = [] { return std::set<std::string>{"Drive"}; };
    hooks.visible = [] { return false; };   // 최소화
    hooks.playSound = [&](const play::SoundRequest&) { ++sounds; };
    hooks.draw = [&](const play::Frame&) { ++draws; };
    hooks.present = [&] { ++presents; };
    play::FrameDriver driver(*game, loop, std::move(hooks));

    driver.RunFrame();
    for (int i = 0; i < 30; ++i) {
        clock.Advance(16 * kMs);
        driver.RunFrame();
    }
    ALICE_CHECK(!driver.LastFrameVisible());
    ALICE_CHECK_EQ(draws, 0u);
    ALICE_CHECK_EQ(presents, 0u);
    ALICE_CHECK(game->TickCount() > 0);   // 게임 시간은 흐른다
    ALICE_CHECK(sounds > 0);              // 출발 소리(start.sound)는 보이지 않아도 난다
    ALICE_CHECK(game->TakeSounds().empty());   // 드라이버가 다 비웠다
}

ALICE_TEST(PlayDriver, JitteryFramesMatchPerFrameInputTicksBitForBit) {
    auto looped = Load(aliceCtx);
    auto direct = Load(aliceCtx);
    ALICE_REQUIRE(looped && direct);

    // 3~40ms 로 흔들리는 프레임, 0.5초 멈춤(클램프) 한 번. 처음 25 프레임만 Drive 를 누른다.
    const u64 frameMs[] = {7, 23, 16, 17, 40, 3, 11, 33, 16, 500, 9, 21, 16, 16, 28, 5};
    ManualFrameClock clock;
    FrameLoop loop = MakeLoop(clock, *looped);
    u64 frame = 0;
    std::vector<std::string> playedLooped;
    play::HostHooks hooks;
    hooks.sampleInput = [&] { return frame < 25 ? std::set<std::string>{"Drive"} : std::set<std::string>{}; };
    hooks.playSound = [&](const play::SoundRequest& s) { playedLooped.push_back(s.sound); };
    play::FrameDriver driver(*looped, loop, std::move(hooks));

    // 같은 입력 모델로 직접 굴린다: 프레임 f 의 입력을 그 프레임 스텝 수만큼.
    std::vector<std::string> playedDirect;
    auto replay = [&](u32 steps) {
        const std::set<std::string> held = frame < 25 ? std::set<std::string>{"Drive"} : std::set<std::string>{};
        for (u32 i = 0; i < steps; ++i) direct->Tick(held);
        for (const play::SoundRequest& s : direct->TakeSounds()) playedDirect.push_back(s.sound);
    };
    replay(driver.RunFrame().steps);
    ++frame;
    for (int round = 0; round < 20; ++round) {
        for (u64 ms : frameMs) {
            clock.Advance(ms * kMs);
            replay(driver.RunFrame().steps);
            ++frame;
        }
    }
    ALICE_CHECK(loop.ClampCount() > 0);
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
    ALICE_CHECK(!playedDirect.empty());
    ALICE_REQUIRE(playedLooped.size() == playedDirect.size());
    for (usize i = 0; i < playedDirect.size(); ++i) ALICE_CHECK_STR(playedLooped[i], playedDirect[i]);
}
