#include "XvLoopback.h"

#ifdef _WIN32

#include <windows.h>

#include <audioclient.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <ks.h>
#include <ksmedia.h>
#include <propsys.h>
#include <wrl/client.h>

extern "C" {
#include <libavutil/time.h>
}

#include <algorithm>
#include <cstdio>
#include <cstring>

#pragma comment(lib, "ole32.lib")

namespace xv {

using Microsoft::WRL::ComPtr;

namespace {

// PKEY_Device_FriendlyName; its header does not compile without others
constexpr PROPERTYKEY friendlyName = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};

// For each thread that works with it
struct Com {
    const HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~Com()
    {
        if (SUCCEEDED(result))
            CoUninitialize();
    }
};

std::string utf8(const wchar_t *text)
{
    const std::u8string s = std::filesystem::path(text).u8string();
    return std::string(s.begin(), s.end());
}

ComPtr<IMMDeviceEnumerator> enumerator()
{
    ComPtr<IMMDeviceEnumerator> e;
    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&e));
    return e;
}

void expect(HRESULT result, const char *what)
{
    if (FAILED(result)) {
        char code[16];
        std::snprintf(code, sizeof code, "0x%08lX", static_cast<unsigned long>(result));
        throw Error(std::string("The sound of the computer cannot be recorded (") + what + ", " + code + ")");
    }
}

} // namespace

struct Loopback::Impl {
    Com com;
    Interrupt interrupt;
    ComPtr<IAudioClient> client;
    ComPtr<IAudioCaptureClient> capture;
    WAVEFORMATEX format{};
    bool isFloat = true;
    int64_t begin = 0, frames = 0; // time of the first sample, number of samples until now
    std::vector<uint8_t> waiting;
    size_t taken = 0;
};

Loopback::Loopback(const std::string &device, const Interrupt &interrupt) : d(std::make_unique<Impl>())
{
    d->interrupt = interrupt;
    const ComPtr<IMMDeviceEnumerator> all = enumerator();
    if (!all)
        throw Error("The sound system of Windows does not answer");
    ComPtr<IMMDevice> speaker;
    if (device.empty())
        expect(all->GetDefaultAudioEndpoint(eRender, eConsole, &speaker), "no loudspeaker");
    else
        expect(all->GetDevice(toPath(device).c_str(), &speaker), "device");
    expect(speaker->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(d->client.GetAddressOf())), "client");
    WAVEFORMATEX *mix = nullptr;
    expect(d->client->GetMixFormat(&mix), "format");
    d->format = *mix;
    if (mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
        d->isFloat = reinterpret_cast<const WAVEFORMATEXTENSIBLE *>(mix)->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
    else
        d->isFloat = mix->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
    const HRESULT started = d->client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, 10000000 /* 1 s */, 0, mix, nullptr);
    CoTaskMemFree(mix);
    expect(started, "start");
    expect(d->client->GetService(IID_PPV_ARGS(&d->capture)), "capture");
    expect(d->client->Start(), "start");

    // The beginning of a WAV file without a length
    uint8_t header[44] = {'R', 'I', 'F', 'F', 0xFF, 0xFF, 0xFF, 0xFF, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16};
    const uint16_t tag = d->isFloat ? WAVE_FORMAT_IEEE_FLOAT : WAVE_FORMAT_PCM;
    std::memcpy(header + 20, &tag, 2);
    std::memcpy(header + 22, &d->format.nChannels, 2);
    std::memcpy(header + 24, &d->format.nSamplesPerSec, 4);
    std::memcpy(header + 28, &d->format.nAvgBytesPerSec, 4);
    std::memcpy(header + 32, &d->format.nBlockAlign, 2);
    std::memcpy(header + 34, &d->format.wBitsPerSample, 2);
    std::memcpy(header + 36, "data\xFF\xFF\xFF\xFF", 8);
    d->waiting.assign(std::begin(header), std::end(header));
}

Loopback::~Loopback()
{
    const Com com;
    if (d->client)
        d->client->Stop();
    d->capture.Reset();
    d->client.Reset();
}

int Loopback::read(uint8_t *buffer, int size)
{
    const Com com;
    const size_t frame = d->format.nBlockAlign;
    while (d->taken == d->waiting.size()) {
        d->waiting.clear();
        d->taken = 0;
        if (d->interrupt())
            return -1;
        if (d->begin == 0)
            d->begin = av_gettime();
        UINT32 next = 0;
        if (FAILED(d->capture->GetNextPacketSize(&next)))
            return -1; // was unplugged
        if (next > 0) {
            BYTE *data = nullptr;
            UINT32 count = 0;
            DWORD flags = 0;
            if (FAILED(d->capture->GetBuffer(&data, &count, &flags, nullptr, nullptr)))
                return -1;
            d->waiting.assign(count * frame, 0);
            if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT))
                std::memcpy(d->waiting.data(), data, d->waiting.size());
            d->capture->ReleaseBuffer(count);
            d->frames += count;
            continue;
        }
        // While nothing is played, nothing comes at all
        const int64_t missing = (av_gettime() - d->begin) * d->format.nSamplesPerSec / 1000000 - d->frames;
        if (missing > int64_t(d->format.nSamplesPerSec) / 10) {
            d->waiting.assign(size_t(missing) * frame, 0);
            d->frames += missing;
            continue;
        }
        Sleep(5);
    }
    const size_t part = std::min(size_t(size), d->waiting.size() - d->taken);
    std::memcpy(buffer, d->waiting.data() + d->taken, part);
    d->taken += part;
    return int(part);
}

std::vector<XvDevice> Loopback::devices()
{
    const Com com;
    std::vector<XvDevice> out;
    const ComPtr<IMMDeviceEnumerator> all = enumerator();
    ComPtr<IMMDeviceCollection> list;
    UINT count = 0;
    if (!all || FAILED(all->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &list)) || FAILED(list->GetCount(&count)))
        return out;
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> device;
        ComPtr<IPropertyStore> properties;
        LPWSTR id = nullptr;
        if (FAILED(list->Item(i, &device)) || FAILED(device->GetId(&id)))
            continue;
        XvDevice x;
        x.kind = XvDeviceKind::SystemSound;
        x.id = utf8(id);
        CoTaskMemFree(id);
        PROPVARIANT name;
        PropVariantInit(&name);
        if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &properties)) && SUCCEEDED(properties->GetValue(friendlyName, &name))
            && name.vt == VT_LPWSTR)
            x.name = utf8(name.pwszVal);
        PropVariantClear(&name);
        out.push_back(std::move(x));
    }
    return out;
}

} // namespace xv

#else // elsewhere the sound server has devices for it

namespace xv {

struct Loopback::Impl {};
Loopback::Loopback(const std::string &, const Interrupt &) { throw Error("This is only for Windows"); }
Loopback::~Loopback() = default;
int Loopback::read(uint8_t *, int) { return -1; }
std::vector<XvDevice> Loopback::devices() { return {}; }

} // namespace xv

#endif
