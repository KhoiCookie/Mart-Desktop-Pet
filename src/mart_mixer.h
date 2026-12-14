// Tiny software mixer for Mart's sounds. Portable (no OS calls) so it can be unit-tested headless;
// mart_audio.h feeds its output to WASAPI.
#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace mart {

constexpr int kAudioRate = 44100;

struct AudioClip {
    const int16_t* pcm = nullptr;  // interleaved stereo
    size_t frames = 0;
};

// assets/audio.bin, built by tools/make_audio.py.  Clip order: loop, hit, merge, slide loop.
struct AudioBank {
    AudioClip clip[4];
    bool ok = false;
};

inline AudioBank parseAudioBank(const uint8_t* d, size_t n) {
    AudioBank b;
    if (!d || n < 32 || std::memcmp(d, "MAUD", 4) != 0) return b;
    uint32_t hdr[3], frames[4];
    std::memcpy(hdr, d + 4, sizeof(hdr));
    std::memcpy(frames, d + 16, sizeof(frames));
    if (hdr[0] != 1 || hdr[1] != (uint32_t)kAudioRate || hdr[2] != 4) return b;
    size_t off = 32;
    for (int i = 0; i < 4; ++i) {
        size_t bytes = (size_t)frames[i] * 4;
        if (off + bytes > n) return AudioBank{};
        b.clip[i].pcm = reinterpret_cast<const int16_t*>(d + off);
        b.clip[i].frames = frames[i];
        off += bytes;
    }
    b.ok = true;
    return b;
}

class Mixer {
public:
    enum Sound { Loop = 0, Hit = 1, Merge = 2, SlideLoop = 3 };

    void setBank(const AudioBank& b) { bank_ = b; }
    void setLoopGain(float g) { loopTarget_ = g < 0.f ? 0.f : (g > 1.f ? 1.f : g); }
    void setSlide(bool on) {
        if (on && !slideOn_ && slideGain_ < 0.001f) slidePos_ = 0;  // fresh start after a full fade-out
        slideOn_ = on;
    }
    // Fire-and-forget sound (Hit or Merge). Re-triggering overlaps instead of cutting the tail off.
    void trigger(Sound s) {
        const AudioClip& c = bank_.clip[s];
        if (!c.pcm || !c.frames) return;
        int slot = -1;
        for (int i = 0; i < kVoices; ++i) if (!voice_[i].c) { slot = i; break; }
        if (slot < 0) {  // all busy: steal the one that is furthest along
            size_t best = 0; slot = 0;
            for (int i = 0; i < kVoices; ++i) if (voice_[i].pos >= best) { best = voice_[i].pos; slot = i; }
        }
        voice_[slot].c = &c;
        voice_[slot].pos = 0;
    }
    void reset() {
        loopPos_ = slidePos_ = 0;
        loopGain_ = slideGain_ = 0.f;
        slideOn_ = false;
        for (Voice& v : voice_) v = Voice{};
    }

    // Writes `frames` interleaved stereo int16 frames.
    void mix(int16_t* out, size_t frames) {
        // ~20 ms one-pole smoothing: no zipper noise when the loop volume follows the cursor, no clicks on fades
        const float k = 1.f - std::exp(-1.f / (0.020f * (float)kAudioRate));
        const AudioClip& loop = bank_.clip[Loop];
        const AudioClip& slide = bank_.clip[SlideLoop];
        const float slideTarget = slideOn_ ? kSlideGain : 0.f;
        for (size_t f = 0; f < frames; ++f) {
            loopGain_ += (loopTarget_ - loopGain_) * k;
            slideGain_ += (slideTarget - slideGain_) * k;
            float l = 0.f, r = 0.f;
            if (loop.pcm && loop.frames && loopGain_ > 1e-4f) {
                l += loop.pcm[loopPos_ * 2] * loopGain_;
                r += loop.pcm[loopPos_ * 2 + 1] * loopGain_;
            }
            if (loop.frames && ++loopPos_ >= loop.frames) loopPos_ = 0;
            if (slide.pcm && slide.frames && slideGain_ > 1e-4f) {
                l += slide.pcm[slidePos_ * 2] * slideGain_;
                r += slide.pcm[slidePos_ * 2 + 1] * slideGain_;
                if (++slidePos_ >= slide.frames) slidePos_ = 0;
            }
            for (Voice& v : voice_) {
                if (!v.c) continue;
                l += v.c->pcm[v.pos * 2];
                r += v.c->pcm[v.pos * 2 + 1];
                if (++v.pos >= v.c->frames) v = Voice{};
            }
            out[f * 2] = clip16(l);
            out[f * 2 + 1] = clip16(r);
        }
    }

private:
    static constexpr int kVoices = 8;
    static constexpr float kSlideGain = 0.8f;
    struct Voice { const AudioClip* c = nullptr; size_t pos = 0; };
    static int16_t clip16(float v) { return v > 32767.f ? 32767 : (v < -32768.f ? -32768 : (int16_t)v); }

    AudioBank bank_;
    float loopTarget_ = 0.2f, loopGain_ = 0.f, slideGain_ = 0.f;
    bool slideOn_ = false;
    size_t loopPos_ = 0, slidePos_ = 0;
    Voice voice_[kVoices];
};

}  // namespace mart
