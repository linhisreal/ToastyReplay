#pragma once

#include <Geode/Geode.hpp>
#include <atomic>

using namespace geode::prelude;

class AudioMonitor {
public:
    static AudioMonitor* get();

    void attach();
    void detach();

    float peakLeft() const { return m_peakLeft.load(std::memory_order_relaxed); }
    float peakRight() const { return m_peakRight.load(std::memory_order_relaxed); }

private:
    FMOD::DSP* m_dsp = nullptr;
    std::atomic<float> m_peakLeft{0.f};
    std::atomic<float> m_peakRight{0.f};

    static FMOD_RESULT F_CALLBACK readCallback(FMOD_DSP_STATE* dspState, float* inBuffer,
        float* outBuffer, unsigned int length, int inChannels, int* outChannels);
};
