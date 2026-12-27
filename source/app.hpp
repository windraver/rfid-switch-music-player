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
#include "ui.hpp"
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
    void setScreenDimmed(bool dimmed);
    void activateMainMenuItem(int index);
    std::string buildTrackStreamUrl(const std::string& playlistId, const std::string& filename) const;
    void showToast(const std::string& msg, uint32_t durationMs = 3000);
    void saveCurrentResumeState();

    Library m_library;
    AudioPlayer m_audio;
    NfcReader m_nfc;
    CastClient m_cast;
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
    uint32_t m_lastVolRepeatTick = 0;
    uint32_t m_lastVolSaveTick = 0;
    bool m_volumeDirty = false;
    uint32_t m_lastResumeSaveTick = 0;
    uint32_t m_lastBatteryPollTick = 0;
    bool m_prevTouchDown = false;

    // Cross-thread queue (WebServer -> Main thread) & status snapshot
    std::mutex m_actionMutex;
    std::deque<std::function<void()>> m_pendingActions;

    mutable std::mutex m_snapMutex;
    PlayerSnapshot m_snapshot;
};
