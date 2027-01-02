#include "audio_backend.h"

#include "runtime_log.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>

#include <SDL3/SDL_init.h>

AudioBackend& AudioBackend::Instance() {
    static AudioBackend instance;
    return instance;
}

float AudioBackend::EffectiveGainLocked() const {
    return m_muted ? 0.0f : m_masterVolume;
}

void AudioBackend::ApplyGainLocked() {
    if (m_stream && !SDL_SetAudioStreamGain(m_stream, EffectiveGainLocked())) {
        RT_LOG(RT_TAG_AUDIO) << "SDL_SetAudioStreamGain failed: " << SDL_GetError() << std::endl;
    }
}

void AudioBackend::SetMasterVolume(float volume) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_masterVolume = std::clamp(volume, 0.0f, 1.0f);
    ApplyGainLocked();
}

void AudioBackend::SetMuted(bool muted) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_muted = muted;
    ApplyGainLocked();
}

void AudioBackend::SetFrontendSink(RuntimeFrontend::PcmSink sink, void* opaque) {
    std::lock_guard lock(m_mutex);
    m_frontendSink = sink;
    m_frontendOpaque = opaque;
}

bool AudioBackend::EnsureInitializedLocked(uint32_t sampleRate, uint32_t channels) {
    if (m_frontendSink) {
        if (channels != 2 || (sampleRate != 32000 && sampleRate != 48000)) return false;
        m_sampleRate = sampleRate; m_channels = channels; m_initialized = true;
        return true;
    }
    if (m_initialized && m_sampleRate == sampleRate && m_channels == channels) {
        return true;
    }
    if (!m_openRetry.Allowed(audio_stall::Clock::now())) {
        return false;
    }
    if (OpenLocked(sampleRate, channels)) {
        m_openRetry.Reset();
        return true;
    }
    m_openRetry.Failed(audio_stall::Clock::now());
    return false;
}

bool AudioBackend::OpenLocked(uint32_t sampleRate, uint32_t channels) {
    if (m_stream) {
        SDL_DestroyAudioStream(m_stream);
        m_stream = nullptr;
    }

    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        RT_LOG(RT_TAG_AUDIO) << "SDL_InitSubSystem(SDL_INIT_AUDIO) failed: " << SDL_GetError() << std::endl;
        return false;
    }

    SDL_AudioSpec spec{};
    spec.format = SDL_AUDIO_S16LE;
    spec.channels = static_cast<int>(channels);
    spec.freq = static_cast<int>(sampleRate);

    SDL_AudioStream* stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (!stream) {
        RT_LOG(RT_TAG_AUDIO) << "SDL_OpenAudioDeviceStream failed: " << SDL_GetError() << std::endl;
        return false;
    }

    if (!SDL_ResumeAudioStreamDevice(stream)) {
        RT_LOG(RT_TAG_AUDIO) << "SDL_ResumeAudioStreamDevice failed: " << SDL_GetError() << std::endl;
        SDL_DestroyAudioStream(stream);
        return false;
    }

    if (!SDL_SetAudioStreamGain(stream, EffectiveGainLocked())) {
        RT_LOG(RT_TAG_AUDIO) << "SDL_SetAudioStreamGain failed: " << SDL_GetError() << std::endl;
        SDL_DestroyAudioStream(stream);
        return false;
    }

    m_stream = stream;
    m_spec = spec;
    m_sampleRate = sampleRate;
    m_channels = channels;
    m_initialized = true;
    return true;
}

bool AudioBackend::Init(uint32_t sampleRate, uint32_t channels) {
    std::lock_guard<std::mutex> lock(m_mutex);
    return EnsureInitializedLocked(sampleRate, channels);
}

void AudioBackend::Shutdown() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_stream) {
        SDL_DestroyAudioStream(m_stream);
        m_stream = nullptr;
    }
    if (m_initialized && !m_frontendSink) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
    m_initialized = false;
    m_sampleRate = 0;
    m_channels = 0;
    m_reportedDroppedBlock = false;
    m_stallWatch.Reset();
    m_openRetry.Reset();
    m_convertBuffer.clear();
}

uint32_t AudioBackend::QueueLimitBytesLocked() const {
    constexpr uint32_t queueMs = 120;

    const uint64_t bytesPerSecond = static_cast<uint64_t>(m_spec.freq) *
                                    static_cast<uint64_t>(m_spec.channels) *
                                    sizeof(int16_t);
    return static_cast<uint32_t>((bytesPerSecond * queueMs) / 1000u);
}

// The stream the game opened can die under it while the app is in the background: the
// system disconnects the phone's low-latency stream during a long sleep, and SDL's restart
// on the way back only logs a failure instead of recovering the device. Nothing else ever
// reopens the stream, so the sound stays gone until the app is relaunched. Rebuilding the
// stream here is that relaunch, without the relaunch: a fresh stream on the same spec.
bool AudioBackend::ReopenStreamLocked() {
    if (!m_stream || m_frontendSink) {
        return false;
    }
    SDL_DestroyAudioStream(m_stream);
    m_stream = nullptr;
    m_initialized = false;
    m_reportedDroppedBlock = false;
    if (!EnsureInitializedLocked(m_sampleRate, m_channels)) {
        RT_LOG(RT_TAG_AUDIO) << "audio output reopen failed; the game runs silent until the next retry" << std::endl;
        return false;
    }
    RT_LOG(RT_TAG_AUDIO) << "audio output reopened; sound should be back" << std::endl;
    return true;
}

bool AudioBackend::QueueHasCapacityLocked(int incomingBytes) {
    if (!m_stream) {
        return false;
    }
    const int queued = SDL_GetAudioStreamQueued(m_stream);
    if (queued < 0) {
        m_stallWatch.Observe(false, audio_stall::Clock::now());
        return true;
    }
    const uint32_t maxQueued = QueueLimitBytesLocked();
    if (static_cast<uint64_t>(queued) + static_cast<uint64_t>(std::max(incomingBytes, 0)) > maxQueued) {
        // Match Dolphin's FIFO overflow behavior: preserve the continuous audio
        // already queued and discard the new block.  Clearing SDL's entire
        // stream creates an audible discontinuity (the severe crackle seen when
        // VI-batched DMA briefly outran playback).
        // A drop is audible; report the first one so it is not invisible.
        if (!m_reportedDroppedBlock) {
            m_reportedDroppedBlock = true;
            RT_LOG(RT_TAG_AUDIO) << "output queue full (" << queued << "/" << maxQueued
                      << " bytes); dropping blocks to preserve continuity" << std::endl;
        }
        // A full queue that never drains is not backpressure, it is a dead stream (see
        // ReopenStreamLocked). The watch only fires on a continuous stall, and a reopen
        // that works puts this block into the fresh stream instead of dropping it.
        if (m_stallWatch.Observe(true, audio_stall::Clock::now())) {
            RT_LOG(RT_TAG_AUDIO) << "output queue still full after "
                      << std::chrono::duration_cast<std::chrono::milliseconds>(audio_stall::kStallLimit).count()
                      << " ms; the stream is dead, reopening it" << std::endl;
            return ReopenStreamLocked();
        }
        return false;
    }
    m_stallWatch.Observe(false, audio_stall::Clock::now());
    return true;
}

bool AudioBackend::PushWiiAiSamplesBE16(const uint8_t* data, size_t bytes) {
    if (!data || bytes == 0) {
        return false;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_initialized || (!m_stream && !m_frontendSink)) {
        return false;
    }

    const size_t sampleCount = bytes / sizeof(int16_t);
    if (sampleCount == 0) {
        return false;
    }

    if (m_convertBuffer.size() < sampleCount) {
        m_convertBuffer.resize(sampleCount);
    }

    const size_t frameCount = sampleCount / 2;
    for (size_t frame = 0; frame < frameCount; ++frame) {
        const size_t rightOffset = frame * 4;
        const size_t leftOffset = rightOffset + 2;
        const uint16_t right = static_cast<uint16_t>(data[rightOffset]) << 8 |
                               static_cast<uint16_t>(data[rightOffset + 1]);
        const uint16_t left = static_cast<uint16_t>(data[leftOffset]) << 8 |
                              static_cast<uint16_t>(data[leftOffset + 1]);
        m_convertBuffer[frame * 2] = static_cast<int16_t>(left);
        m_convertBuffer[frame * 2 + 1] = static_cast<int16_t>(right);
    }

    if (m_frontendSink) {
        const float gain = EffectiveGainLocked();
        for (size_t i = 0; i < frameCount * 2; ++i)
            m_convertBuffer[i] = static_cast<int16_t>(m_convertBuffer[i] * gain);
        return m_frontendSink(m_frontendOpaque, m_convertBuffer.data(), frameCount, m_sampleRate) == frameCount;
    }
    const int lenBytes = static_cast<int>(frameCount * 2 * sizeof(int16_t));
    if (!QueueHasCapacityLocked(lenBytes)) {
        return true;
    }
    if (!SDL_PutAudioStreamData(m_stream, m_convertBuffer.data(), lenBytes)) {
        RT_LOG(RT_TAG_AUDIO) << "SDL_PutAudioStreamData failed: " << SDL_GetError() << std::endl;
        return false;
    }

    return true;
}

bool AudioBackend::PushSamplesLE16(const int16_t* samples, size_t sampleCount) {
    if (!samples || sampleCount == 0) {
        return false;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_initialized || (!m_stream && !m_frontendSink)) {
        return false;
    }

    if (m_frontendSink) {
        const size_t frames = sampleCount / 2;
        m_convertBuffer.assign(samples, samples + frames * 2);
        const float gain = EffectiveGainLocked();
        for (auto& value : m_convertBuffer) value = static_cast<int16_t>(value * gain);
        return m_frontendSink(m_frontendOpaque, m_convertBuffer.data(), frames, m_sampleRate) == frames;
    }
    const int lenBytes = static_cast<int>(sampleCount * sizeof(int16_t));
    if (!QueueHasCapacityLocked(lenBytes)) {
        return true;
    }
    if (!SDL_PutAudioStreamData(m_stream, samples, lenBytes)) {
        RT_LOG(RT_TAG_AUDIO) << "SDL_PutAudioStreamData failed: " << SDL_GetError() << std::endl;
        return false;
    }

    return true;
}
