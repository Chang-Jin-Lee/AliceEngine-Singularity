// SPDX-License-Identifier: MIT
// AliceEngine-Singularity — Audio/SynthAudio.h
//
// sound 문서를 읽어 소리를 낸다. 지금은 synth(합성음)와 16비트 PCM wav 를 지원한다.
// 출력은 WinMM waveOut — Windows 에 늘 있고 서드파티가 아니다. 겹치는 소리는 장치를 여러 개
// 열어 OS 믹서에 맡긴다. 효과음 몇 개가 동시에 나는 미니게임에는 이걸로 충분하다.
// 음악 스트리밍·3D 감쇠가 필요해지면 XAudio2 로 옮긴다(역시 OS 제공).
#pragma once

#include "Foundation/Core.h"

#include <memory>
#include <string>
#include <vector>

namespace alice::audio {

/// synth 파라미터로 16비트 모노 44.1kHz PCM 을 만든다. 테스트에서 직접 부를 수 있게 공개한다.
std::vector<i16> SynthesizeTone(std::string_view wave, f64 freqStart, f64 freqEnd, f64 duration,
                                f64 attack, f64 volume, u32 seed = 1);

class SynthAudio {
public:
    SynthAudio();
    ~SynthAudio();

    /// soundDocPath 는 sound 문서의 절대 경로. 처음 부를 때 읽어 캐시한다.
    void Play(const std::string& soundDocPath, f64 volume = 1.0);
    /// 끝난 재생 장치를 닫는다. 매 프레임 한 번 부른다.
    void Update();
    void SetMuted(bool muted);

    struct Impl;
private:
    std::unique_ptr<Impl> m_impl;
};

} // namespace alice::audio
