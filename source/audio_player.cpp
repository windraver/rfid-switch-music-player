#include "audio_player.hpp"

#define DR_MP3_IMPLEMENTATION
#include "dr_mp3.h"

#include <switch.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <malloc.h>

namespace {

constexpr u32 kOutputSampleRate = 48000;
constexpr u32 kOutputChannels = 2;
constexpr size_t kFramesPerBuffer = 2048; // ~42.6ms per buffer
constexpr size_t kBufferDataBytes = kFramesPerBuffer * kOutputChannels * sizeof(int16_t);
constexpr size_t kBufferAlignedBytes = (kBufferDataBytes + 0xFFF) & ~static_cast<size_t>(0xFFF);
constexpr size_t kNumBuffers = 3;
constexpr double kPi = 3.14159265358979323846;

inline int16_t clampS16(int32_t v) {
    if (v > 32767) return 32767;
    if (v < -32768) return -32768;
    return static_cast<int16_t>(v);
}

} // namespace

struct AudioPlayer::DecoderImpl {
    drmp3 mp3{};
    bool active = false;
    uint32_t sampleRate = 48000;
    uint32_t channels = 2;
    uint64_t totalFrames = 0;
    uint64_t currentFrame = 0;
};

AudioPlayer::AudioPlayer() : m_dec(new DecoderImpl()) {}

AudioPlayer::~AudioPlayer() {
    shutdown();
    delete m_dec;
    m_dec = nullptr;
}

bool AudioPlayer::init() {
    if (m_initialized.load()) return true;

    Result rc = audoutInitialize();
    if (R_FAILED(rc)) return false;

    rc = audoutStartAudioOut();
    if (R_FAILED(rc)) {
        audoutExit();
        return false;
    }

    m_running.store(true);
    m_initialized.store(true);
    m_thread = std::thread(&AudioPlayer::audioThreadFunc, this);
    return true;
}

void AudioPlayer::shutdown() {
    if (!m_initialized.load()) return;

    m_running.store(false);
    if (m_thread.joinable()) {
        m_thread.join();
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_dec && m_dec->active) {
            drmp3_uninit(&m_dec->mp3);
            m_dec->active = false;
        }
        m_loaded = false;
        m_playing = false;
        m_paused = false;
    }

    audoutExit();
    m_initialized.store(false);
}

bool AudioPlayer::loadTrack(const std::string& path, double startSec, bool autoPlay) {
    // Open and inspect MP3 outside the audio mutex so large SD files never stall audio DMA
    drmp3 newMp3{};
    if (!drmp3_init_file(&newMp3, path.c_str(), nullptr)) {
        return false;
    }

    uint32_t sampleRate = newMp3.sampleRate > 0 ? newMp3.sampleRate : 44100;
    uint32_t channels = newMp3.channels > 0 ? newMp3.channels : 2;
    uint64_t totalFrames = drmp3_get_pcm_frame_count(&newMp3);
    double durationSec = (totalFrames > 0)
        ? (static_cast<double>(totalFrames) / static_cast<double>(sampleRate))
        : 0.0;
    uint64_t currentFrame = 0;
    double positionSec = 0.0;

    if (startSec > 0.0 && durationSec > 0.0) {
        double clamped = std::clamp(startSec, 0.0, std::max(0.0, durationSec - 1.0));
        uint64_t targetFrame = static_cast<uint64_t>(clamped * sampleRate);
        if (drmp3_seek_to_pcm_frame(&newMp3, targetFrame)) {
            currentFrame = targetFrame;
            positionSec = clamped;
        }
    }

    std::lock_guard<std::mutex> lock(m_mutex);

    if (m_dec->active) {
        drmp3_uninit(&m_dec->mp3);
        m_dec->active = false;
    }

    m_dec->mp3 = newMp3;
    m_dec->active = true;
    m_dec->sampleRate = sampleRate;
    m_dec->channels = channels;
    m_dec->totalFrames = totalFrames;
    m_dec->currentFrame = currentFrame;

    m_loaded = true;
    m_playing = autoPlay;
    m_paused = !autoPlay;
    m_finished = false;
    m_positionSec = positionSec;
    m_durationSec = durationSec;
    m_currentPath = path;
    m_decodeFramesAvailable = 0;
    m_resamplePos = 0.0;
    return true;
}

void AudioPlayer::play() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_loaded) return;
    if (m_finished && m_dec->active) {
        drmp3_seek_to_pcm_frame(&m_dec->mp3, 0);
        m_dec->currentFrame = 0;
        m_positionSec = 0.0;
        m_finished = false;
        m_decodeFramesAvailable = 0;
        m_resamplePos = 0.0;
    }
    m_playing = true;
    m_paused = false;
}

void AudioPlayer::pause() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_loaded) return;
    m_playing = false;
    m_paused = true;
}

void AudioPlayer::togglePlayPause() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_loaded) return;
    if (m_playing) {
        m_playing = false;
        m_paused = true;
    } else {
        if (m_finished && m_dec->active) {
            drmp3_seek_to_pcm_frame(&m_dec->mp3, 0);
            m_dec->currentFrame = 0;
            m_positionSec = 0.0;
            m_finished = false;
            m_decodeFramesAvailable = 0;
            m_resamplePos = 0.0;
        }
        m_playing = true;
        m_paused = false;
    }
}

void AudioPlayer::stop() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_dec->active) {
        drmp3_uninit(&m_dec->mp3);
        m_dec->active = false;
    }
    m_loaded = false;
    m_playing = false;
    m_paused = false;
    m_finished = false;
    m_positionSec = 0.0;
    m_durationSec = 0.0;
    m_currentPath.clear();
    m_decodeFramesAvailable = 0;
    m_resamplePos = 0.0;
    m_eqBars.fill(0.0f);
}

void AudioPlayer::seekTo(double seconds) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_loaded || !m_dec->active) return;

    double clamped = std::max(0.0, seconds);
    if (m_durationSec > 0.0) {
        clamped = std::min(clamped, std::max(0.0, m_durationSec - 0.1));
    }
    uint64_t targetFrame = static_cast<uint64_t>(clamped * m_dec->sampleRate);
    if (drmp3_seek_to_pcm_frame(&m_dec->mp3, targetFrame)) {
        m_dec->currentFrame = targetFrame;
        m_positionSec = clamped;
        m_decodeFramesAvailable = 0;
        m_resamplePos = 0.0;
        m_finished = false;
    }
}

void AudioPlayer::seekRelative(double deltaSeconds) {
    double target = 0.0;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_loaded || !m_dec->active) return;
        target = m_positionSec + deltaSeconds;
    }
    seekTo(target);
}

void AudioPlayer::setVolume(float volume) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_volume = std::clamp(volume, 0.0f, 1.0f);
}

float AudioPlayer::getVolume() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_volume;
}

void AudioPlayer::playChime(ChimeType type) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_activeChime = type;
    m_chimeSamplePos = 0;
}

AudioStatus AudioPlayer::getStatus() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    AudioStatus st;
    st.loaded = m_loaded;
    st.playing = m_playing;
    st.paused = m_paused;
    st.finished = m_finished;
    st.position_sec = m_positionSec;
    st.duration_sec = m_durationSec;
    st.volume = m_volume;
    st.current_path = m_currentPath;
    st.eq_bars = m_eqBars;
    return st;
}

bool AudioPlayer::consumeTrackFinished() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_finished) {
        m_finished = false;
        return true;
    }
    return false;
}

void AudioPlayer::renderChimeIntoBuffer(int16_t* stereoBuf, size_t frameCount) {
    if (m_activeChime == ChimeType::None) return;

    // Gentle two-note warm bell chime (Yoto-style!)
    size_t totalChimeSamples = (m_activeChime == ChimeType::CardPaired) ? (kOutputSampleRate * 32 / 100) : (kOutputSampleRate * 22 / 100);
    double f1 = 523.25; // C5
    double f2 = 659.25; // E5
    double f3 = 783.99; // G5

    if (m_activeChime == ChimeType::Error) {
        f1 = 330.0;
        f2 = 261.63;
        f3 = 261.63;
    }

    for (size_t i = 0; i < frameCount; ++i) {
        if (m_chimeSamplePos >= totalChimeSamples) {
            m_activeChime = ChimeType::None;
            break;
        }
        double t = static_cast<double>(m_chimeSamplePos) / static_cast<double>(kOutputSampleRate);
        double freq = f1;
        double localT = t;

        if (m_activeChime == ChimeType::CardPaired) {
            if (t >= 0.18) { freq = f3; localT = t - 0.18; }
            else if (t >= 0.09) { freq = f2; localT = t - 0.09; }
        } else {
            if (t >= 0.09) { freq = f2; localT = t - 0.09; }
        }

        double env = std::exp(-localT * 18.0) * std::min(1.0, localT * 200.0);
        double wave = (std::sin(2.0 * kPi * freq * t) + 0.35 * std::sin(4.0 * kPi * freq * t)) * env;
        int32_t sample = static_cast<int32_t>(wave * 7500.0 * std::max(0.35f, m_volume));

        stereoBuf[i * 2]     = clampS16(static_cast<int32_t>(stereoBuf[i * 2]) + sample);
        stereoBuf[i * 2 + 1] = clampS16(static_cast<int32_t>(stereoBuf[i * 2 + 1]) + sample);
        ++m_chimeSamplePos;
    }
}

void AudioPlayer::updateEqBars(const int16_t* stereoBuf, size_t frameCount) {
    // Compute 16 animated visual bars from the current output buffer
    const size_t chunk = std::max<size_t>(1, frameCount / 16);
    for (size_t b = 0; b < 16; ++b) {
        float sum = 0.0f;
        size_t start = b * chunk;
        size_t end = std::min(frameCount, start + chunk);
        for (size_t i = start; i < end; i += 2) {
            float s = (std::abs(stereoBuf[i * 2]) + std::abs(stereoBuf[i * 2 + 1])) / 65536.0f;
            sum += s;
        }
        float avg = (end > start) ? (sum / static_cast<float>((end - start + 1) / 2)) : 0.0f;
        float target = std::clamp(avg * 3.2f, 0.0f, 1.0f);
        m_eqBars[b] = m_eqBars[b] * 0.65f + target * 0.35f;
    }
}

void AudioPlayer::audioThreadFunc() {
    AudioOutBuffer buffers[kNumBuffers];
    std::vector<int16_t*> rawPtrs(kNumBuffers, nullptr);

    for (size_t i = 0; i < kNumBuffers; ++i) {
        rawPtrs[i] = static_cast<int16_t*>(memalign(0x1000, kBufferAlignedBytes));
        std::memset(rawPtrs[i], 0, kBufferAlignedBytes);
        buffers[i].next = nullptr;
        buffers[i].buffer = rawPtrs[i];
        buffers[i].buffer_size = kBufferAlignedBytes;
        buffers[i].data_size = kBufferDataBytes;
        buffers[i].data_offset = 0;
        audoutAppendAudioOutBuffer(&buffers[i]);
    }

    m_decodeBuf.resize(4096 * 2);
    std::vector<int16_t> tempDecode(2048 * 2);

    while (m_running.load()) {
        AudioOutBuffer* released = nullptr;
        u32 releasedCount = 0;
        Result rc = audoutWaitPlayFinish(&released, &releasedCount, 100'000'000ULL);
        if (R_FAILED(rc) || !released) {
            continue;
        }

        int16_t* out = static_cast<int16_t*>(released->buffer);
        std::memset(out, 0, kBufferDataBytes);

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_loaded && m_playing && m_dec->active) {
                const double ratio = static_cast<double>(m_dec->sampleRate) / static_cast<double>(kOutputSampleRate);
                // Perceptual volume gain curve
                const float gain = m_volume * m_volume;

                size_t outIdx = 0;
                while (outIdx < kFramesPerBuffer) {
                    // Ensure we have at least 2 decoded frames for linear interpolation
                    size_t idxInt = static_cast<size_t>(m_resamplePos);
                    if (idxInt + 1 >= m_decodeFramesAvailable) {
                        // Carry over last frame if available
                        size_t carry = 0;
                        if (m_decodeFramesAvailable > 0 && idxInt < m_decodeFramesAvailable) {
                            size_t remain = m_decodeFramesAvailable - idxInt;
                            std::memmove(m_decodeBuf.data(),
                                         m_decodeBuf.data() + idxInt * 2,
                                         remain * 2 * sizeof(int16_t));
                            carry = remain;
                            m_resamplePos -= static_cast<double>(idxInt);
                        } else {
                            m_resamplePos = 0.0;
                        }

                        // Decode fresh chunk into pre-allocated scratch buffer
                        const size_t maxFrames = 2048;
                        size_t needed = maxFrames * m_dec->channels;
                        if (tempDecode.size() < needed) tempDecode.resize(needed);
                        drmp3_uint64 readFrames = drmp3_read_pcm_frames_s16(&m_dec->mp3, maxFrames, tempDecode.data());

                        if (readFrames == 0) {
                            // End of track reached
                            m_playing = false;
                            m_paused = false;
                            m_finished = true;
                            break;
                        }

                        if (m_decodeBuf.size() < (carry + readFrames + 2) * 2) {
                            m_decodeBuf.resize((carry + readFrames + 2) * 2);
                        }

                        for (size_t f = 0; f < readFrames; ++f) {
                            int16_t l = tempDecode[f * m_dec->channels];
                            int16_t r = (m_dec->channels >= 2) ? tempDecode[f * m_dec->channels + 1] : l;
                            m_decodeBuf[(carry + f) * 2] = l;
                            m_decodeBuf[(carry + f) * 2 + 1] = r;
                        }
                        m_decodeFramesAvailable = carry + static_cast<size_t>(readFrames);
                        m_dec->currentFrame += readFrames;

                        if (m_decodeFramesAvailable < 2) {
                            // Single last frame
                            int16_t l = static_cast<int16_t>(m_decodeBuf[0] * gain);
                            int16_t r = static_cast<int16_t>(m_decodeBuf[1] * gain);
                            out[outIdx * 2] = l;
                            out[outIdx * 2 + 1] = r;
                            ++outIdx;
                            m_playing = false;
                            m_finished = true;
                            break;
                        }
                        idxInt = static_cast<size_t>(m_resamplePos);
                    }

                    double frac = m_resamplePos - static_cast<double>(idxInt);
                    int16_t l0 = m_decodeBuf[idxInt * 2];
                    int16_t r0 = m_decodeBuf[idxInt * 2 + 1];
                    int16_t l1 = m_decodeBuf[(idxInt + 1) * 2];
                    int16_t r1 = m_decodeBuf[(idxInt + 1) * 2 + 1];

                    float lf = (static_cast<float>(l0) + static_cast<float>(l1 - l0) * static_cast<float>(frac)) * gain;
                    float rf = (static_cast<float>(r0) + static_cast<float>(r1 - r0) * static_cast<float>(frac)) * gain;

                    out[outIdx * 2]     = clampS16(static_cast<int32_t>(lf));
                    out[outIdx * 2 + 1] = clampS16(static_cast<int32_t>(rf));

                    m_resamplePos += ratio;
                    ++outIdx;
                }

                // Compute smooth, accurate played position by subtracting unconsumed buffered frames
                double unconsumed = (m_decodeFramesAvailable > m_resamplePos)
                    ? (static_cast<double>(m_decodeFramesAvailable) - m_resamplePos)
                    : 0.0;
                double playedFrames = std::max(0.0, static_cast<double>(m_dec->currentFrame) - unconsumed);
                m_positionSec = playedFrames / static_cast<double>(m_dec->sampleRate);

                updateEqBars(out, kFramesPerBuffer);
            } else {
                // Smoothly decay EQ bars when paused/stopped
                for (float& b : m_eqBars) b *= 0.80f;
            }

            // Mix any UI/NFC chime on top (works even while paused or idle!)
            renderChimeIntoBuffer(out, kFramesPerBuffer);
        }

        released->data_size = kBufferDataBytes;
        audoutAppendAudioOutBuffer(released);
    }

    // Stop Horizon OS audio output BEFORE freeing DMA-mapped sample buffers
    audoutStopAudioOut();
    for (int16_t* ptr : rawPtrs) {
        free(ptr);
    }
}
