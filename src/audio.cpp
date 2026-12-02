#include "audio.h"
#include <algorithm>
#include <cmath>
namespace pv {
static void checkAudio(MMRESULT code) {
    if (code == MMSYSERR_NOERROR) return;
    wchar_t reason[256]{};
    waveInGetErrorTextW(code, reason, ARRAYSIZE(reason));
    throw Error(Text(L"麦克风无法录音：") + reason + L"。请检查默认输入设备和麦克风权限。");
}
void Recorder::start(Samples callback) {
    close(); pcm.clear(); failed = false; level = 0;
    onSamples = std::move(callback);
    ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    quit = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    try {
        if (!ready || !quit) throw Error(L"无法创建录音事件。");
        WAVEFORMATEX format{WAVE_FORMAT_PCM, 1, 16000, 32000, 2, 16, 0};
        checkAudio(waveInOpen(&device, WAVE_MAPPER, &format, reinterpret_cast<DWORD_PTR>(ready), 0, CALLBACK_EVENT));
        for (auto& b : buffers) {
            b.header = {}; b.header.lpData = reinterpret_cast<char*>(b.samples.data());
            b.header.dwBufferLength = sizeof(b.samples);
            checkAudio(waveInPrepareHeader(device, &b.header, sizeof(WAVEHDR)));
            checkAudio(waveInAddBuffer(device, &b.header, sizeof(WAVEHDR)));
        }
        playback.lower();
        checkAudio(waveInStart(device));
        worker = std::thread(&Recorder::run, this);
    } catch (...) { close(); throw; }
}
void Recorder::run() {
    HANDLE events[]{quit, ready};
    size_t index = 0;
    try {
        for (;;) {
            const bool ending = WaitForMultipleObjects(2, events, FALSE, INFINITE) != WAIT_OBJECT_0 + 1;
            if (ending) waveInReset(device);
            for (size_t count = 0; count < buffers.size(); ++count) {
                auto& b = buffers[index];
                if (!(b.header.dwFlags & WHDR_DONE)) break;
                auto n = std::min<size_t>(b.header.dwBytesRecorded / 2, maxSamples - pcm.size());
                if (n) {
                    pcm.insert(pcm.end(), b.samples.begin(), b.samples.begin() + n);
                    if (onSamples) onSamples({b.samples.data(), n});
                    double sum = 0;
                    for (size_t i = 0; i < n; ++i) sum += static_cast<double>(b.samples[i]) * b.samples[i];
                    const double rms = std::sqrt(sum / n) / 32768.;
                    const double db = 20. * std::log10(std::max(.00001, rms));
                    level = std::clamp(static_cast<int>((db + 56.) * 2.2), 0, 100);
                }
                index = (index + 1) % buffers.size();
                if (!ending) checkAudio(waveInAddBuffer(device, &b.header, sizeof(WAVEHDR)));
            }
            if (ending || pcm.size() >= maxSamples) return;
        }
    } catch (...) { failed = true; }
}
void Recorder::close() {
    if (worker.joinable()) { SetEvent(quit); worker.join(); }
    playback.restore();
    onSamples = {};
    if (device) {
        waveInReset(device);
        for (auto& b : buffers)
            if (b.header.dwFlags & WHDR_PREPARED) waveInUnprepareHeader(device, &b.header, sizeof(WAVEHDR));
        waveInClose(device); device = nullptr;
    }
    if (ready) { CloseHandle(ready); ready = nullptr; }
    if (quit) { CloseHandle(quit); quit = nullptr; }
    level = 0;
}
std::vector<short> Recorder::stop() {
    close();
    if (failed) throw Error(L"录音中断，请检查输入设备。");
    return std::move(pcm);
}
Recorder::~Recorder() { close(); }
}
