// Windows audio output for Mart: lists playback devices and plays the Mixer's output on a chosen
// one through WASAPI (shared mode, timer-driven). MCI can only play to the system default device,
// so this is what makes the tray "Audio output device" menu possible.
#pragma once
#ifndef _WIN32
#error "mart_audio.h is Windows-only"
#endif
#include <windows.h>
#include <mmsystem.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <propidl.h>

#include <string>
#include <vector>

#include "mart_mixer.h"

namespace mart {

namespace wasapi_ids {
// Spelled out here so linking doesn't depend on which uuid libs a given MinGW ships.
const GUID kClsidMMDeviceEnumerator = {0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
const GUID kIidIMMDeviceEnumerator = {0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
const GUID kIidIAudioClient = {0x1CB9AD4C, 0xDBFA, 0x4C32, {0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2}};
const GUID kIidIAudioRenderClient = {0xF294ACFC, 0x3146, 0x4483, {0xA7, 0xBF, 0xDD, 0xDC, 0xDC, 0xF1, 0xFC, 0x15}};
// PKEY_Device_FriendlyName
const PROPERTYKEY kPkeyFriendlyName = {{0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 14};
}  // namespace wasapi_ids

template <class T> inline void comRelease(T*& p) {
    if (p) { p->Release(); p = nullptr; }
}

struct AudioDevice {
    std::wstring id;    // stable endpoint id (what we store in the registry)
    std::wstring name;  // friendly name, e.g. "Speakers (Realtek(R) Audio)"
};

inline IMMDeviceEnumerator* createEnumerator(HRESULT* hrOut = nullptr) {
    IMMDeviceEnumerator* en = nullptr;
    HRESULT hr = CoCreateInstance(wasapi_ids::kClsidMMDeviceEnumerator, nullptr, CLSCTX_ALL,
                                  wasapi_ids::kIidIMMDeviceEnumerator, reinterpret_cast<void**>(&en));
    if (hrOut) *hrOut = hr;
    return FAILED(hr) ? nullptr : en;
}

// Needs COM initialised on the calling thread.
inline std::vector<AudioDevice> listAudioDevices() {
    std::vector<AudioDevice> out;
    IMMDeviceEnumerator* en = createEnumerator();
    if (!en) return out;
    IMMDeviceCollection* col = nullptr;
    if (SUCCEEDED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &col)) && col) {
        UINT n = 0;
        col->GetCount(&n);
        for (UINT i = 0; i < n; ++i) {
            IMMDevice* dev = nullptr;
            if (FAILED(col->Item(i, &dev)) || !dev) continue;
            AudioDevice d;
            LPWSTR id = nullptr;
            if (SUCCEEDED(dev->GetId(&id)) && id) { d.id = id; CoTaskMemFree(id); }
            IPropertyStore* ps = nullptr;
            if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &ps)) && ps) {
                PROPVARIANT pv;
                PropVariantInit(&pv);
                if (SUCCEEDED(ps->GetValue(wasapi_ids::kPkeyFriendlyName, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal)
                    d.name = pv.pwszVal;
                PropVariantClear(&pv);
                comRelease(ps);
            }
            if (d.name.empty()) d.name = d.id;
            if (!d.id.empty()) out.push_back(std::move(d));
            comRelease(dev);
        }
        comRelease(col);
    }
    comRelease(en);
    return out;
}

inline std::wstring defaultAudioDeviceId() {
    std::wstring id;
    IMMDeviceEnumerator* en = createEnumerator();
    if (!en) return id;
    IMMDevice* dev = nullptr;
    if (SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) && dev) {
        LPWSTR s = nullptr;
        if (SUCCEEDED(dev->GetId(&s)) && s) { id = s; CoTaskMemFree(s); }
        comRelease(dev);
    }
    comRelease(en);
    return id;
}

class AudioOutput {
public:
    ~AudioOutput() { close(); }

    bool isOpen() const { return client_ != nullptr; }
    const std::wstring& deviceId() const { return deviceId_; }
    UINT32 bufferFrames() const { return bufFrames_; }
    // What went wrong the last time open()/pump() failed (for the audio log).
    const char* lastStage() const { return stage_; }
    HRESULT lastHr() const { return hr_; }

    // `id` empty = the system default device. Needs COM initialised on this thread.
    bool open(const std::wstring& id) {
        close();
        HRESULT hr = S_OK;
        IMMDeviceEnumerator* en = createEnumerator(&hr);
        if (!en) return fail("CoCreateInstance(MMDeviceEnumerator)", hr);
        IMMDevice* dev = nullptr;
        hr = id.empty() ? en->GetDefaultAudioEndpoint(eRender, eConsole, &dev) : en->GetDevice(id.c_str(), &dev);
        comRelease(en);
        if (FAILED(hr) || !dev) return fail(id.empty() ? "GetDefaultAudioEndpoint" : "GetDevice", FAILED(hr) ? hr : E_FAIL);

        LPWSTR realId = nullptr;
        if (SUCCEEDED(dev->GetId(&realId)) && realId) { deviceId_ = realId; CoTaskMemFree(realId); }

        hr = dev->Activate(wasapi_ids::kIidIAudioClient, CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client_));
        comRelease(dev);
        if (FAILED(hr) || !client_) return fail("IMMDevice::Activate(IAudioClient)", FAILED(hr) ? hr : E_FAIL);

        // We always produce 44.1 kHz / 16-bit / stereo; the shared-mode engine converts it for the device.
        WAVEFORMATEX fmt{};
        fmt.wFormatTag = WAVE_FORMAT_PCM;
        fmt.nChannels = 2;
        fmt.nSamplesPerSec = kAudioRate;
        fmt.wBitsPerSample = 16;
        fmt.nBlockAlign = 4;
        fmt.nAvgBytesPerSec = kAudioRate * 4;
        hr = client_->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                 AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                 2000000 /* 200 ms in 100-ns units */, 0, &fmt, nullptr);
        if (FAILED(hr)) return fail("IAudioClient::Initialize", hr);
        hr = client_->GetBufferSize(&bufFrames_);
        if (FAILED(hr) || bufFrames_ == 0) return fail("IAudioClient::GetBufferSize", FAILED(hr) ? hr : E_FAIL);
        hr = client_->GetService(wasapi_ids::kIidIAudioRenderClient, reinterpret_cast<void**>(&render_));
        if (FAILED(hr) || !render_) return fail("IAudioClient::GetService(IAudioRenderClient)", FAILED(hr) ? hr : E_FAIL);
        started_ = false;
        return true;
    }

    void close() {
        if (client_ && started_) client_->Stop();
        comRelease(render_);
        comRelease(client_);
        started_ = false;
        bufFrames_ = 0;
        deviceId_.clear();
    }

    // Tops the device buffer up to ~50 ms with fresh mixer output. Call every few ms.
    // Returns false if the device went away (unplugged, disabled, format change): close() and reopen.
    bool pump(Mixer& mixer) {
        if (!client_ || !render_) return false;
        UINT32 padding = 0;
        HRESULT hr = client_->GetCurrentPadding(&padding);
        if (FAILED(hr)) { stage_ = "GetCurrentPadding"; hr_ = hr; return false; }
        const UINT32 target = kAudioRate / 20;  // 50 ms: low enough that a hit sound feels instant
        if (padding < target) {
            UINT32 n = target - padding;
            if (n > bufFrames_ - padding) n = bufFrames_ - padding;
            if (n > 0) {
                BYTE* p = nullptr;
                hr = render_->GetBuffer(n, &p);
                if (FAILED(hr) || !p) { stage_ = "GetBuffer"; hr_ = FAILED(hr) ? hr : E_FAIL; return false; }
                mixer.mix(reinterpret_cast<int16_t*>(p), n);
                hr = render_->ReleaseBuffer(n, 0);
                if (FAILED(hr)) { stage_ = "ReleaseBuffer"; hr_ = hr; return false; }
            }
        }
        if (!started_) {  // start only after the first fill, so we never begin on an empty buffer
            hr = client_->Start();
            if (FAILED(hr)) { stage_ = "IAudioClient::Start"; hr_ = hr; return false; }
            started_ = true;
        }
        return true;
    }

private:
    bool fail(const char* stage, HRESULT hr) {
        stage_ = stage;
        hr_ = hr;
        close();
        return false;
    }

    const char* stage_ = "";
    HRESULT hr_ = S_OK;
    IAudioClient* client_ = nullptr;
    IAudioRenderClient* render_ = nullptr;
    UINT32 bufFrames_ = 0;
    bool started_ = false;
    std::wstring deviceId_;
};

// Safety net: the same mixer output through the old WinMM waveOut API on the default device. It is
// used only if WASAPI refuses to open, so there is still sound on machines with a flaky audio stack.
class WaveOutput {
public:
    ~WaveOutput() { close(); }
    bool isOpen() const { return h_ != nullptr; }
    MMRESULT lastMm() const { return mm_; }

    bool open() {
        close();
        WAVEFORMATEX fmt{};
        fmt.wFormatTag = WAVE_FORMAT_PCM;
        fmt.nChannels = 2;
        fmt.nSamplesPerSec = kAudioRate;
        fmt.wBitsPerSample = 16;
        fmt.nBlockAlign = 4;
        fmt.nAvgBytesPerSec = kAudioRate * 4;
        mm_ = waveOutOpen(&h_, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL);
        if (mm_ != MMSYSERR_NOERROR) { h_ = nullptr; return false; }
        for (int i = 0; i < kBufs; ++i) {
            data_[i].assign((size_t)kFrames * 2, 0);
            hdr_[i] = WAVEHDR{};
            hdr_[i].lpData = reinterpret_cast<LPSTR>(data_[i].data());
            hdr_[i].dwBufferLength = kFrames * 4;
            mm_ = waveOutPrepareHeader(h_, &hdr_[i], sizeof(WAVEHDR));
            if (mm_ != MMSYSERR_NOERROR) { close(); return false; }
            prepared_ = i + 1;
        }
        return true;
    }

    void close() {
        if (!h_) return;
        waveOutReset(h_);
        for (int i = 0; i < prepared_; ++i) waveOutUnprepareHeader(h_, &hdr_[i], sizeof(WAVEHDR));
        prepared_ = 0;
        waveOutClose(h_);
        h_ = nullptr;
    }

    // Refills every buffer the driver has finished with (4 x 15 ms queued).
    bool pump(Mixer& mixer) {
        if (!h_) return false;
        for (int i = 0; i < kBufs; ++i) {
            if (hdr_[i].dwFlags & WHDR_INQUEUE) continue;
            mixer.mix(data_[i].data(), kFrames);
            mm_ = waveOutWrite(h_, &hdr_[i], sizeof(WAVEHDR));
            if (mm_ != MMSYSERR_NOERROR) return false;
        }
        return true;
    }

private:
    static constexpr int kBufs = 4, kFrames = kAudioRate / 66;  // ~15 ms
    HWAVEOUT h_ = nullptr;
    WAVEHDR hdr_[kBufs];
    std::vector<int16_t> data_[kBufs];
    int prepared_ = 0;
    MMRESULT mm_ = MMSYSERR_NOERROR;
};

}  // namespace mart
