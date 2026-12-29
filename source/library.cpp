#include "library.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

#include "json.hpp"

using json = nlohmann::json;

namespace {

const char* kPalette[] = {
    "#FF7043", "#29B6F6", "#66BB6A", "#AB47BC",
    "#FFA726", "#EC407A", "#26A69A", "#5C6BC0"
};

const char* kIcons[] = {
    "music", "star", "rocket", "dino", "book", "moon",
    "train", "heart", "sun", "robot", "cat", "castle"
};

bool fileExists(const std::string& path) {
    struct stat st {};
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

uint64_t getFileSizeBytes(const std::string& path) {
    struct stat st {};
    if (stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
        return static_cast<uint64_t>(st.st_size);
    }
    return 0;
}

bool dirExists(const std::string& path) {
    struct stat st {};
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

void removeDirectoryRecursive(const std::string& dirPath) {
    DIR* dir = opendir(dirPath.c_str());
    if (!dir) return;
    struct dirent* ent = nullptr;
    while ((ent = readdir(dir)) != nullptr) {
        std::string name = ent->d_name;
        if (name == "." || name == "..") continue;
        std::string full = dirPath + "/" + name;
        struct stat st {};
        if (stat(full.c_str(), &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                removeDirectoryRecursive(full);
            } else {
                unlink(full.c_str());
            }
        }
    }
    closedir(dir);
    rmdir(dirPath.c_str());
}

std::string trimString(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && (std::isspace(static_cast<unsigned char>(s[start])) || s[start] == '\0')) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && (std::isspace(static_cast<unsigned char>(s[end - 1])) || s[end - 1] == '\0')) {
        --end;
    }
    return s.substr(start, end - start);
}

std::string cleanFilenameToTitle(const std::string& filename) {
    std::string base = filename;
    size_t dot = base.find_last_of('.');
    if (dot != std::string::npos) {
        base = base.substr(0, dot);
    }
    for (char& c : base) {
        if (c == '_' || c == '-') c = ' ';
    }
    return trimString(base);
}

std::string decodeId3Text(const unsigned char* data, size_t len) {
    if (len < 1) return "";
    unsigned char encoding = data[0];
    const unsigned char* payload = data + 1;
    size_t payloadLen = len - 1;

    if (encoding == 0 || encoding == 3) {
        // ISO-8859-1 or UTF-8
        std::string result;
        result.reserve(payloadLen);
        for (size_t i = 0; i < payloadLen; ++i) {
            if (payload[i] == 0) break;
            if (encoding == 0 && payload[i] >= 0x80) {
                // Simple Latin-1 -> UTF-8
                result.push_back(static_cast<char>(0xC0 | (payload[i] >> 6)));
                result.push_back(static_cast<char>(0x80 | (payload[i] & 0x3F)));
            } else {
                result.push_back(static_cast<char>(payload[i]));
            }
        }
        return trimString(result);
    } else if (encoding == 1 || encoding == 2) {
        // UTF-16 with BOM (1) or UTF-16BE (2)
        bool littleEndian = false;
        size_t offset = 0;
        if (encoding == 1 && payloadLen >= 2) {
            if (payload[0] == 0xFF && payload[1] == 0xFE) {
                littleEndian = true;
                offset = 2;
            } else if (payload[0] == 0xFE && payload[1] == 0xFF) {
                littleEndian = false;
                offset = 2;
            }
        }
        std::string out;
        for (size_t i = offset; i + 1 < payloadLen; i += 2) {
            uint16_t code = littleEndian
                ? static_cast<uint16_t>(payload[i] | (payload[i + 1] << 8))
                : static_cast<uint16_t>((payload[i] << 8) | payload[i + 1]);
            if (code == 0) break;
            if (code < 0x80) {
                out.push_back(static_cast<char>(code));
            } else if (code < 0x800) {
                out.push_back(static_cast<char>(0xC0 | (code >> 6)));
                out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
            } else {
                out.push_back(static_cast<char>(0xE0 | (code >> 12)));
                out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
            }
        }
        return trimString(out);
    }
    return "";
}

} // namespace

const char* controlActionName(ControlAction action) {
    switch (action) {
        case ControlAction::None:          return "Disabled";
        case ControlAction::PlayPause:     return "Play / Pause";
        case ControlAction::NextTrack:     return "Next Track";
        case ControlAction::PrevTrack:     return "Previous Track";
        case ControlAction::VolumeUp:      return "Volume Up";
        case ControlAction::VolumeDown:    return "Volume Down";
        case ControlAction::FastForward:   return "Fast Forward (+15s)";
        case ControlAction::Rewind:        return "Rewind (-15s)";
        case ControlAction::DimScreen:     return "Standby Clock / Dim";
        case ControlAction::ToggleRepeat:  return "Cycle Repeat";
        case ControlAction::ToggleShuffle: return "Toggle Shuffle";
        case ControlAction::OpenPlaylists: return "Open Playlists";
        case ControlAction::OpenCast:      return "Cast Speakers";
        case ControlAction::OpenPairNfc:   return "Pair NFC Card";
        case ControlAction::OpenServerQr:  return "Web Server QR";
        default:                           return "Disabled";
    }
}

const char* stickPlaybackModeName(StickPlaybackMode mode) {
    switch (mode) {
        case StickPlaybackMode::Disabled: return "Disabled (Kid-Safe)";
        case StickPlaybackMode::Tracks:   return "Prev / Next Track";
        case StickPlaybackMode::Volume:   return "Volume Up / Down";
        default:                          return "Disabled (Kid-Safe)";
    }
}

std::string formatAlarmTime12h(int hour24, int minute) {
    int h = ((hour24 % 24) + 24) % 24;
    int m = std::clamp(minute, 0, 59);
    const char* ampm = (h >= 12) ? "PM" : "AM";
    int h12 = h % 12;
    if (h12 == 0) h12 = 12;
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%d:%02d %s", h12, m, ampm);
    return std::string(buf);
}

std::string formatAlarmSchedule(const AlarmConfig& cfg) {
    if (!cfg.repeat) return "Once";
    uint8_t mask = cfg.days_mask & 0x7F;
    if (mask == 0x7F) return "Every Day";
    if (mask == 0x3E) return "Weekdays";
    if (mask == 0x41) return "Weekends";
    if (mask == 0x00) return "No Days";
    static const char* kDays[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    std::string out;
    for (int d = 0; d < 7; ++d) {
        if (mask & (1u << d)) {
            if (!out.empty()) out += ", ";
            out += kDays[d];
        }
    }
    return out;
}

bool shouldAlarmTrigger(const AlarmConfig& cfg, int wday, int hour24, int minute) {
    if (!cfg.enabled) return false;
    if (wday < 0 || wday > 6) return false;
    if (cfg.hour24 != hour24 || cfg.minute != minute) return false;
    if (!cfg.repeat) return true;
    return (cfg.days_mask & static_cast<uint8_t>(1u << wday)) != 0;
}

Library::Library(const std::string& baseDir)
    : m_baseDir(baseDir), m_configPath(baseDir + "/config.json") {}

bool Library::ensureDirectory(const std::string& path) {
    if (path.empty()) return false;
    if (dirExists(path)) return true;

    std::string current;
    size_t pos = 0;
    // Preserve Switch mount prefix like "sdmc:/"
    size_t colonPos = path.find(":/");
    if (colonPos != std::string::npos) {
        current = path.substr(0, colonPos + 2);
        pos = colonPos + 2;
    } else if (path[0] == '/') {
        current = "/";
        pos = 1;
    }

    while (pos < path.size()) {
        size_t nextSlash = path.find('/', pos);
        std::string part = (nextSlash == std::string::npos)
            ? path.substr(pos)
            : path.substr(pos, nextSlash - pos);
        if (!part.empty()) {
            if (!current.empty() && current.back() != '/') current += "/";
            current += part;
            if (!dirExists(current)) {
                mkdir(current.c_str(), 0777);
            }
        }
        if (nextSlash == std::string::npos) break;
        pos = nextSlash + 1;
    }
    return dirExists(path);
}

bool Library::init() {
    std::lock_guard<std::mutex> lock(m_mutex);
    ensureDirectory(m_baseDir);
    ensureDirectory(getPlaylistsDir());

    m_playlists.clear();
    m_cards.clear();
    m_castDevices.clear();

    if (fileExists(m_configPath)) {
        try {
            std::ifstream f(m_configPath);
            json root = json::parse(f);

            if (root.contains("settings") && root["settings"].is_object()) {
                const auto& s = root["settings"];
                m_settings.volume = std::clamp(s.value("volume", 0.85f), 0.0f, 1.0f);
                int rm = s.value("repeat_mode", 1);
                m_settings.repeat_mode = static_cast<RepeatMode>(std::clamp(rm, 0, 2));
                m_settings.shuffle = s.value("shuffle", false);
                m_settings.last_playlist_id = s.value("last_playlist_id", std::string(""));
                m_settings.last_sync_ip = s.value("last_sync_ip", std::string(""));
                if (s.contains("controls") && s["controls"].is_object()) {
                    const auto& c = s["controls"];
                    auto clampAct = [&](const char* key, ControlAction def) -> ControlAction {
                        int v = c.value(key, static_cast<int>(def));
                        int maxV = static_cast<int>(ControlAction::Count) - 1;
                        return static_cast<ControlAction>(std::clamp(v, 0, maxV));
                    };
                    m_settings.controls.triggers   = clampAct("triggers",   ControlAction::PlayPause);
                    m_settings.controls.stickClick = clampAct("stickClick", ControlAction::DimScreen);
                    m_settings.controls.faceUp     = clampAct("faceUp",     ControlAction::VolumeUp);
                    m_settings.controls.faceDown   = clampAct("faceDown",   ControlAction::VolumeDown);
                    m_settings.controls.faceRight  = clampAct("faceRight",  ControlAction::NextTrack);
                    m_settings.controls.faceLeft   = clampAct("faceLeft",   ControlAction::PrevTrack);
                    m_settings.controls.railSL     = clampAct("railSL",     ControlAction::Rewind);
                    m_settings.controls.railSR     = clampAct("railSR",     ControlAction::FastForward);
                    int sm = c.value("stickTilt", static_cast<int>(StickPlaybackMode::Disabled));
                    m_settings.controls.stickTilt = static_cast<StickPlaybackMode>(
                        std::clamp(sm, 0, static_cast<int>(StickPlaybackMode::Count) - 1));
                }
                if (s.contains("weather") && s["weather"].is_object()) {
                    const auto& w = s["weather"];
                    m_settings.weather.zip_code = trimString(w.value("zip_code", std::string("")));
                    m_settings.weather.location_name = trimString(w.value("location_name", std::string("")));
                    m_settings.weather.latitude = w.value("latitude", 0.0);
                    m_settings.weather.longitude = w.value("longitude", 0.0);
                    m_settings.weather.has_coords = w.value("has_coords", false);
                    m_settings.weather.use_celsius = w.value("use_celsius", false);
                }
                if (s.contains("alarm") && s["alarm"].is_object()) {
                    const auto& a = s["alarm"];
                    m_settings.alarm.enabled = a.value("enabled", false);
                    m_settings.alarm.hour24 = std::clamp(a.value("hour24", 7), 0, 23);
                    m_settings.alarm.minute = std::clamp(a.value("minute", 0), 0, 59);
                    m_settings.alarm.repeat = a.value("repeat", true);
                    m_settings.alarm.days_mask = static_cast<uint8_t>(a.value("days_mask", 0x3E) & 0x7F);
                    m_settings.alarm.playlist_id = a.value("playlist_id", std::string(""));
                    m_settings.alarm.volume = std::clamp(a.value("volume", 0.75f), 0.10f, 1.0f);
                }
            }

            if (root.contains("playlists") && root["playlists"].is_array()) {
                for (const auto& pj : root["playlists"]) {
                    if (!pj.is_object()) continue;
                    Playlist pl;
                    pl.id = pj.value("id", std::string(""));
                    if (pl.id.empty()) continue;
                    pl.name = pj.value("name", pl.id);
                    pl.color = pj.value("color", std::string("#FF7043"));
                    pl.icon = pj.value("icon", std::string("music"));
                    pl.cover_file = pj.value("cover_file", std::string(""));
                    pl.resume_track_index = pj.value("resume_track_index", 0);
                    pl.resume_position_sec = pj.value("resume_position_sec", 0.0);

                    if (pj.contains("tracks") && pj["tracks"].is_array()) {
                        for (const auto& tj : pj["tracks"]) {
                            if (!tj.is_object()) continue;
                            TrackInfo t;
                            t.filename = tj.value("filename", std::string(""));
                            if (t.filename.empty()) continue;
                            t.path = getPlaylistDir(pl.id) + "/" + t.filename;
                            t.title = tj.value("title", cleanFilenameToTitle(t.filename));
                            t.artist = tj.value("artist", std::string(""));
                            t.duration_sec = tj.value("duration_sec", 0.0);
                            pl.tracks.push_back(std::move(t));
                        }
                    }
                    m_playlists.push_back(std::move(pl));
                }
            }

            if (root.contains("cards") && root["cards"].is_array()) {
                for (const auto& cj : root["cards"]) {
                    if (!cj.is_object()) continue;
                    NfcCardMapping c;
                    c.uid = normalizeUid(cj.value("uid", std::string("")));
                    c.playlist_id = cj.value("playlist_id", std::string(""));
                    c.label = cj.value("label", std::string(""));
                    if (!c.uid.empty() && !c.playlist_id.empty()) {
                        m_cards.push_back(std::move(c));
                    }
                }
            }

            if (root.contains("cast_devices") && root["cast_devices"].is_array()) {
                for (const auto& dj : root["cast_devices"]) {
                    if (!dj.is_object()) continue;
                    SavedCastDevice d;
                    d.name = trimString(dj.value("name", std::string("")));
                    d.ip = trimString(dj.value("ip", std::string("")));
                    d.port = static_cast<uint16_t>(std::clamp(dj.value("port", 8009), 1, 65535));
                    if (!d.ip.empty()) {
                        if (d.name.empty()) d.name = d.ip;
                        m_castDevices.push_back(std::move(d));
                    }
                }
            }
        } catch (...) {
            // Fall back gracefully if config is corrupted
        }
    }

    // Sync with folders and files currently on SD card
    // Scan playlists directory for new folders and tracks
    DIR* dir = opendir(getPlaylistsDir().c_str());
    if (dir) {
        struct dirent* ent = nullptr;
        while ((ent = readdir(dir)) != nullptr) {
            std::string name = ent->d_name;
            if (name == "." || name == "..") continue;
            std::string fullPath = getPlaylistsDir() + "/" + name;
            if (!dirExists(fullPath)) continue;

            auto it = std::find_if(m_playlists.begin(), m_playlists.end(),
                                   [&](const Playlist& p) { return p.id == name; });
            if (it == m_playlists.end()) {
                Playlist pl;
                pl.id = name;
                pl.name = cleanFilenameToTitle(name);
                size_t idx = m_playlists.size();
                pl.color = kPalette[idx % (sizeof(kPalette) / sizeof(kPalette[0]))];
                pl.icon = kIcons[idx % (sizeof(kIcons) / sizeof(kIcons[0]))];
                m_playlists.push_back(std::move(pl));
            }
        }
        closedir(dir);
    }

    for (auto& pl : m_playlists) {
        ensureDirectory(getPlaylistDir(pl.id));
        scanPlaylistTracksLocked(pl);
    }

    // Create a friendly starter playlist if completely empty
    if (m_playlists.empty()) {
        Playlist starter;
        starter.id = "my-first-playlist";
        starter.name = "My First Playlist";
        starter.color = "#FF7043";
        starter.icon = "music";
        ensureDirectory(getPlaylistDir(starter.id));
        m_playlists.push_back(std::move(starter));
    }

    saveLocked();
    return true;
}

void Library::rescanDisk() {
    std::lock_guard<std::mutex> lock(m_mutex);
    ensureDirectory(getPlaylistsDir());

    DIR* dir = opendir(getPlaylistsDir().c_str());
    if (dir) {
        struct dirent* ent = nullptr;
        while ((ent = readdir(dir)) != nullptr) {
            std::string name = ent->d_name;
            if (name == "." || name == "..") continue;
            std::string fullPath = getPlaylistsDir() + "/" + name;
            if (!dirExists(fullPath)) continue;

            auto it = std::find_if(m_playlists.begin(), m_playlists.end(),
                                   [&](const Playlist& p) { return p.id == name; });
            if (it == m_playlists.end()) {
                Playlist pl;
                pl.id = name;
                pl.name = cleanFilenameToTitle(name);
                size_t idx = m_playlists.size();
                pl.color = kPalette[idx % (sizeof(kPalette) / sizeof(kPalette[0]))];
                pl.icon = kIcons[idx % (sizeof(kIcons) / sizeof(kIcons[0]))];
                m_playlists.push_back(std::move(pl));
            }
        }
        closedir(dir);
    }

    for (auto& pl : m_playlists) {
        scanPlaylistTracksLocked(pl);
    }
    saveLocked();
}

void Library::scanPlaylistTracksLocked(Playlist& pl) {
    std::string pdir = getPlaylistDir(pl.id);
    if (!dirExists(pdir)) return;

    std::vector<std::string> diskFiles;
    std::string foundCover;

    DIR* dir = opendir(pdir.c_str());
    if (dir) {
        struct dirent* ent = nullptr;
        while ((ent = readdir(dir)) != nullptr) {
            std::string name = ent->d_name;
            if (name == "." || name == "..") continue;
            std::string full = pdir + "/" + name;
            if (!fileExists(full)) continue;

            if (isMp3Filename(name)) {
                diskFiles.push_back(name);
            } else {
                std::string lower = name;
                std::transform(lower.begin(), lower.end(), lower.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (lower == "cover.jpg" || lower == "cover.jpeg" || lower == "cover.png") {
                    foundCover = name;
                }
            }
        }
        closedir(dir);
    }

    std::sort(diskFiles.begin(), diskFiles.end());

    // Keep existing order for tracks that still exist on disk
    std::vector<TrackInfo> updated;
    for (auto& existing : pl.tracks) {
        auto it = std::find(diskFiles.begin(), diskFiles.end(), existing.filename);
        if (it != diskFiles.end()) {
            existing.path = pdir + "/" + existing.filename;
            existing.file_size = getFileSizeBytes(existing.path);
            updated.push_back(existing);
        }
    }

    // Append newly discovered MP3 files
    for (const auto& fname : diskFiles) {
        auto it = std::find_if(updated.begin(), updated.end(),
                               [&](const TrackInfo& t) { return t.filename == fname; });
        if (it == updated.end()) {
            TrackInfo t;
            t.filename = fname;
            t.path = pdir + "/" + fname;
            t.file_size = getFileSizeBytes(t.path);
            readMp3Tags(t.path, t.title, t.artist);
            if (t.title.empty()) {
                t.title = cleanFilenameToTitle(fname);
            }
            updated.push_back(std::move(t));
        }
    }

    pl.tracks = std::move(updated);
    if (!pl.cover_file.empty() && !fileExists(pdir + "/" + pl.cover_file)) {
        pl.cover_file.clear();
    }
    if (pl.cover_file.empty() && !foundCover.empty()) {
        pl.cover_file = foundCover;
    }

    if (pl.tracks.empty()) {
        pl.resume_track_index = 0;
        pl.resume_position_sec = 0.0;
    } else if (pl.resume_track_index < 0 || pl.resume_track_index >= static_cast<int>(pl.tracks.size())) {
        pl.resume_track_index = 0;
        pl.resume_position_sec = 0.0;
    }
}

bool Library::save() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return saveLocked();
}

bool Library::saveLocked() {
    ensureDirectory(m_baseDir);

    json root;
    root["version"] = 1;
    root["settings"] = {
        {"volume", m_settings.volume},
        {"repeat_mode", static_cast<int>(m_settings.repeat_mode)},
        {"shuffle", m_settings.shuffle},
        {"last_playlist_id", m_settings.last_playlist_id},
        {"last_sync_ip", m_settings.last_sync_ip},
        {"controls", {
            {"triggers",   static_cast<int>(m_settings.controls.triggers)},
            {"stickClick", static_cast<int>(m_settings.controls.stickClick)},
            {"faceUp",     static_cast<int>(m_settings.controls.faceUp)},
            {"faceDown",   static_cast<int>(m_settings.controls.faceDown)},
            {"faceRight",  static_cast<int>(m_settings.controls.faceRight)},
            {"faceLeft",   static_cast<int>(m_settings.controls.faceLeft)},
            {"railSL",     static_cast<int>(m_settings.controls.railSL)},
            {"railSR",     static_cast<int>(m_settings.controls.railSR)},
            {"stickTilt",  static_cast<int>(m_settings.controls.stickTilt)}
        }},
        {"weather", {
            {"zip_code",      m_settings.weather.zip_code},
            {"location_name", m_settings.weather.location_name},
            {"latitude",      m_settings.weather.latitude},
            {"longitude",     m_settings.weather.longitude},
            {"has_coords",    m_settings.weather.has_coords},
            {"use_celsius",   m_settings.weather.use_celsius}
        }},
        {"alarm", {
            {"enabled",     m_settings.alarm.enabled},
            {"hour24",      m_settings.alarm.hour24},
            {"minute",      m_settings.alarm.minute},
            {"repeat",      m_settings.alarm.repeat},
            {"days_mask",   static_cast<int>(m_settings.alarm.days_mask & 0x7F)},
            {"playlist_id", m_settings.alarm.playlist_id},
            {"volume",      m_settings.alarm.volume}
        }}
    };

    json plArr = json::array();
    for (const auto& pl : m_playlists) {
        json tracksArr = json::array();
        for (const auto& t : pl.tracks) {
            tracksArr.push_back({
                {"filename", t.filename},
                {"title", t.title},
                {"artist", t.artist},
                {"duration_sec", t.duration_sec}
            });
        }
        plArr.push_back({
            {"id", pl.id},
            {"name", pl.name},
            {"color", pl.color},
            {"icon", pl.icon},
            {"cover_file", pl.cover_file},
            {"resume_track_index", pl.resume_track_index},
            {"resume_position_sec", pl.resume_position_sec},
            {"tracks", tracksArr}
        });
    }
    root["playlists"] = plArr;

    json cardsArr = json::array();
    for (const auto& c : m_cards) {
        cardsArr.push_back({
            {"uid", c.uid},
            {"playlist_id", c.playlist_id},
            {"label", c.label}
        });
    }
    root["cards"] = cardsArr;

    json castArr = json::array();
    for (const auto& d : m_castDevices) {
        castArr.push_back({
            {"name", d.name},
            {"ip", d.ip},
            {"port", d.port}
        });
    }
    root["cast_devices"] = castArr;

    std::string tmpPath = m_configPath + ".tmp";
    std::ofstream out(tmpPath, std::ios::trunc);
    if (!out.is_open()) return false;
    out << root.dump(2);
    out.flush();
    out.close();

    unlink(m_configPath.c_str());
    return rename(tmpPath.c_str(), m_configPath.c_str()) == 0;
}

std::string Library::getCoverPath(const Playlist& pl) const {
    if (pl.cover_file.empty()) return "";
    return getPlaylistDir(pl.id) + "/" + pl.cover_file;
}

std::vector<Playlist> Library::getPlaylists() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_playlists;
}

std::optional<Playlist> Library::getPlaylistById(const std::string& id) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& pl : m_playlists) {
        if (pl.id == id) return pl;
    }
    return std::nullopt;
}

std::string Library::generateUniquePlaylistIdLocked(const std::string& baseName) const {
    std::string slug = slugify(baseName);
    if (slug.empty()) slug = "playlist";

    std::string candidate = slug;
    int suffix = 2;
    while (std::any_of(m_playlists.begin(), m_playlists.end(),
                       [&](const Playlist& p) { return p.id == candidate; })) {
        candidate = slug + "-" + std::to_string(suffix++);
    }
    return candidate;
}

std::string Library::createPlaylist(const std::string& name, const std::string& color, const std::string& icon) {
    std::lock_guard<std::mutex> lock(m_mutex);
    Playlist pl;
    pl.name = trimString(name);
    if (pl.name.empty()) pl.name = "Untitled Playlist";
    pl.id = generateUniquePlaylistIdLocked(pl.name);
    pl.color = color.empty() ? kPalette[m_playlists.size() % 8] : color;
    pl.icon = icon.empty() ? "music" : icon;

    ensureDirectory(getPlaylistDir(pl.id));
    m_playlists.push_back(pl);
    saveLocked();
    return pl.id;
}

bool Library::upsertPlaylistWithId(const std::string& id, const std::string& name, const std::string& color, const std::string& icon) {
    if (id.empty() || id == "." || id == ".." || id.find('/') != std::string::npos || id.find('\\') != std::string::npos) {
        return false;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& pl : m_playlists) {
        if (pl.id == id) {
            if (!name.empty()) pl.name = trimString(name);
            if (!color.empty()) pl.color = color;
            if (!icon.empty()) pl.icon = icon;
            ensureDirectory(getPlaylistDir(pl.id));
            saveLocked();
            return true;
        }
    }
    Playlist pl;
    pl.id = id;
    pl.name = trimString(name);
    if (pl.name.empty()) pl.name = cleanFilenameToTitle(id);
    pl.color = color.empty() ? kPalette[m_playlists.size() % 8] : color;
    pl.icon = icon.empty() ? "music" : icon;
    ensureDirectory(getPlaylistDir(pl.id));
    m_playlists.push_back(std::move(pl));
    saveLocked();
    return true;
}

bool Library::updatePlaylist(const std::string& id, const std::string& name, const std::string& color, const std::string& icon) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& pl : m_playlists) {
        if (pl.id == id) {
            if (!name.empty()) pl.name = trimString(name);
            if (!color.empty()) pl.color = color;
            if (!icon.empty()) pl.icon = icon;
            saveLocked();
            return true;
        }
    }
    return false;
}

bool Library::deletePlaylist(const std::string& id) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = std::find_if(m_playlists.begin(), m_playlists.end(),
                           [&](const Playlist& p) { return p.id == id; });
    if (it == m_playlists.end()) return false;

    removeDirectoryRecursive(getPlaylistDir(id));
    m_playlists.erase(it);

    // Unlink any cards pointing to this playlist
    m_cards.erase(std::remove_if(m_cards.begin(), m_cards.end(),
                                 [&](const NfcCardMapping& c) { return c.playlist_id == id; }),
                  m_cards.end());

    if (m_settings.last_playlist_id == id) {
        m_settings.last_playlist_id.clear();
    }
    saveLocked();
    return true;
}

bool Library::setPlaylistCover(const std::string& id, const std::string& coverFilename) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& pl : m_playlists) {
        if (pl.id == id) {
            pl.cover_file = coverFilename;
            saveLocked();
            return true;
        }
    }
    return false;
}

void Library::updateResumeState(const std::string& playlistId, int trackIndex, double positionSec) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& pl : m_playlists) {
        if (pl.id == playlistId) {
            pl.resume_track_index = std::max(0, trackIndex);
            pl.resume_position_sec = std::max(0.0, positionSec);
            saveLocked();
            return;
        }
    }
}

void Library::updateTrackDuration(const std::string& playlistId, const std::string& filename, double durationSec) {
    if (durationSec <= 0.0) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& pl : m_playlists) {
        if (pl.id == playlistId) {
            for (auto& t : pl.tracks) {
                if (t.filename == filename) {
                    if (std::abs(t.duration_sec - durationSec) > 0.5) {
                        t.duration_sec = durationSec;
                        saveLocked();
                    }
                    return;
                }
            }
        }
    }
}

bool Library::addTrackFile(const std::string& playlistId, const std::string& filename) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& pl : m_playlists) {
        if (pl.id == playlistId) {
            std::string full = getPlaylistDir(pl.id) + "/" + filename;
            if (!fileExists(full)) return false;

            auto it = std::find_if(pl.tracks.begin(), pl.tracks.end(),
                                   [&](const TrackInfo& t) { return t.filename == filename; });
            TrackInfo info;
            info.filename = filename;
            info.path = full;
            info.file_size = getFileSizeBytes(full);
            readMp3Tags(full, info.title, info.artist);
            if (info.title.empty()) info.title = cleanFilenameToTitle(filename);

            if (it != pl.tracks.end()) {
                *it = std::move(info);
            } else {
                pl.tracks.push_back(std::move(info));
            }
            saveLocked();
            return true;
        }
    }
    return false;
}

bool Library::deleteTrack(const std::string& playlistId, const std::string& filename) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& pl : m_playlists) {
        if (pl.id == playlistId) {
            auto it = std::find_if(pl.tracks.begin(), pl.tracks.end(),
                                   [&](const TrackInfo& t) { return t.filename == filename; });
            if (it == pl.tracks.end()) return false;
            unlink(it->path.c_str());
            pl.tracks.erase(it);
            if (pl.resume_track_index >= static_cast<int>(pl.tracks.size())) {
                pl.resume_track_index = 0;
                pl.resume_position_sec = 0.0;
            }
            saveLocked();
            return true;
        }
    }
    return false;
}

bool Library::reorderTracks(const std::string& playlistId, const std::vector<std::string>& orderedFilenames) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& pl : m_playlists) {
        if (pl.id == playlistId) {
            std::vector<TrackInfo> reordered;
            for (const auto& fn : orderedFilenames) {
                auto it = std::find_if(pl.tracks.begin(), pl.tracks.end(),
                                       [&](const TrackInfo& t) { return t.filename == fn; });
                if (it != pl.tracks.end()) {
                    reordered.push_back(*it);
                }
            }
            // Keep any remaining tracks not mentioned in orderedFilenames
            for (const auto& existing : pl.tracks) {
                auto it = std::find_if(reordered.begin(), reordered.end(),
                                       [&](const TrackInfo& t) { return t.filename == existing.filename; });
                if (it == reordered.end()) {
                    reordered.push_back(existing);
                }
            }
            pl.tracks = std::move(reordered);
            saveLocked();
            return true;
        }
    }
    return false;
}

std::vector<NfcCardMapping> Library::getCards() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_cards;
}

std::optional<NfcCardMapping> Library::findCardByUid(const std::string& uid) const {
    std::string norm = normalizeUid(uid);
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& c : m_cards) {
        if (c.uid == norm) return c;
    }
    return std::nullopt;
}

bool Library::bindCard(const std::string& uid, const std::string& playlistId, const std::string& label) {
    std::string norm = normalizeUid(uid);
    if (norm.empty() || playlistId.empty()) return false;

    std::lock_guard<std::mutex> lock(m_mutex);
    bool playlistExists = std::any_of(m_playlists.begin(), m_playlists.end(),
                                      [&](const Playlist& p) { return p.id == playlistId; });
    if (!playlistExists) return false;

    for (auto& c : m_cards) {
        if (c.uid == norm) {
            c.playlist_id = playlistId;
            if (!label.empty()) c.label = label;
            saveLocked();
            return true;
        }
    }

    NfcCardMapping mapping;
    mapping.uid = norm;
    mapping.playlist_id = playlistId;
    mapping.label = label;
    m_cards.push_back(std::move(mapping));
    saveLocked();
    return true;
}

bool Library::deleteCard(const std::string& uid) {
    std::string norm = normalizeUid(uid);
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = std::remove_if(m_cards.begin(), m_cards.end(),
                             [&](const NfcCardMapping& c) { return c.uid == norm; });
    if (it == m_cards.end()) return false;
    m_cards.erase(it, m_cards.end());
    saveLocked();
    return true;
}

std::vector<SavedCastDevice> Library::getSavedCastDevices() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_castDevices;
}

bool Library::saveCastDevice(const std::string& name, const std::string& ip, uint16_t port) {
    std::string cleanIp = trimString(ip);
    std::string cleanName = trimString(name);
    if (cleanIp.empty()) return false;
    if (cleanName.empty()) cleanName = cleanIp;
    if (port == 0) port = 8009;

    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& d : m_castDevices) {
        if (d.ip == cleanIp && d.port == port) {
            d.name = cleanName;
            saveLocked();
            return true;
        }
    }
    m_castDevices.push_back({cleanName, cleanIp, port});
    saveLocked();
    return true;
}

bool Library::deleteSavedCastDevice(const std::string& ip) {
    std::string cleanIp = trimString(ip);
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = std::remove_if(m_castDevices.begin(), m_castDevices.end(),
                             [&](const SavedCastDevice& d) { return d.ip == cleanIp; });
    if (it == m_castDevices.end()) return false;
    m_castDevices.erase(it, m_castDevices.end());
    saveLocked();
    return true;
}

AppSettings Library::getSettings() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_settings;
}

void Library::setVolume(float volume) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_settings.volume = std::clamp(volume, 0.0f, 1.0f);
    saveLocked();
}

void Library::setRepeatMode(RepeatMode mode) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_settings.repeat_mode = mode;
    saveLocked();
}

void Library::setShuffle(bool shuffle) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_settings.shuffle = shuffle;
    saveLocked();
}

void Library::setLastPlaylistId(const std::string& playlistId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_settings.last_playlist_id = playlistId;
    saveLocked();
}

void Library::setLastSyncIp(const std::string& ip) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_settings.last_sync_ip = trimString(ip);
    saveLocked();
}

void Library::setControlConfig(const ControlConfig& cfg) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_settings.controls = cfg;
    saveLocked();
}

void Library::setWeatherConfig(const WeatherConfig& cfg) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_settings.weather = cfg;
    m_settings.weather.zip_code = trimString(m_settings.weather.zip_code);
    m_settings.weather.location_name = trimString(m_settings.weather.location_name);
    saveLocked();
}

void Library::setAlarmConfig(const AlarmConfig& cfg) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_settings.alarm = cfg;
    m_settings.alarm.hour24 = std::clamp(m_settings.alarm.hour24, 0, 23);
    m_settings.alarm.minute = std::clamp(m_settings.alarm.minute, 0, 59);
    m_settings.alarm.days_mask &= 0x7F;
    m_settings.alarm.volume = std::clamp(m_settings.alarm.volume, 0.10f, 1.0f);
    saveLocked();
}

std::string Library::normalizeUid(const std::string& raw) {
    std::string hex;
    for (char c : raw) {
        if (std::isxdigit(static_cast<unsigned char>(c))) {
            hex.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
        }
    }
    if (hex.size() < 4) return "";
    std::string formatted;
    for (size_t i = 0; i < hex.size(); ++i) {
        if (i > 0 && (i % 2 == 0)) formatted.push_back(':');
        formatted.push_back(hex[i]);
    }
    return formatted;
}

std::string Library::slugify(const std::string& input) {
    std::string out;
    bool prevDash = false;
    for (unsigned char c : input) {
        if (std::isalnum(c)) {
            out.push_back(static_cast<char>(std::tolower(c)));
            prevDash = false;
        } else if (!prevDash && !out.empty()) {
            out.push_back('-');
            prevDash = true;
        }
    }
    while (!out.empty() && out.back() == '-') out.pop_back();
    if (out.size() > 48) out.resize(48);
    return out;
}

std::string Library::sanitizeFilename(const std::string& input) {
    // Strip any path components
    std::string name = input;
    size_t slash = name.find_last_of("/\\");
    if (slash != std::string::npos) {
        name = name.substr(slash + 1);
    }

    std::string clean;
    for (unsigned char c : name) {
        if (std::isalnum(c) || c == '.' || c == '-' || c == '_' || c == ' ' || c == '(' || c == ')') {
            clean.push_back(static_cast<char>(c));
        } else {
            clean.push_back('_');
        }
    }
    clean = trimString(clean);
    while (!clean.empty() && clean[0] == '.') clean.erase(clean.begin());
    if (clean.empty()) clean = "track.mp3";
    return clean;
}

bool Library::isMp3Filename(const std::string& filename) {
    if (filename.size() < 4) return false;
    std::string ext = filename.substr(filename.size() - 4);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".mp3";
}

void Library::readMp3Tags(const std::string& fullPath, std::string& outTitle, std::string& outArtist) {
    outTitle.clear();
    outArtist.clear();

    FILE* fp = fopen(fullPath.c_str(), "rb");
    if (!fp) return;

    unsigned char header[10];
    if (fread(header, 1, 10, fp) == 10 &&
        header[0] == 'I' && header[1] == 'D' && header[2] == '3') {
        uint8_t verMajor = header[3];
        uint32_t tagSize =
            ((header[6] & 0x7F) << 21) |
            ((header[7] & 0x7F) << 14) |
            ((header[8] & 0x7F) << 7) |
            (header[9] & 0x7F);

        // Cap tag read to 128 KB for speed
        uint32_t toRead = std::min<uint32_t>(tagSize, 131072);
        std::vector<unsigned char> buf(toRead);
        size_t got = fread(buf.data(), 1, toRead, fp);

        size_t pos = 0;
        if (verMajor == 3 || verMajor == 4) {
            // Skip extended header if present
            if ((header[5] & 0x40) && got >= 4) {
                uint32_t extSize = (verMajor == 4)
                    ? (((buf[0] & 0x7F) << 21) | ((buf[1] & 0x7F) << 14) | ((buf[2] & 0x7F) << 7) | (buf[3] & 0x7F))
                    : ((buf[0] << 24) | (buf[1] << 16) | (buf[2] << 8) | buf[3]);
                pos += extSize + (verMajor == 3 ? 4 : 0);
            }
            while (pos + 10 <= got) {
                if (buf[pos] == 0) break;
                char frameId[5] = {
                    static_cast<char>(buf[pos]),
                    static_cast<char>(buf[pos + 1]),
                    static_cast<char>(buf[pos + 2]),
                    static_cast<char>(buf[pos + 3]),
                    '\0'
                };
                uint32_t frameSize = (verMajor == 4)
                    ? (((buf[pos + 4] & 0x7F) << 21) | ((buf[pos + 5] & 0x7F) << 14) |
                       ((buf[pos + 6] & 0x7F) << 7) | (buf[pos + 7] & 0x7F))
                    : ((buf[pos + 4] << 24) | (buf[pos + 5] << 16) |
                       (buf[pos + 6] << 8) | buf[pos + 7]);

                pos += 10;
                if (frameSize == 0 || pos + frameSize > got) break;

                if (strcmp(frameId, "TIT2") == 0 && outTitle.empty()) {
                    outTitle = decodeId3Text(buf.data() + pos, frameSize);
                } else if (strcmp(frameId, "TPE1") == 0 && outArtist.empty()) {
                    outArtist = decodeId3Text(buf.data() + pos, frameSize);
                }
                pos += frameSize;
                if (!outTitle.empty() && !outArtist.empty()) break;
            }
        }
    }

    // Fallback to ID3v1 at end of file
    if (outTitle.empty() || outArtist.empty()) {
        if (fseek(fp, -128, SEEK_END) == 0) {
            char v1[128];
            if (fread(v1, 1, 128, fp) == 128 &&
                v1[0] == 'T' && v1[1] == 'A' && v1[2] == 'G') {
                if (outTitle.empty()) {
                    outTitle = trimString(std::string(v1 + 3, 30));
                }
                if (outArtist.empty()) {
                    outArtist = trimString(std::string(v1 + 33, 30));
                }
            }
        }
    }

    fclose(fp);
}
