#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "audio_player.hpp"
#include "cast_client.hpp"
#include "library.hpp"
#include "nfc_reader.hpp"
#include "sync_client.hpp"
#include "weather_client.hpp"

struct PlayerSnapshot {
    std::string playlist_id;
    std::string playlist_name;
    std::string track_filename;
    std::string track_title;
    std::string track_artist;
    int track_index = -1;
    bool playing = false;
    bool paused = false;
    double position_sec = 0.0;
    double duration_sec = 0.0;
    float volume = 0.85f;
    int repeat_mode = 1;
    bool shuffle = false;
    bool pairing_active = false;
    std::string pairing_playlist_id;
    std::string pairing_label;
    int battery_percent = -1;
    bool battery_charging = false;
    bool cast_active = false;
    bool cast_connected = false;
    std::string cast_device_name;
    std::string cast_device_ip;
    std::string cast_status;
    bool screen_dimmed = false;
    int screen_mode = 0; // 0=Normal, 1=Clock, 2=Dimmed
};

struct WebServerCallbacks {
    std::function<PlayerSnapshot()> getPlayerSnapshot;
    std::function<void(const std::string& playlistId)> playPlaylist;
    std::function<void()> play;
    std::function<void()> pause;
    std::function<void()> togglePlayPause;
    std::function<void()> nextTrack;
    std::function<void()> prevTrack;
    std::function<void(double seconds)> seekTo;
    std::function<void(double deltaSeconds)> seekRelative;
    std::function<void(float volume)> setVolume;
    std::function<void(RepeatMode mode)> setRepeatMode;
    std::function<void(bool shuffle)> setShuffle;
    std::function<void(bool active, const std::string& playlistId, const std::string& label)> setPairingMode;
    std::function<void()> scanCastDevices;
    std::function<void(const CastDevice& device)> connectCast;
    std::function<void()> disconnectCast;
    std::function<void()> toggleScreenDim;
    std::function<void()> scanSyncPeers;
    std::function<void(const std::string& ip, uint16_t port, SyncMode mode)> startSyncFromPeer;
    std::function<void()> cancelSync;
    std::function<void(const AlarmConfig& cfg)> setAlarmConfig;
    std::function<void()> testAlarm;
    std::function<void(const WeatherConfig& cfg)> setWeatherConfig;
    std::function<void()> refreshWeather;
    std::function<WeatherStatus()> getWeatherStatus;
    std::function<void(const std::string& pathPrefix)> beforeDeletePath;
    std::function<void()> onLibraryChanged;
};

class WebServer {
public:
    WebServer(Library& library, NfcReader& nfcReader, CastClient& castClient,
              SyncClient& syncClient, WebServerCallbacks callbacks);
    ~WebServer();

    bool start(uint16_t port = 8080);
    void stop();

    bool isRunning() const { return m_running.load(); }
    uint16_t getPort() const { return m_port; }
    std::string getIpAddress() const;
    std::string getUrl() const;

private:
    void serverThreadFunc();
    void workerThreadFunc();
    void handleClient(int clientFd);
    void refreshIpAddress();

    static void sendAll(int fd, const void* data, size_t len);
    static void sendResponse(int fd, int statusCode, const char* statusText,
                             const char* contentType, const std::string& body);
    static void sendJson(int fd, int statusCode, const std::string& jsonBody);
    static std::string urlDecode(const std::string& str);
    static std::string getQueryParam(const std::string& query, const std::string& key);
    static bool streamBodyToFile(int fd, const std::string& initialBytes,
                                 size_t contentLength, const std::string& destPath,
                                 size_t maxBytes);
    void streamAudioFile(int fd, const std::string& filePath,
                         const std::string& rangeHeader, bool headOnly);

    Library& m_library;
    NfcReader& m_nfc;
    CastClient& m_cast;
    SyncClient& m_sync;
    WebServerCallbacks m_cb;

    std::atomic<bool> m_running{false};
    uint16_t m_port = 8080;
    int m_serverFd = -1;
    std::thread m_thread;

    // Fixed worker pool (avoids spawning/destroying pthreads on Switch per HTTP poll)
    std::vector<std::thread> m_workers;
    std::mutex m_queueMutex;
    std::condition_variable m_queueCv;
    std::deque<int> m_clientQueue;

    mutable std::mutex m_ipMutex;
    std::string m_ipAddress = "0.0.0.0";
};
