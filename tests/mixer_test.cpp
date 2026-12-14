// Headless tests for the audio mixer.  g++ -std=c++17 tests/mixer_test.cpp -o mixer_test && ./mixer_test
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <vector>
#include "../src/mart_mixer.h"
using namespace mart;

static int g_fail = 0;
#define CHECK(c, ...) do { if (!(c)) { ++g_fail; std::printf("  FAIL: "); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static std::vector<int16_t> constClip(size_t frames, int16_t v) {
    std::vector<int16_t> d(frames * 2, v);
    return d;
}
static int peak(const std::vector<int16_t>& v, size_t a, size_t b) {
    int p = 0;
    for (size_t i = a * 2; i < b * 2 && i < v.size(); ++i) p = std::max(p, std::abs((int)v[i]));
    return p;
}

int main() {
    auto loopD = constClip(1000, 10000), hitD = constClip(300, 8000), mergeD = constClip(200, 20000), slideD = constClip(800, 12000);
    AudioBank b; b.ok = true;
    b.clip[0] = {loopD.data(), 1000}; b.clip[1] = {hitD.data(), 300};
    b.clip[2] = {mergeD.data(), 200}; b.clip[3] = {slideD.data(), 800};

    std::printf("[1] loop follows its gain and wraps\n");
    {
        Mixer m; m.setBank(b); m.setLoopGain(0.5f);
        std::vector<int16_t> o(44100 * 2);
        m.mix(o.data(), 44100);
        CHECK(peak(o, 0, 100) < 3000, "loop should fade in (start peak %d)", peak(o, 0, 100));
        int tail = peak(o, 40000, 44100);
        CHECK(tail > 4900 && tail < 5100, "loop gain 0.5 of 10000 should settle near 5000, got %d", tail);
        m.setLoopGain(0.f); m.mix(o.data(), 44100);
        CHECK(peak(o, 40000, 44100) <= 1, "loop should fade to silence, got %d", peak(o, 40000, 44100));
    }
    std::printf("[2] one-shots play once, then stop; overlapping triggers add up\n");
    {
        Mixer m; m.setBank(b); m.setLoopGain(0.f);
        std::vector<int16_t> o(2000 * 2);
        m.trigger(Mixer::Hit); m.mix(o.data(), 2000);
        CHECK(o[0] == 8000 && o[298 * 2] == 8000, "hit should play from the first sample");
        CHECK(peak(o, 300, 2000) == 0, "hit must stop after its length");
        m.trigger(Mixer::Hit); m.trigger(Mixer::Merge); m.mix(o.data(), 100);
        CHECK(o[0] == 28000, "hit + merge should sum to 28000, got %d", o[0]);
        m.trigger(Mixer::Hit); m.trigger(Mixer::Hit); m.trigger(Mixer::Merge); m.mix(o.data(), 10);
        CHECK(o[0] == 32767, "sum above full scale must clip to 32767, got %d (no wraparound)", o[0]);
    }
    std::printf("[3] re-triggering a busy Hit never drops it (voice stealing)\n");
    {
        Mixer m; m.setBank(b); m.setLoopGain(0.f);
        for (int i = 0; i < 40; ++i) m.trigger(Mixer::Hit);   // way more than the voice pool
        std::vector<int16_t> o(10 * 2);
        m.mix(o.data(), 10);
        CHECK(o[0] > 0, "still audible after a trigger flood");
    }
    std::printf("[4] slide loop fades in/out and restarts from the top\n");
    {
        Mixer m; m.setBank(b); m.setLoopGain(0.f);
        std::vector<int16_t> o(8000 * 2);
        m.mix(o.data(), 8000);
        CHECK(peak(o, 0, 8000) == 0, "slide silent while off");
        m.setSlide(true); m.mix(o.data(), 8000);
        int p = peak(o, 6000, 8000);
        CHECK(p > 9400 && p < 9700, "slide settles at 0.8 * 12000 = 9600, got %d", p);
        m.setSlide(false);
        std::vector<int16_t> o2(16000 * 2);
        m.mix(o2.data(), 16000);
        CHECK(peak(o2, 0, 200) > 5000, "fade-out should start from the current level, not cut");
        CHECK(peak(o2, 14000, 16000) == 0, "slide fades out to silence, got %d", peak(o2, 14000, 16000));
        m.setSlide(true); m.mix(o2.data(), 16000);
        CHECK(peak(o2, 14000, 16000) > 9000, "slide comes back after a fade-out");
    }
    std::printf("[5] reset() silences everything\n");
    {
        Mixer m; m.setBank(b); m.setLoopGain(1.f); m.setSlide(true); m.trigger(Mixer::Hit);
        std::vector<int16_t> o(100 * 2);
        m.mix(o.data(), 100); m.reset(); m.setLoopGain(0.f);
        m.mix(o.data(), 100);
        CHECK(peak(o, 0, 100) == 0, "reset should leave silence");
    }
    std::printf("[6] a missing bank is safe\n");
    {
        Mixer m; m.setLoopGain(1.f); m.trigger(Mixer::Hit); m.setSlide(true);
        std::vector<int16_t> o(64 * 2, 123);
        m.mix(o.data(), 64);
        CHECK(peak(o, 0, 64) == 0, "no clips -> silence, no crash");
    }
    std::printf("[7] real assets/audio.bin parses and is plausible\n");
    {
        std::ifstream f("assets/audio.bin", std::ios::binary);
        if (!f) f.open("../assets/audio.bin", std::ios::binary);
        std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {});
        AudioBank rb = parseAudioBank(d.data(), d.size());
        CHECK(rb.ok, "audio.bin should parse (%zu bytes)", d.size());
        if (rb.ok) {
            std::printf("  clips: loop %.2fs, hit %.2fs, merge %.2fs, slide %.2fs\n", rb.clip[0].frames / 44100.0,
                        rb.clip[1].frames / 44100.0, rb.clip[2].frames / 44100.0, rb.clip[3].frames / 44100.0);
            CHECK(rb.clip[0].frames > 44100 && rb.clip[1].frames > 4000, "clips look too short");
            Mixer m; m.setBank(rb); m.setLoopGain(0.5f); m.trigger(Mixer::Hit);
            std::vector<int16_t> o(44100 * 2);
            m.mix(o.data(), 44100);
            CHECK(peak(o, 0, 44100) > 1000, "real mix should be audible");
        }
        std::vector<uint8_t> bad(d.begin(), d.begin() + 40);
        CHECK(!parseAudioBank(bad.data(), bad.size()).ok, "truncated bank must be rejected");
        CHECK(!parseAudioBank(nullptr, 0).ok, "null bank must be rejected");
    }
    std::printf(g_fail ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n", g_fail);
    return g_fail ? 1 : 0;
}
