// SPDX-License-Identifier: MIT
// AliceEngine-Singularity — Play/Driver.cpp
//
// 순서가 계약이다. 소리는 스텝 직후·그리기 전(그리기와 present 의 vsync 대기만큼 늦지 않게),
// present 는 루프가 프로파일러 프레임을 닫은 뒤.
#include "Play/Driver.h"

#include <utility>

namespace alice::play {

FrameDriver::FrameDriver(Game& game, runtime::FrameLoop& loop, HostHooks hooks)
    : m_game(game), m_loop(loop), m_hooks(std::move(hooks)) {
    m_callbacks.simulate = [this](const runtime::FixedStep&) { m_game.Tick(m_held); };
    m_callbacks.audio = [this](const runtime::FrameTiming&) {
        for (const SoundRequest& s : m_game.TakeSounds()) {
            if (m_hooks.playSound) m_hooks.playSound(s);
        }
        if (m_hooks.updateAudio) m_hooks.updateAudio();
    };
    // Play 의 Frame 은 아직 보간하지 않는다(현재 상태만 그린다). alpha 는 쓰지 않는다.
    m_callbacks.render = [this](const runtime::FrameTiming&) {
        if (!m_visible) return;
        m_game.BuildFrame(m_frame);
        if (m_hooks.draw) m_hooks.draw(m_frame);
    };
    m_callbacks.present = [this](const runtime::FrameTiming&) {
        if (m_visible && m_hooks.present) m_hooks.present();
    };
}

runtime::FrameTiming FrameDriver::RunFrame() {
    m_held = m_hooks.sampleInput ? m_hooks.sampleInput() : std::set<std::string>{};
    m_visible = m_hooks.visible ? m_hooks.visible() : true;
    return m_loop.Advance(m_callbacks);
}

} // namespace alice::play
