// SPDX-License-Identifier: MIT
#include "Audio/SynthAudio.h"

#include "Doc/Document.h"
#include "Foundation/FileSystem.h"
#include "Foundation/Log.h"

#include <algorithm>
#include <cmath>
#include <map>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#endif

namespace alice::audio {

constexpr u32 kRate = 44100;

std::vector<i16> SynthesizeTone(std::string_view wave, f64 f0, f64 f1, f64 duration, f64 attack,
                                f64 volume, u32 seed) {
    const usize n = static_cast<usize>(std::max(0.0, duration) * kRate);
    std::vector<i16> out(n);
    f64 phase = 0;
    u32 rng = seed ? seed : 1;
    f64 noiseHold = 0;
    for (usize i = 0; i < n; ++i) {
        const f64 t = static_cast<f64>(i) / kRate;
        const f64 k = n > 1 ? static_cast<f64>(i) / static_cast<f64>(n - 1) : 0;
        // 지수 보간 — 귀는 주파수를 로그로 듣는다.
        // 시작 주파수 0 이면 위상이 안 움직여 무음이 된다 — 배율에도 같은 하한을 쓴다.
        const f64 f = std::max(f0, 1.0) * std::pow(std::max(f1, 1.0) / std::max(f0, 1.0), k);
        phase += f / kRate;
        phase -= std::floor(phase);
        f64 s;
        if (wave == "square") s = phase < 0.5 ? 1 : -1;
        else if (wave == "triangle") s = 4 * std::fabs(phase - 0.5) - 1;
        else if (wave == "saw") s = 2 * phase - 1;
        else if (wave == "noise") {
            // 주파수에 맞춰 값을 유지하는 노이즈 — 낮을수록 '철퍽' 처럼 둔탁하다.
            if (phase < f / kRate) {
                rng = rng * 1664525u + 1013904223u;
                noiseHold = static_cast<f64>(rng >> 8) / static_cast<f64>(1u << 24) * 2 - 1;
            }
            s = noiseHold;
        } else s = std::sin(2 * 3.14159265358979 * phase);
        const f64 env = std::min(1.0, attack > 0 ? t / attack : 1.0) * std::pow(1 - k, 1.6);
        out[i] = static_cast<i16>(std::clamp(s * env * volume, -1.0, 1.0) * 30000);
    }
    return out;
}

namespace {

std::vector<i16> LoadWav16(const std::string& path) {
    auto bytes = fs::ReadBinaryFile(path);
    if (!bytes || bytes->size() < 44) return {};
    const std::vector<u8>& b = bytes.Value();
    // u32 로 올린 뒤 민다. int 로 승격된 채 << 24 하면 128 이상 바이트가 부호 비트에 닿는다.
    auto u32at = [&](usize o) {
        return static_cast<u32>(b[o]) | (static_cast<u32>(b[o + 1]) << 8) | (static_cast<u32>(b[o + 2]) << 16) |
               (static_cast<u32>(b[o + 3]) << 24);
    };
    auto u16at = [&](usize o) { return static_cast<u16>(b[o] | (b[o + 1] << 8)); };
    if (std::memcmp(b.data(), "RIFF", 4) != 0 || std::memcmp(b.data() + 8, "WAVE", 4) != 0) return {};
    usize p = 12;
    u16 format = 0, channels = 0, bits = 0;
    u32 rate = 0;
    bool haveFmt = false;
    while (p + 8 <= b.size()) {
        const usize size = u32at(p + 4);
        const usize body = p + 8;
        if (size > b.size() - body) break;   // 잘린 파일: 청크가 파일 끝을 넘는다
        if (std::memcmp(&b[p], "fmt ", 4) == 0 && size >= 16) {
            format = u16at(body);
            channels = u16at(body + 2);
            rate = u32at(body + 4);
            bits = u16at(body + 14);
            haveFmt = true;
        } else if (std::memcmp(&b[p], "data", 4) == 0) {
            // 16비트 PCM 만. 채널·샘플레이트가 0 이면 나눗셈·무한 루프가 되므로 받지 않는다.
            if (!haveFmt || format != 1 || bits != 16 || channels == 0 || channels > 8 || rate < 1000) return {};
            const usize frames = size / (2u * channels);
            std::vector<i16> out;
            // 단순 리샘플(최근접) + 모노 다운믹스. 효과음 용도라 충분하다.
            const f64 step = static_cast<f64>(rate) / kRate;
            out.reserve(static_cast<usize>(static_cast<f64>(frames) / step) + 1);
            for (f64 f = 0; f < static_cast<f64>(frames); f += step) {
                i32 acc = 0;
                for (u16 c = 0; c < channels; ++c) {
                    acc += static_cast<i16>(u16at(body + (static_cast<usize>(f) * channels + c) * 2));
                }
                out.push_back(static_cast<i16>(acc / channels));
            }
            return out;
        }
        p = body + size + (size & 1);
    }
    return {};
}

} // namespace

struct SynthAudio::Impl {
    std::map<std::string, std::vector<std::vector<i16>>> cache;
    std::map<std::string, u32> pickCounter;
    bool muted = false;
#ifdef _WIN32
    struct Voice {
        HWAVEOUT out = nullptr;
        WAVEHDR hdr{};
        std::vector<i16> pcm;
    };
    std::vector<std::unique_ptr<Voice>> voices;
#endif

    const std::vector<std::vector<i16>>& Load(const std::string& path) {
        auto it = cache.find(path);
        if (it != cache.end()) return it->second;
        std::vector<std::vector<i16>> variations;
        doc::Document d;
        DiagnosticBag diags;
        if (doc::LoadDocument(path, d, diags)) {
            const doc::Value& vars = d.root["variations"];
            for (usize i = 0; i < vars.Size(); ++i) {
                const doc::Value& v = vars.At(i);
                if (const doc::Value* s = v.Find("synth")) {
                    const doc::Value& f = (*s)["freq"];
                    variations.push_back(SynthesizeTone(
                        s->Has("wave") ? (*s)["wave"].AsString() : std::string("sine"), f.At(0).AsFloat(),
                        f.At(1).AsFloat(), s->Has("duration") ? (*s)["duration"].AsFloat() : 0.15,
                        s->Has("attack") ? (*s)["attack"].AsFloat() : 0.005,
                        s->Has("volume") ? (*s)["volume"].AsFloat() : 0.6, static_cast<u32>(i + 7)));
                } else if (const doc::Value* a = v.Find("asset")) {
                    variations.push_back(LoadWav16(fs::Join(fs::ParentPath(path), a->AsString())));
                }
            }
        }
        if (variations.empty()) {
            ALICE_LOG_WARN("audio", "audio.sound.empty").Msg("소리를 만들지 못했다").F("path", path);
        }
        return cache[path] = std::move(variations);
    }
};

SynthAudio::SynthAudio() : m_impl(std::make_unique<Impl>()) {}

SynthAudio::~SynthAudio() {
#ifdef _WIN32
    for (auto& v : m_impl->voices) {
        waveOutReset(v->out);
        waveOutUnprepareHeader(v->out, &v->hdr, sizeof(WAVEHDR));
        waveOutClose(v->out);
    }
#endif
}

void SynthAudio::SetMuted(bool muted) { m_impl->muted = muted; }

void SynthAudio::Play(const std::string& path, f64 volume) {
    const auto& vars = m_impl->Load(path);
    if (vars.empty() || m_impl->muted) return;
    const std::vector<i16>& src = vars[m_impl->pickCounter[path]++ % vars.size()];
    if (src.empty()) return;
#ifdef _WIN32
    if (m_impl->voices.size() >= 12) return;   // 장치를 무한히 열지 않는다
    auto v = std::make_unique<Impl::Voice>();
    v->pcm = src;
    if (volume != 1.0) {
        for (i16& s : v->pcm) s = static_cast<i16>(std::clamp(s * volume, -32767.0, 32767.0));
    }
    WAVEFORMATEX wf{};
    wf.wFormatTag = WAVE_FORMAT_PCM;
    wf.nChannels = 1;
    wf.nSamplesPerSec = kRate;
    wf.wBitsPerSample = 16;
    wf.nBlockAlign = 2;
    wf.nAvgBytesPerSec = kRate * 2;
    if (waveOutOpen(&v->out, WAVE_MAPPER, &wf, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) return;
    v->hdr.lpData = reinterpret_cast<LPSTR>(v->pcm.data());
    v->hdr.dwBufferLength = static_cast<DWORD>(v->pcm.size() * sizeof(i16));
    if (waveOutPrepareHeader(v->out, &v->hdr, sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
        waveOutClose(v->out);
        return;
    }
    if (waveOutWrite(v->out, &v->hdr, sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
        // 실패하면 WHDR_DONE 이 영영 서지 않아 Update 가 이 보이스를 못 치운다(장치 누수 + 12개 상한에 갇힘).
        waveOutUnprepareHeader(v->out, &v->hdr, sizeof(WAVEHDR));
        waveOutClose(v->out);
        return;
    }
    m_impl->voices.push_back(std::move(v));
#else
    (void)volume;
#endif
}

void SynthAudio::Update() {
#ifdef _WIN32
    auto& vs = m_impl->voices;
    for (auto it = vs.begin(); it != vs.end();) {
        if ((*it)->hdr.dwFlags & WHDR_DONE) {
            waveOutUnprepareHeader((*it)->out, &(*it)->hdr, sizeof(WAVEHDR));
            waveOutClose((*it)->out);
            it = vs.erase(it);
        } else ++it;
    }
#endif
}

} // namespace alice::audio
