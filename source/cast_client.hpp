#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct CastDevice {
    std::string id;
    std::string name;
    std::string model;
    std::string ip;
    uint16_t port = 8009;
    bool is_group = false;
    bool saved = false;
};

struct CastMessage {
    std::string source_id = "sender-0";
    std::string destination_id = "receiver-0";
    std::string ns;
    std::string payload_utf8;
};

struct CastStatus {
    bool connected = false;
    bool connecting = false;
    bool app_ready = false;
    bool loaded = false;
    bool playing = false;
    bool paused = false;
    bool buffering = false;
    bool scanning = false;
    double position_sec = 0.0;
    double duration_sec = 0.0;
    float volume = 0.7f;
    std::string device_name;
    std::string device_ip;
    uint16_t device_port = 8009;
    std::string status_message = "Not connected";
};

struct CastMediaRequest {
    std::string url;
    std::string title;
    std::string artist;
    std::string album;
    std::string cover_url;
    double start_sec = 0.0;
    bool autoplay = true;
};

class CastClient {
public:
    CastClient() = default;
    ~CastClient();

    // Non-blocking mDNS scan on background thread
    void startScan(const std::vector<CastDevice>& savedDevices = {});
    std::vector<CastDevice> getDevices() const;

    // Connect / disconnect to a Google Home / Chromecast speaker
    bool connect(const CastDevice& device);
    void disconnect();

    // Playback commands (safe to call from main or web thread)
    void loadMedia(const CastMediaRequest& req);
    void play();
    void pause();
    void togglePlayPause();
    void seekTo(double seconds);
    void seekRelative(double deltaSeconds);
    void stopMedia();
    void setVolume(float level);

    CastStatus getStatus() const;
    bool isActive() const;
    bool consumeTrackFinished();

    // Live Cast & HTTP streaming debug log (accessible via /api/cast/log)
    void logEvent(const std::string& msg);
    std::vector<std::string> getDebugLog() const;
    void clearDebugLog();

    // Pure wire helpers (public for unit testing)
    static std::vector<uint8_t> buildMdnsQueryPacket(const std::string& serviceName = "_googlecast._tcp.local",
                                                     uint16_t qtype = 12,
                                                     bool unicastResponse = true);
    static std::vector<CastDevice> parseMdnsResponsePacket(const uint8_t* data, size_t len,
                                                           const std::string& fallbackIp = "");
    static std::vector<uint8_t> encodeCastMessage(const CastMessage& msg);
    static bool decodeCastMessage(const uint8_t* data, size_t len, CastMessage& outMsg);

private:
    enum class CmdType {
        LoadMedia,
        Play,
        Pause,
        Seek,
        StopMedia,
        SetVolume
    };

    struct Command {
        CmdType type;
        CastMediaRequest media;
        double value = 0.0;
    };

    void scanThreadFunc(std::vector<CastDevice> savedDevices);
    void castThreadFunc(CastDevice target);
    static uint64_t nowMs();

    // Scan state
    std::atomic<bool> m_scanning{false};
    std::thread m_scanThread;
    mutable std::mutex m_devicesMutex;
    std::vector<CastDevice> m_devices;

    // Session state
    std::atomic<bool> m_sessionRunning{false};
    std::thread m_sessionThread;

    mutable std::mutex m_mutex;
    CastStatus m_status;
    std::deque<Command> m_cmdQueue;
    bool m_trackFinished = false;
    uint64_t m_lastMediaPosUpdateMs = 0;
    double m_lastReportedPosSec = 0.0;

    mutable std::mutex m_logMutex;
    std::deque<std::string> m_debugLog;
    uint64_t m_logStartMs = 0;
};
