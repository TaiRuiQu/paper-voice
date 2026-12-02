#include "playback.h"
#include <mmdeviceapi.h>
#include <cmath>

namespace pv {
void PlaybackVolume::lower() {
    if (!outputs.empty()) return;
    using Microsoft::WRL::ComPtr;
    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<IMMDeviceCollection> devices;
    UINT count{};
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator))) ||
        FAILED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &devices)) || FAILED(devices->GetCount(&count))) return;
    outputs.reserve(count);
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> output;
        ComPtr<IAudioEndpointVolume> volume;
        float original{};
        if (FAILED(devices->Item(i, &output)) || FAILED(output->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL,
                nullptr, reinterpret_cast<void**>(volume.GetAddressOf()))) ||
            FAILED(volume->GetMasterVolumeLevelScalar(&original)) || original <= 0.f) continue;
        float lowered = original * .25f;
        if (FAILED(volume->SetMasterVolumeLevelScalar(lowered, nullptr))) continue;
        // Hardware volume controls can round the requested level to a supported step.
        float applied{};
        if (SUCCEEDED(volume->GetMasterVolumeLevelScalar(&applied))) lowered = applied;
        outputs.push_back({std::move(volume), original, lowered});
    }
}
void PlaybackVolume::restore() {
    for (const auto& output : outputs) {
        float current{};
        if (SUCCEEDED(output.control->GetMasterVolumeLevelScalar(&current)) && std::abs(current - output.lowered) < .0001f)
            output.control->SetMasterVolumeLevelScalar(output.original, nullptr);
    }
    outputs.clear();
}
}
