#pragma once
#include <windows.h>
#include <endpointvolume.h>
#include <wrl/client.h>
#include <vector>

namespace pv {
class PlaybackVolume {
    struct OutputLevel {
        Microsoft::WRL::ComPtr<IAudioEndpointVolume> control;
        float original, lowered;
    };
    std::vector<OutputLevel> outputs;
public:
    PlaybackVolume() = default;
    PlaybackVolume(const PlaybackVolume&) = delete;
    PlaybackVolume& operator=(const PlaybackVolume&) = delete;
    ~PlaybackVolume() { restore(); }
    void lower();
    void restore();
};
}
