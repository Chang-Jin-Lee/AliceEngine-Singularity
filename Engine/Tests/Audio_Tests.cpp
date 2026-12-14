// SPDX-License-Identifier: MIT
// 합성음 — 재생 장치 없이 PCM 만 확인한다.
#include "TestFramework.h"

#include "Audio/SynthAudio.h"

#include <algorithm>
#include <cstdlib>

using namespace alice;

namespace {
i32 Peak(const std::vector<i16>& pcm) {
    i32 p = 0;
    for (i16 s : pcm) p = std::max(p, std::abs(static_cast<i32>(s)));
    return p;
}
} // namespace

ALICE_TEST(SynthAudio, LengthFollowsDuration) {
    const auto pcm = audio::SynthesizeTone("sine", 440, 440, 0.5, 0.01, 0.6);
    ALICE_CHECK_EQ(static_cast<u64>(pcm.size()), static_cast<u64>(22050));
    ALICE_CHECK(Peak(pcm) > 10000);
}

ALICE_TEST(SynthAudio, ZeroStartFrequencyIsNotSilent) {
    // w1 Qwen 리뷰(PR #8): freq [0, x] 면 위상이 멈춰 무음이 됐다.
    for (const char* wave : {"sine", "square", "triangle", "saw", "noise"}) {
        const auto pcm = audio::SynthesizeTone(wave, 0, 300, 0.2, 0.0, 0.6);
        ALICE_CHECK_MSG(Peak(pcm) > 1000, wave);
    }
}
