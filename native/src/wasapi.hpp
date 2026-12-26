#pragma once
#include "platform.hpp"
#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <winrt/base.h>
#include <cstring>

namespace nouva::audio {
using winrt::com_ptr;
using winrt::check_hresult;

template<class T> struct CoMemory {
    T* value = nullptr;
    CoMemory() = default;
    CoMemory(const CoMemory&) = delete;
    ~CoMemory() { CoTaskMemFree(value); }
};

inline com_ptr<IMMDeviceEnumerator> enumerator() {
    com_ptr<IMMDeviceEnumerator> e;
    check_hresult(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(e.put())));
    return e;
}

inline std::vector<Device> listDevices(IMMDeviceEnumerator* e) {
    std::vector<Device> devices;
    for (auto flow : {eCapture, eRender}) {
        com_ptr<IMMDeviceCollection> list;
        check_hresult(e->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE | DEVICE_STATE_DISABLED |
                                           DEVICE_STATE_UNPLUGGED, list.put()));
        com_ptr<IMMDevice> preferred;
        CoMemory<wchar_t> defaultId;
        if (SUCCEEDED(e->GetDefaultAudioEndpoint(flow, eMultimedia, preferred.put())))
            preferred->GetId(&defaultId.value);
        UINT count = 0;
        check_hresult(list->GetCount(&count));
        for (UINT i = 0; i < count; ++i) {
            com_ptr<IMMDevice> device;
            com_ptr<IPropertyStore> props;
            CoMemory<wchar_t> id;
            DWORD state{};
            if (FAILED(list->Item(i, device.put())) ||
                FAILED(device->GetId(&id.value)) ||
                FAILED(device->GetState(&state)) ||
                FAILED(device->OpenPropertyStore(STGM_READ, props.put()))) continue;
            PROPVARIANT value{};
            wstring name = L"Audio endpoint";
            if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &value)) && value.vt == VT_LPWSTR)
                name = value.pwszVal;
            PropVariantClear(&value);
            Icon kind = Icon::Auto;
            if (SUCCEEDED(props->GetValue(PKEY_AudioEndpoint_FormFactor, &value)) && value.vt == VT_UI4) {
                if (value.ulVal == Headphones || value.ulVal == Headset) kind = Icon::Headphones;
                else if (value.ulVal == Speakers) kind = Icon::Speaker;
            }
            PropVariantClear(&value);
            devices.push_back({id.value, name, flow == eRender, state == DEVICE_STATE_ACTIVE,
                               defaultId.value && wcscmp(defaultId.value, id.value) == 0, kind});
        }
    }
    std::sort(devices.begin(), devices.end(), [](const auto& a, const auto& b) {
        if (a.active != b.active) return a.active;
        if (a.preferred != b.preferred) return a.preferred;
        return a.name < b.name;
    });
    return devices;
}

// These callbacks execute on Windows audio threads. Only signal the owner.
// The callback is unregistered before the event handle is closed.
struct Notifications : winrt::implements<Notifications, IMMNotificationClient> {
    explicit Notifications(HANDLE e) : event(e) {}
    HANDLE event;
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow, ERole, LPCWSTR) noexcept override { return changed(); }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) noexcept override { return changed(); }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) noexcept override { return changed(); }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) noexcept override { return changed(); }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) noexcept override { return changed(); }
    HRESULT changed() const { SetEvent(event); return S_OK; }
};

struct MultimediaThread {
    DWORD index = 0;
    HANDLE task = AvSetMmThreadCharacteristicsW(L"Pro Audio", &index);
    ~MultimediaThread() { if (task) AvRevertMmThreadCharacteristics(task); }
};

struct Format {
    int hz = 0, channels = 0, bytes = 0, frameBytes = 0;
    bool floating = false;

    explicit Format(const WAVEFORMATEX& f) {
        hz = int(f.nSamplesPerSec);
        channels = f.nChannels;
        bytes = f.wBitsPerSample / 8;
        frameBytes = f.nBlockAlign;
        DWORD tag = f.wFormatTag;
        if (tag == WAVE_FORMAT_EXTENSIBLE && f.cbSize >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(f))
            tag = reinterpret_cast<const WAVEFORMATEXTENSIBLE&>(f).SubFormat.Data1;
        floating = tag == WAVE_FORMAT_IEEE_FLOAT;
        if ((floating && bytes != 4) || (!floating && (tag != WAVE_FORMAT_PCM || bytes < 1 || bytes > 4)) ||
            channels < 1 || channels > 32 || frameBytes != bytes * channels || hz < 8000 || hz > 384000)
            winrt::throw_hresult(AUDCLNT_E_UNSUPPORTED_FORMAT);
    }

    float readSample(const BYTE* p) const {
        if (floating) { float x; std::memcpy(&x, p, 4); return clean(x); }
        if (bytes == 1) return (int(p[0]) - 128) / 128.f;
        int32_t sample = 0;
        std::memcpy(reinterpret_cast<BYTE*>(&sample) + 4 - bytes, p, bytes);
        return sample * (1.f / 2147483648.f);
    }

    Stereo read(const BYTE* data) const {
        float left = readSample(data);
        return {left, channels > 1 ? readSample(data + bytes) : left};
    }

    void writeSample(BYTE* p, float x) const {
        if (floating) { std::memcpy(p, &x, 4); return; }
        if (bytes == 1) { *p = BYTE(std::clamp(int(x * 128 + 128), 0, 255)); return; }
        int32_t sample = int32_t(std::clamp(double(x) * 2147483648., -2147483648., 2147483647.));
        std::memcpy(p, reinterpret_cast<const BYTE*>(&sample) + 4 - bytes, bytes);
    }

    void write(BYTE* data, std::span<const Stereo> block) const {
        if (channels == 2 && floating) {
            std::memcpy(data, block.data(), block.size_bytes());
            return;
        }
        // Unsigned 8-bit PCM represents silence at its midpoint. Leave all
        // unused channels silent even when the front pair contains signal.
        if (channels > 2) std::memset(data, bytes == 1 ? 128 : 0, block.size() * frameBytes);
        for (auto v : block) {
            writeSample(data, channels == 1 ? .5f * (v.l + v.r) : v.l);
            if (channels > 1) writeSample(data + bytes, v.r);
            data += frameBytes;
        }
    }
};

enum class Flow { Capture, Loopback, Render };

// Construct and release on the worker that performs GetBuffer/ReleaseBuffer.
class Stream {
    com_ptr<IMMDevice> device;
    com_ptr<IAudioClient> client;
    CoMemory<WAVEFORMATEX> mix;

    void activate() {
        client = nullptr;
        check_hresult(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, client.put_void()));
    }

    Format open(const Id& id, Flow flow, bool lowLatency, int capacityMs) {
        check_hresult(enumerator()->GetDevice(id.c_str(), device.put()));
        activate();
        check_hresult(client->GetMixFormat(&mix.value));
        Format fmt(*mix.value);
        if (!ready) winrt::throw_last_error();
        DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_NOPERSIST;
        if (flow == Flow::Loopback) flags |= AUDCLNT_STREAMFLAGS_LOOPBACK;
        HRESULT initialized = E_FAIL;
        if (lowLatency && flow != Flow::Loopback) {
            if (auto newer = client.try_as<IAudioClient3>()) {
                UINT32 def{}, quantum{}, minimum{}, maximum{};
                if (SUCCEEDED(newer->GetSharedModeEnginePeriod(mix.value, &def, &quantum, &minimum, &maximum))
                    && minimum > 0) {
                    initialized = newer->InitializeSharedAudioStream(AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                                                     minimum, mix.value, nullptr);
                    if (SUCCEEDED(initialized)) periodUs = int(1000000LL * minimum / fmt.hz);
                    else activate(); // A failed initialization can invalidate the client.
                }
            }
        }
        if (FAILED(initialized)) {
            // Shared-mode capacity is separate from the amount queued for
            // playback. Keep the default path for drivers that reject a hint.
            initialized = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, capacityMs * ms, 0, mix.value, nullptr);
            if (FAILED(initialized) && capacityMs) {
                activate();
                initialized = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 0, 0, mix.value, nullptr);
            }
            check_hresult(initialized);
            REFERENCE_TIME period{};
            if (SUCCEEDED(client->GetDevicePeriod(&period, nullptr)))
                periodUs = int(period / 10);
        }
        check_hresult(client->SetEventHandle(ready));
        check_hresult(client->GetBufferSize(&size));
        if (!size || size > unsigned(fmt.hz * 2)) winrt::throw_hresult(AUDCLNT_E_BUFFER_SIZE_ERROR);
        REFERENCE_TIME latency{};
        if (SUCCEEDED(client->GetStreamLatency(&latency))) latencyMs = int((latency + ms / 2) / ms);
        if (flow == Flow::Render) check_hresult(client->GetService(IID_PPV_ARGS(render.put())));
        else check_hresult(client->GetService(IID_PPV_ARGS(capture.put())));
        return fmt;
    }

public:
    Handle ready{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    com_ptr<IAudioCaptureClient> capture;
    com_ptr<IAudioRenderClient> render;
    UINT32 size = 0;
    int periodUs = 10000, latencyMs = 0;
    Format format;

    Stream(const Id& id, Flow flow, bool lowLatency = false, int capacityMs = 0)
        : format(open(id, flow, lowLatency, capacityMs)) {}
    ~Stream() { client->Stop(); }
    void start() { check_hresult(client->Start()); }
    UINT32 padding() const {
        UINT32 count{};
        check_hresult(client->GetCurrentPadding(&count));
        return std::min(count, size);
    }

    bool wait(HANDLE stop, bool acceptSilence = false) const {
        HANDLE waits[] = {stop, ready};
        auto result = WaitForMultipleObjects(2, waits, FALSE, 1250);
        if (result == WAIT_OBJECT_0) return false;
        if (result == WAIT_TIMEOUT && acceptSilence) {
            padding(); // Loopback may have no packets at all during silence.
            return true;
        }
        if (result != WAIT_OBJECT_0 + 1) winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
        return true;
    }

    template<class F> void drain(F&& consume) {
        for (int i = 0; i < 64; ++i) {
            UINT32 next{};
            check_hresult(capture->GetNextPacketSize(&next));
            if (!next) return;
            BYTE* raw{};
            UINT32 count{};
            DWORD flags{};
            UINT64 position{}, qpc{};
            auto hr = capture->GetBuffer(&raw, &count, &flags, &position, &qpc);
            if (hr == AUDCLNT_S_BUFFER_EMPTY) return;
            check_hresult(hr);
            auto now = clockNow();
            auto stamp = Time(qpc);
            if ((flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) || std::abs(stamp - now) > sec)
                stamp = now - Time(count) * sec / format.hz;
            consume((flags & AUDCLNT_BUFFERFLAGS_SILENT) ? nullptr : raw, count,
                    stamp, (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) != 0);
            check_hresult(capture->ReleaseBuffer(count));
        }
    }

    void submit(std::span<const Stereo> block, bool silence = false) {
        if (block.empty()) return;
        BYTE* data{};
        check_hresult(render->GetBuffer(UINT32(block.size()), &data));
        if (!silence) format.write(data, block);
        check_hresult(render->ReleaseBuffer(UINT32(block.size()), silence ? AUDCLNT_BUFFERFLAGS_SILENT : 0));
    }
};
}
