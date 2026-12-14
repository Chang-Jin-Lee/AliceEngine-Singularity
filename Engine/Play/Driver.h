// SPDX-License-Identifier: MIT
// AliceEngine-Singularity — Play/Driver.h
//
// 창 플레이어의 "한 프레임"을 창 없이 테스트할 수 있게 뺀 것.
//
// 왜 Tools 가 아니라 여기인가: AlicePlayer 의 루프 본문(입력 샘플 → 고정 스텝 → 소리 → 그리기 → present)
// 이 Win32 파일 안에만 있으면, 입력을 프레임마다 한 번 읽는지·보이지 않을 때도 판정과 소리가 계속되는지·
// present 가 예산 밖인지를 지키는 테스트를 붙일 수 없다. OS 에 닿는 부분만 HostHooks 로 받는다.
#pragma once

#include "Play/Game.h"
#include "Runtime/Engine/FrameLoop.h"

#include <functional>
#include <set>
#include <string>

namespace alice::play {

/// 호스트(창·장치)가 주는 것. 비어 있는 함수는 건너뛴다.
struct HostHooks {
    /// 이번 프레임에 눌린 행동. 프레임마다 한 번 읽고, 그 프레임의 모든 스텝이 같은 값을 본다.
    std::function<std::set<std::string>()>   sampleInput;
    /// false 면 그리지도 present 하지도 않는다. 판정과 소리는 계속된다(최소화해도 게임 시간은 흐른다).
    std::function<bool()>                    visible;
    std::function<void(const SoundRequest&)> playSound;
    std::function<void()>                    updateAudio;
    std::function<void(const Frame&)>        draw;
    /// 프로파일러 프레임 밖에서 불린다 — vsync 대기가 Frame·Render 예산을 넘기지 않게.
    std::function<void()>                    present;
};

class FrameDriver {
public:
    /// game·loop 는 드라이버보다 오래 살아야 한다(빌려 쓴다).
    FrameDriver(Game& game, runtime::FrameLoop& loop, HostHooks hooks);
    FrameDriver(const FrameDriver&) = delete;
    FrameDriver& operator=(const FrameDriver&) = delete;

    /// 호스트 프레임 하나: 입력 샘플 → loop.Advance(스텝들 → 소리 → 그리기 | EndFrame | present).
    runtime::FrameTiming RunFrame();

    /// 직전 RunFrame 이 그렸는지. 호스트가 최소화 중에 잠들지 판단한다.
    bool LastFrameVisible() const noexcept { return m_visible; }

private:
    Game&                    m_game;
    runtime::FrameLoop&      m_loop;
    HostHooks                m_hooks;
    std::set<std::string>    m_held;
    bool                     m_visible = true;
    Frame                    m_frame;
    runtime::FrameCallbacks  m_callbacks;
};

} // namespace alice::play
