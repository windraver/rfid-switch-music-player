#pragma once

#include <array>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

enum class ChimeType {
    None = 0,
    CardTap,
    CardPaired,
    Error
};

struct AudioStatus {
    bool loaded = false;
    bool playing = false;
    bool paused = false;
    bool finished = false;
    double position_sec = 0.0;
    double duration_sec = 0.0;
    float volume = 0.85f;
    std::string current_path;
    std::array<float, 16> eq_bars{};
};

class AudioPlayer {
public:
    AudioPlayer();
    ~AudioPlayer();

    bool init();
    void shutdown();

    bool loadTrack(const std::string& path, double startSec = 0.0, bool autoPlay = true);
    void play();
    void pause();
    void togglePlayPause();
    void stop();

    void seekTo(double seconds);
    void seekRelative(double deltaSeconds);
    void setVolume(float volume);
    float getVolume() const;

    void playChime(ChimeType type);

    AudioStatus getStatus() const;
    bool consumeTrackFinished();

private:
    void audioThreadFunc();
    void renderChimeIntoBuffer(int16_t* stereoBuf, size_t frameCount);
    void updateEqBars(const int16_t* stereoBuf, size_t frameCount);

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_initialized{false};
    std::thread m_thread;

    mutable std::mutex m_mutex;
    struct DecoderImpl;
    DecoderImpl* m_dec = nullptr;

    bool m_loaded = false;
    bool m_playing = false;
    bool m_paused = false;
    bool m_finished = false;
    double m_positionSec = 0.0;
    double m_durationSec = 0.0;
    float m_volume = 0.85f;
    std::string m_currentPath;
    std::array<float, 16> m_eqBars{};

    // Resampler state (decoder rate -> Switch 48000 Hz stereo)
    std::vector<int16_t> m_decodeBuf;
    size_t m_decodeFramesAvailable = 0;
    double m_resamplePos = 0.0;

    // Synthesized Yoto-style UI chime state
    ChimeType m_activeChime = ChimeType::None;
    size_t m_chimeSamplePos = 0;
};
