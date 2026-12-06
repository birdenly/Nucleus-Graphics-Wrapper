#include "banner.hpp"
#include "config.hpp"
#include "log.hpp"
#include <windows.h>
#include <mmsystem.h>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace ngw {
namespace {

std::atomic<bool> g_soundPlayed{false};

std::vector<uint8_t> BuildChimeWav() {
    constexpr uint32_t sampleRate = 44100;
    constexpr uint32_t totalMs    = 280;
    constexpr uint32_t numSamples = (sampleRate * totalMs) / 1000;
    constexpr uint32_t dataBytes  = numSamples * sizeof(int16_t);
    constexpr uint32_t riffSize   = 36 + dataBytes;
    constexpr double   kTwoPi     = 6.28318530717958647692;

    std::vector<uint8_t> wav(44 + dataBytes, 0);
    auto writeU32 = [&](size_t off, uint32_t v) { std::memcpy(wav.data() + off, &v, 4); };
    auto writeU16 = [&](size_t off, uint16_t v) { std::memcpy(wav.data() + off, &v, 2); };

    std::memcpy(wav.data() + 0,  "RIFF", 4);
    writeU32(4, riffSize);
    std::memcpy(wav.data() + 8,  "WAVE", 4);
    std::memcpy(wav.data() + 12, "fmt ", 4);
    writeU32(16, 16);                 // PCM header size
    writeU16(20, 1);                  // PCM format
    writeU16(22, 1);                  // Mono
    writeU32(24, sampleRate);
    writeU32(28, sampleRate * 2);     // Byte rate
    writeU16(32, 2);                  // Block align
    writeU16(34, 16);                 // Bits per sample
    std::memcpy(wav.data() + 36, "data", 4);
    writeU32(40, dataBytes);

    int16_t* pcm = reinterpret_cast<int16_t*>(wav.data() + 44);
    constexpr double amp = 7200.0; // ~22% peak volume (clean & gentle)

    for (uint32_t i = 0; i < numSamples; ++i) {
        double t = static_cast<double>(i) / static_cast<double>(sampleRate);
        double sample = 0.0;

        // Note 1: C6 (1046.5 Hz), 0..140ms
        if (t < 0.140) {
            double env = (t < 0.004) ? (t / 0.004) : std::exp(-(t - 0.004) * 26.0);
            sample += env * (std::sin(kTwoPi * 1046.5 * t) + 0.15 * std::sin(kTwoPi * 2093.0 * t));
        }

        // Note 2: G6 (1568.0 Hz), 85..280ms
        if (t >= 0.085) {
            double t2 = t - 0.085;
            double env = (t2 < 0.004) ? (t2 / 0.004) : std::exp(-(t2 - 0.004) * 18.0);
            sample += env * (std::sin(kTwoPi * 1568.0 * t2) + 0.12 * std::sin(kTwoPi * 3136.0 * t2));
        }

        double scaled = sample * amp;
        if (scaled > 32767.0)  scaled = 32767.0;
        if (scaled < -32768.0) scaled = -32768.0;
        pcm[i] = static_cast<int16_t>(scaled);
    }

    return wav;
}

DWORD WINAPI SoundThread(LPVOID) {
    std::vector<uint8_t> wav = BuildChimeWav();
    PlaySoundW(reinterpret_cast<LPCWSTR>(wav.data()), nullptr, SND_MEMORY | SND_SYNC | SND_NODEFAULT);
    return 0;
}

} // namespace

void PlayHookSound() {
    if (!g_cfg.hookSound) return;
    if (g_soundPlayed.exchange(true, std::memory_order_acq_rel)) return;
    Log("[Misc] Playing hook confirmation sound");
    HANDLE t = CreateThread(nullptr, 0, SoundThread, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
}

}
