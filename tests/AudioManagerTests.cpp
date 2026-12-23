#include "AudioManager.h"
#include "Config.h"
#include <audioclient.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// Checks per-app volume against audio sessions this program opens itself: they
// are silent, and it is the only app in the whitelist, so nothing else on the
// machine is touched. Needs an output device; exits with 77 (skipped) without.
//   AudioManagerTests              run the checks
//   AudioManagerTests --bench      also time a tick with and without the reuse
//   AudioManagerTests --hold <s>   just keep a silent session open that long, as
//                                  a target for measuring the real app

using Microsoft::WRL::ComPtr;

static const char kSelf[] = "audiomanagertests.exe";

static void Require(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "FAIL: %s\n", what);
    std::exit(1);
}

static bool Near(float a, float b) { return std::fabs(a - b) < 0.002f; }

// A session with a stream that is never started.
struct OwnSession {
    ComPtr<IAudioClient> client;
    ComPtr<ISimpleAudioVolume> volume;

    bool Open(const GUID& id) {
        ComPtr<IMMDeviceEnumerator> devices;
        ComPtr<IMMDevice> device;
        WAVEFORMATEX* format = nullptr;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices))) ||
            FAILED(devices->GetDefaultAudioEndpoint(eRender, eMultimedia, &device)) ||
            FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)client.GetAddressOf())) ||
            FAILED(client->GetMixFormat(&format))) return false;
        const HRESULT hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 1000000, 0, format, &id);
        CoTaskMemFree(format);
        return SUCCEEDED(hr) && SUCCEEDED(client->GetService(IID_PPV_ARGS(&volume)));
    }
    void Set(float v) { Require(SUCCEEDED(volume->SetMasterVolume(v, nullptr)), "set own volume"); }
    float Get() {
        float v = -1.0f;
        Require(SUCCEEDED(volume->GetMasterVolume(&v)), "read own volume");
        return v;
    }
};

static GUID NewGuid() {
    GUID id;
    Require(SUCCEEDED(CoCreateGuid(&id)), "CoCreateGuid");
    return id;
}

static void Bench(const char* name, bool reuse) {
    auto& audio = AudioManager::Get();
    double ms[200];
    LARGE_INTEGER frequency, start, end;
    QueryPerformanceFrequency(&frequency);
    ULONG64 cycles = 0;
    for (int i = 0; i < 200; ++i) {
        Sleep(10);
        if (reuse) audio.PrepareVolume({}, false);
        else AudioManager::ReleaseVolumeTargets();
        float vol;
        std::string app;
        ULONG64 before, after;
        QueryThreadCycleTime(GetCurrentThread(), &before);
        QueryPerformanceCounter(&start);
        Require(audio.ChangeVolume(i % 2 == 0, false, vol, app), "bench tick");
        QueryPerformanceCounter(&end);
        QueryThreadCycleTime(GetCurrentThread(), &after);
        ms[i] = (end.QuadPart - start.QuadPart) * 1000.0 / frequency.QuadPart;
        cycles += after - before;
    }
    std::sort(std::begin(ms), std::end(ms));
    std::printf("%-22s median %.3f ms, p90 %.3f, max %.3f, %.3f Mcycles per tick\n", name, ms[100], ms[180], ms[199],
                cycles / 200.0 / 1e6);
}

int main(int argc, char** argv) {
    Require(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)), "CoInitializeEx");

    OwnSession first;
    if (!first.Open(NewGuid())) {
        std::puts("SKIPPED: no usable output device");
        return 77;
    }
    if (argc > 2 && std::strcmp(argv[1], "--hold") == 0) {
        first.Set(0.5f);
        Sleep((DWORD)std::atoi(argv[2]) * 1000);
        std::printf("own volume at the end: %.3f\n", first.Get());
        first.Set(1.0f);
        return 0;
    }

    auto& audio = AudioManager::Get();
    g_Config.volStep = 0.03f;
    g_Config.volStepLarge = 0.10f;
    g_Config.mediaApps = { "AudioManagerTests.exe" }; // matching ignores case
    g_Config.secondaryApps.clear();
    float vol = -1.0f;
    std::string app;

    // A tick, and a second one that reuses the session.
    first.Set(0.5f);
    Require(audio.ChangeVolume(true, false, vol, app), "tick finds the session");
    Require(Near(vol, 0.53f) && Near(first.Get(), 0.53f) && app == kSelf, "tick applied and reported");
    Require(audio.ChangeVolume(false, true, vol, app) && Near(first.Get(), 0.43f), "large step down");
    Require(audio.ChangeVolume(true, false, vol, app, false, 4) && Near(first.Get(), 0.55f), "several ticks at once");

    // The level is read every time, not remembered.
    first.Set(0.2f);
    Require(audio.ChangeVolume(true, false, vol, app) && Near(vol, 0.23f), "a change made elsewhere is respected");
    first.Set(0.99f);
    Require(audio.ChangeVolume(true, false, vol, app) && vol == 1.0f, "clamped at the top");
    first.Set(0.01f);
    Require(audio.ChangeVolume(false, false, vol, app) && vol == 0.0f, "clamped at the bottom");

    // Back-to-back ticks for different targets must not share sessions.
    first.Set(0.5f);
    Require(!audio.ChangeVolume(true, false, vol, app, true), "not in the browser group");
    Require(!audio.ChangeVolumeForApp("nobody.exe", true, false, vol), "no such app");
    Require(!audio.ChangeVolumeForApp("", true, false, vol), "a binding without a target does nothing");
    Require(Near(first.Get(), 0.5f), "none of these moved the volume");
    Require(audio.ChangeVolumeForApp("AudioManagerTests.EXE", true, false, vol) && Near(first.Get(), 0.53f),
            "per-app binding");
    Require(audio.ChangeVolume(true, false, vol, app) && Near(first.Get(), 0.56f), "back to the whitelist");

    // The browser list wins over the audio one.
    g_Config.secondaryApps = { kSelf };
    AudioManager::ReleaseVolumeTargets();
    Require(!audio.ChangeVolume(true, false, vol, app), "a browser is out of reach of a bare tick");
    Require(audio.ChangeVolume(true, false, vol, app, true) && Near(first.Get(), 0.59f), "browser group");
    g_Config.secondaryApps.clear();
    AudioManager::ReleaseVolumeTargets();

    // A session that appears during a scroll is picked up: by the look-up
    // between ticks, by a tick after a pause, and at once on a device change.
    OwnSession second, third, fourth;
    audio.PrepareVolume({}, false);
    first.Set(0.5f);
    Require(second.Open(NewGuid()), "open a second session");
    second.Set(0.5f);
    Sleep(300);
    audio.PrepareVolume({}, false);
    Require(audio.ChangeVolume(true, false, vol, app), "tick after the look-up");
    Require(Near(first.Get(), 0.53f) && Near(second.Get(), 0.53f), "the look-up between ticks finds it");

    Require(third.Open(NewGuid()), "open a third session");
    third.Set(0.5f);
    Sleep(600);
    Require(audio.ChangeVolume(true, false, vol, app) && Near(third.Get(), 0.53f), "a tick after a pause finds it");

    Require(fourth.Open(NewGuid()), "open a fourth session");
    fourth.Set(0.5f);
    AudioManager::InvalidateDeviceCache();
    Require(audio.ChangeVolume(true, false, vol, app) && Near(fourth.Get(), 0.53f), "a device change is not waited out");

    // Sessions that close while they are being reused.
    second = {};
    third = {};
    fourth = {};
    first.Set(0.5f);
    Require(audio.ChangeVolume(true, false, vol, app) && Near(first.Get(), 0.53f), "closed sessions do no harm");

    // What the crash guard calls.
    AudioManager::AbandonVolumeTargets();
    Require(audio.ChangeVolume(true, false, vol, app) && Near(first.Get(), 0.56f), "works after a fault");

    if (argc > 1 && std::strcmp(argv[1], "--bench") == 0) {
        Bench("looked up every tick", false);
        Bench("reused", true);
    }

    first.Set(1.0f); // Windows remembers it for this exe
    AudioManager::ReleaseThreadCache();
    first = {};
    CoUninitialize();
    std::puts("AudioManagerTests: all checks passed");
    return 0;
}
