#pragma once

#include <mutex>
#include <optional>
#include <string>
#include <vector>

struct TrackInfo {
    std::string filename;
    std::string path;
    std::string title;
    std::string artist;
    double duration_sec = 0.0;
    uint64_t file_size = 0;
};

struct Playlist {
    std::string id;
    std::string name;
    std::string color = "#FF7043";
    std::string icon = "music";
    std::string cover_file; // relative filename inside playlist folder, e.g., "cover.jpg"
    std::vector<TrackInfo> tracks;
    int resume_track_index = 0;
    double resume_position_sec = 0.0;
};

struct NfcCardMapping {
    std::string uid; // normalized uppercase colon-separated hex, e.g. "04:A1:B2:C3:D4:E5:F6"
    std::string playlist_id;
    std::string label;
};

struct SavedCastDevice {
    std::string name;
    std::string ip;
    uint16_t port = 8009;
};

enum class RepeatMode {
    Off = 0,
    Playlist = 1,
    Single = 2
};

enum class ControlAction {
    None = 0,
    PlayPause,
    NextTrack,
    PrevTrack,
    VolumeUp,
    VolumeDown,
    FastForward,
    Rewind,
    DimScreen,
    ToggleRepeat,
    ToggleShuffle,
    OpenPlaylists,
    OpenCast,
    OpenPairNfc,
    OpenServerQr,
    Count
};

enum class StickPlaybackMode {
    Disabled = 0,
    Tracks = 1,
    Volume = 2,
    Count = 3
};

struct ControlConfig {
    ControlAction triggers   = ControlAction::PlayPause;   // L / ZL / R / ZR
    ControlAction stickClick = ControlAction::DimScreen;   // L3 / R3
    ControlAction faceUp     = ControlAction::VolumeUp;    // D-Pad Up / X
    ControlAction faceDown   = ControlAction::VolumeDown;  // D-Pad Down / B
    ControlAction faceRight  = ControlAction::NextTrack;   // D-Pad Right / A
    ControlAction faceLeft   = ControlAction::PrevTrack;   // D-Pad Left / Y
    ControlAction railSL     = ControlAction::Rewind;      // SL (left rail)
    ControlAction railSR     = ControlAction::FastForward; // SR (right rail)
    StickPlaybackMode stickTilt = StickPlaybackMode::Disabled;
};

const char* controlActionName(ControlAction action);
const char* stickPlaybackModeName(StickPlaybackMode mode);

struct WeatherConfig {
    std::string zip_code;       // e.g. "90210" or city name "Seattle"
    std::string location_name;  // resolved display name, e.g. "Beverly Hills, CA"
    double latitude = 0.0;
    double longitude = 0.0;
    bool has_coords = false;
    bool use_celsius = false;   // default Fahrenheit
};

struct AlarmConfig {
    bool enabled = false;
    int hour24 = 7;             // 0..23 (default 7:00 AM)
    int minute = 0;             // 0..59
    bool repeat = true;         // false = Once (auto-disables after firing)
    uint8_t days_mask = 0x3E;   // bit 0=Sun .. bit 6=Sat (default Mon-Fri = 0x3E)
    std::string playlist_id;    // playlist to start on wake-up (empty = active or first playlist)
    float volume = 0.75f;       // 0.10..1.00
};

std::string formatAlarmTime12h(int hour24, int minute);
std::string formatAlarmSchedule(const AlarmConfig& cfg);
bool shouldAlarmTrigger(const AlarmConfig& cfg, int wday, int hour24, int minute);

struct AppSettings {
    float volume = 0.85f;
    RepeatMode repeat_mode = RepeatMode::Playlist;
    bool shuffle = false;
    std::string last_playlist_id;
    std::string last_sync_ip;
    ControlConfig controls;
    WeatherConfig weather;
    AlarmConfig alarm;
};

class Library {
public:
    explicit Library(const std::string& baseDir = "sdmc:/switch/YotoSwitch");

    bool init();
    bool save();
    void rescanDisk();

    std::string getBaseDir() const { return m_baseDir; }
    std::string getPlaylistsDir() const { return m_baseDir + "/playlists"; }
    std::string getPlaylistDir(const std::string& playlistId) const { return m_baseDir + "/playlists/" + playlistId; }
    std::string getCoverPath(const Playlist& pl) const;

    // Playlists
    std::vector<Playlist> getPlaylists() const;
    std::optional<Playlist> getPlaylistById(const std::string& id) const;
    std::string createPlaylist(const std::string& name, const std::string& color = "#FF7043", const std::string& icon = "music");
    bool upsertPlaylistWithId(const std::string& id, const std::string& name, const std::string& color, const std::string& icon);
    bool updatePlaylist(const std::string& id, const std::string& name, const std::string& color, const std::string& icon);
    bool deletePlaylist(const std::string& id);
    bool setPlaylistCover(const std::string& id, const std::string& coverFilename);
    void updateResumeState(const std::string& playlistId, int trackIndex, double positionSec);
    void updateTrackDuration(const std::string& playlistId, const std::string& filename, double durationSec);

    // Tracks
    bool addTrackFile(const std::string& playlistId, const std::string& filename);
    bool deleteTrack(const std::string& playlistId, const std::string& filename);
    bool reorderTracks(const std::string& playlistId, const std::vector<std::string>& orderedFilenames);

    // NFC Cards
    std::vector<NfcCardMapping> getCards() const;
    std::optional<NfcCardMapping> findCardByUid(const std::string& uid) const;
    bool bindCard(const std::string& uid, const std::string& playlistId, const std::string& label = "");
    bool deleteCard(const std::string& uid);

    // Saved Google Cast speakers (manual fallback / favorites)
    std::vector<SavedCastDevice> getSavedCastDevices() const;
    bool saveCastDevice(const std::string& name, const std::string& ip, uint16_t port = 8009);
    bool deleteSavedCastDevice(const std::string& ip);

    // Settings
    AppSettings getSettings() const;
    void setVolume(float volume);
    void setRepeatMode(RepeatMode mode);
    void setShuffle(bool shuffle);
    void setLastPlaylistId(const std::string& playlistId);
    void setLastSyncIp(const std::string& ip);
    void setControlConfig(const ControlConfig& cfg);
    void setWeatherConfig(const WeatherConfig& cfg);
    void setAlarmConfig(const AlarmConfig& cfg);

    // Utilities
    static std::string normalizeUid(const std::string& raw);
    static std::string slugify(const std::string& input);
    static std::string sanitizeFilename(const std::string& input);
    static bool isMp3Filename(const std::string& filename);
    static void readMp3Tags(const std::string& fullPath, std::string& outTitle, std::string& outArtist);
    static bool ensureDirectory(const std::string& path);

private:
    bool saveLocked();
    void scanPlaylistTracksLocked(Playlist& pl);
    std::string generateUniquePlaylistIdLocked(const std::string& baseName) const;

    std::string m_baseDir;
    std::string m_configPath;
    mutable std::mutex m_mutex;
    std::vector<Playlist> m_playlists;
    std::vector<NfcCardMapping> m_cards;
    std::vector<SavedCastDevice> m_castDevices;
    AppSettings m_settings;
};
