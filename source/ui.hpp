#pragma once

#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "audio_player.hpp"
#include "cast_client.hpp"
#include "library.hpp"
#include "nfc_reader.hpp"
#include "sync_client.hpp"
#include "weather_client.hpp"

enum class ScreenMode {
    Normal = 0,
    Clock = 1,   // 1st click: huge bright bedside clock + small Now Playing text
    Dimmed = 2   // 2nd click: huge ultra-dim night clock on pure black
};

enum class UiModal {
    None = 0,
    MainMenu,
    Playlists,
    PairNfc,
    ServerQr,
    CastDevices,
    ControlSettings,
    SyncSwitch,
    AlarmSettings,
    WeatherSettings
};

enum class TouchAction {
    None = 0,
    TogglePlayPause,
    PrevTrack,
    NextTrack,
    Rewind15,
    FastForward15,
    SeekFraction,
    OpenMainMenu,
    SelectMainMenuIndex,
    OpenPlaylists,
    OpenPairNfc,
    OpenServerQr,
    OpenCastDevices,
    CloseModal,
    SelectPlaylistIndex,
    SelectTrackIndex,
    BindLastUidNow,
    ToggleRepeat,
    ToggleShuffle,
    VolumeUp,
    VolumeDown,
    RenameSelectedPlaylist,
    SelectCastDeviceIndex,
    RescanCastDevices,
    ToggleScreenDim,
    CycleControlSettingIndex,
    SelectSyncPeerIndex,
    RescanSyncPeers,
    ToggleSyncMode,
    EnterSyncIpKeyboard,
    CancelSync,
    AlarmRowAction,
    AlarmToggleDay,
    WeatherRowAction
};

struct TouchEventResult {
    TouchAction action = TouchAction::None;
    int index = -1;
    double fraction = 0.0;
};

struct UiState {
    UiModal modal = UiModal::None;
    std::vector<Playlist> playlists;
    std::vector<NfcCardMapping> cards;

    std::string active_playlist_id;
    int active_track_index = -1;

    // Browser, Main Menu & Control Settings modal selection
    int main_menu_cursor = 0;
    int control_settings_cursor = 0;
    int browser_playlist_cursor = 0;
    int browser_track_cursor = 0;
    bool browser_focus_tracks = false;

    // Pairing modal state
    bool pairing_active = false;
    std::string pairing_playlist_id;
    std::string pairing_playlist_name;
    std::string pairing_label;

    // Audio & NFC snapshots
    AudioStatus audio;
    NfcReaderStatus nfc;
    RepeatMode repeat_mode = RepeatMode::Playlist;
    bool shuffle = false;

    // Web server info
    std::string server_url;
    std::string server_ip;
    bool server_running = false;

    // Toast notification
    std::string toast_text;
    uint32_t toast_expire_ticks = 0;

    // Scrub feedback
    bool scrubbing_ff = false;
    bool scrubbing_rw = false;

    // System battery status
    int battery_percent = -1;
    bool battery_charging = false;

    // Google Cast, Sync, Controls, Alarm, Weather & Screen Mode status
    CastStatus cast;
    std::vector<CastDevice> cast_devices;
    int cast_cursor = 0; // 0 = Switch Speakers, 1..N = cast_devices[i-1]
    SyncProgress sync;
    std::vector<SyncPeer> sync_peers;
    int sync_cursor = 0;
    SyncMode sync_selected_mode = SyncMode::Merge;
    ScreenMode screen_mode = ScreenMode::Normal;
    ControlConfig controls;
    AlarmConfig alarm;
    int alarm_cursor = 0;
    int alarm_day_cursor = 1; // 0=Sun..6=Sat
    WeatherConfig weather_config;
    WeatherStatus weather;
    int weather_cursor = 0;
};

class UiRenderer {
public:
    UiRenderer() = default;
    ~UiRenderer();

    bool init(const std::string& baseDir = "sdmc:/switch/YotoSwitch");
    void shutdown();

    void render(const UiState& state);
    TouchEventResult handleTouchTap(int x, int y, const UiState& state);
    void invalidateCoverCache();

private:
    struct RectHit {
        SDL_Rect rect;
        TouchAction action;
        int index = -1;
    };

    void drawTopBar(const UiState& state);
    void drawMainStage(const UiState& state);
    void drawBottomBar(const UiState& state);
    void drawYotoPixelArt(int x, int y, int size, const std::string& iconName, SDL_Color tint,
                          const std::array<float, 16>& eqBars, bool isPlaying);
    void drawMainMenuModal(const UiState& state);
    void drawControlSettingsModal(const UiState& state);
    void drawSyncModal(const UiState& state);
    void drawAlarmModal(const UiState& state);
    void drawWeatherModal(const UiState& state);
    void drawPlaylistsModal(const UiState& state);
    void drawPairModal(const UiState& state);
    void drawServerQrModal(const UiState& state);
    void drawCastModal(const UiState& state);
    void drawClockScreen(const UiState& state, bool dimmed);
    void drawToast(const UiState& state);

    void drawText(TTF_Font* font, const std::string& text, int x, int y,
                  SDL_Color color, int maxWidth = 0, bool centerX = false);
    SDL_Texture* getCoverTexture(const Playlist& pl);
    static SDL_Color parseHexColor(const std::string& hex, SDL_Color fallback = {255, 112, 67, 255});
    static std::string formatTime(double seconds);
    static std::string formatClock12Hour();
    static std::string formatDateLong();
    static void getClock12HourParts(std::string& outTime, std::string& outAmPm);

    struct CachedText {
        SDL_Texture* tex = nullptr;
        int w = 0;
        int h = 0;
    };

    void clearTextCache();

    std::string m_baseDir = "sdmc:/switch/YotoSwitch";
    SDL_Window* m_window = nullptr;
    SDL_Renderer* m_renderer = nullptr;
    TTF_Font* m_fontSmall = nullptr;
    TTF_Font* m_fontBody = nullptr;
    TTF_Font* m_fontHeading = nullptr;
    TTF_Font* m_fontTitle = nullptr;
    TTF_Font* m_fontHuge = nullptr;
    TTF_Font* m_fontClockAmPm = nullptr;
    TTF_Font* m_fontClockGiant = nullptr;

    std::unordered_map<std::string, SDL_Texture*> m_coverCache;
    std::unordered_map<std::string, CachedText> m_textCache;
    std::vector<RectHit> m_hitBoxes;
    SDL_Rect m_progressBarRect{0, 0, 0, 0};
};
