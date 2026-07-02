#include "audio_monitor.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

using namespace geode::prelude;

namespace {
    FMOD::System* getAudioSystem() {
        auto* audio = FMODAudioEngine::sharedEngine();
        return audio ? audio->m_system : nullptr;
    }
}

AudioMonitor* AudioMonitor::get() {
    static AudioMonitor* instance = new AudioMonitor();
    return instance;
}

FMOD_RESULT F_CALLBACK AudioMonitor::readCallback(FMOD_DSP_STATE*, float* inBuffer,
    float* outBuffer, unsigned int length, int inChannels, int* outChannels) {
    auto* self = AudioMonitor::get();

    float peakL = 0.f, peakR = 0.f;
    for (unsigned int i = 0; i < length; ++i) {
        float l = inBuffer[i * inChannels];
        float r = inChannels > 1 ? inBuffer[i * inChannels + 1] : l;
        peakL = std::max(peakL, std::fabs(l));
        peakR = std::max(peakR, std::fabs(r));
    }
    self->m_peakLeft.store(peakL, std::memory_order_relaxed);
    self->m_peakRight.store(peakR, std::memory_order_relaxed);

    std::memcpy(outBuffer, inBuffer, static_cast<size_t>(length) * inChannels * sizeof(float));
    *outChannels = inChannels;
    return FMOD_OK;
}

void AudioMonitor::attach() {
    if (m_dsp) return;
    auto* system = getAudioSystem();
    if (!system) return;

    FMOD_DSP_DESCRIPTION desc = {};
    std::strncpy(desc.name, "ToastyReplayMonitor", sizeof(desc.name) - 1);
    desc.version = 1;
    desc.numinputbuffers = 1;
    desc.numoutputbuffers = 1;
    desc.read = &AudioMonitor::readCallback;

    if (system->createDSP(&desc, &m_dsp) != FMOD_OK || !m_dsp) {
        m_dsp = nullptr;
        return;
    }

    FMOD::ChannelGroup* master = nullptr;
    if (system->getMasterChannelGroup(&master) != FMOD_OK || !master) {
        m_dsp->release();
        m_dsp = nullptr;
        return;
    }
    master->addDSP(FMOD_CHANNELCONTROL_DSP_HEAD, m_dsp);

    m_peakLeft.store(0.f, std::memory_order_relaxed);
    m_peakRight.store(0.f, std::memory_order_relaxed);
}

void AudioMonitor::detach() {
    if (!m_dsp) return;
    auto* system = getAudioSystem();
    FMOD::ChannelGroup* master = nullptr;
    if (system && system->getMasterChannelGroup(&master) == FMOD_OK && master)
        master->removeDSP(m_dsp);
    m_dsp->release();
    m_dsp = nullptr;
    m_peakLeft.store(0.f, std::memory_order_relaxed);
    m_peakRight.store(0.f, std::memory_order_relaxed);
}
