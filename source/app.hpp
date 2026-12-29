#pragma once

#include <switch.h>

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

#include "audio_player.hpp"
#include "cast_client.hpp"
#include "library.hpp"
#include "nfc_reader.hpp"
#include "sync_client.hpp"
#include "ui.hpp"
#include "weather_client.hpp"
#include "web_server.hpp"

class App {
public:
    App();
    ~App();

    bool init();
    void run();
    void shutdown();

private:
    void postAction(std::function<void()> fn);
    void processPendingActions();
    void processNfcEvents();
    void processInput(PadState& pad);
    void processTouch();
    void updatePlaybackState();
    void refreshUiSnapshot();

    void playPlaylist(const std::string& playlistId, bool useResume = true);
    void playTrack(const std::string& playlistId, int trackIndex, double startSec = 0.0);
    void nextTrack(bool fromAutoAdvance = false);
    void prevTrack();
    void adjustVolume(float delta);
    void cycleRepeatMode();
    void toggleShuffle();
    void startPairing(const std::string& playlistId, const std::string& label = "");
    void cancelPairing();
    void renamePlaylistWithKeyboard(const std::string& playlistId);
    void scanCastDevices();
    void connectCastDevice(const CastDevice& dev);
    void disconnectCastDevice();
    void loadCurrentTrackOnCast(double startSec, bool autoplay);
    void scanSyncPeers();
    void startSyncFromPeer(const std::string& ip, uint16_t port, SyncMode mode);
    void enterSyncIpWithKeyboard();
    void setScreenMode(ScreenMode mode);
    void cycleScreenMode();
    void activateMainMenuItem(int index);
    void cycleControlSetting(int rowIndex, int delta);
    void executeControlAction(ControlAction action);
    void adjustAlarmSetting(int rowIndex, int delta);
    void toggleAlarmDay(int dayIndex);
    void triggerAlarmNow(bool fromSchedule);
    void checkAlarmTrigger();
    void activateWeatherRow(int rowIndex);
    void enterWeatherZipWithKeyboard();
    void applyWeatherConfig(const WeatherConfig& cfg, bool forceRefresh = true);
    void applyAlarmConfig(const AlarmConfig& cfg);
    std::string buildTrackStreamUrl(const std::string& playlistId, const std::string& filename) const;
    void showToast(const std::string& msg, uint32_t durationMs = 3000);
    void saveCurrentResumeState();

    Library m_library;
    AudioPlayer m_audio;
    NfcReader m_nfc;
    CastClient m_cast;
    SyncClient m_sync;
    WeatherClient m_weather;
    UiRenderer m_ui;
    std::unique_ptr<WebServer> m_server;

    UiState m_state;
    bool m_shouldExit = false;
    bool m_mediaPlaybackAwake = false;

    // Button hold / scrub / menu navigation tracking
    uint32_t m_ffHoldStart = 0;
    uint32_t m_rwHoldStart = 0;
    uint32_t m_lastScrubTick = 0;
    bool m_ffScrubbed = false;
    bool m_rwScrubbed = false;
    int m_prevStickDir = 0; // 0=None, 1=Up, 2=Down, 3=Left, 4=Right
    uint32_t m_lastNavRepeatTick = 0;
    uint32_t m_lastHorizRepeatTick = 0;
    uint32_t m_lastVolRepeatTick = 0;
    uint32_t m_lastVolSaveTick = 0;
    bool m_volumeDirty = false;
    uint32_t m_lastResumeSaveTick = 0;
    uint32_t m_lastBatteryPollTick = 0;
    uint32_t m_lastAlarmCheckTick = 0;
    int64_t m_lastAlarmTriggerKey = -1;
    bool m_prevTouchDown = false;

    // Cross-thread queue (WebServer -> Main thread) & status snapshot
    std::mutex m_actionMutex;
    std::deque<std::function<void()>> m_pendingActions;

    mutable std::mutex m_snapMutex;
    PlayerSnapshot m_snapshot;
};
