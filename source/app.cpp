#include "app.hpp"

#include <SDL2/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>

namespace {

std::string urlEncodeSegment(const std::string& s) {
    std::string out;
    out.reserve(s.size() * 2);
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            char buf[4];
            std::snprintf(buf, sizeof(buf), "%%%02X", c);
            out += buf;
        }
    }
    return out;
}

} // namespace

App::App() = default;

App::~App() {
    shutdown();
}

void App::postAction(std::function<void()> fn) {
    std::lock_guard<std::mutex> lock(m_actionMutex);
    m_pendingActions.push_back(std::move(fn));
}

void App::showToast(const std::string& msg, uint32_t durationMs) {
    m_state.toast_text = msg;
    m_state.toast_expire_ticks = SDL_GetTicks() + durationMs;
}

bool App::init() {
    std::srand(static_cast<unsigned int>(time(nullptr)));

    m_library.init();
    AppSettings settings = m_library.getSettings();
    m_state.repeat_mode = settings.repeat_mode;
    m_state.shuffle = settings.shuffle;
    m_state.controls = settings.controls;
    m_state.weather_config = settings.weather;
    m_state.alarm = settings.alarm;

    if (!m_audio.init()) {
        return false;
    }
    m_audio.setVolume(settings.volume);

    if (!m_ui.init(m_library.getBaseDir())) {
        return false;
    }

    // Start NFC reader (non-fatal if unavailable e.g. in airplane mode)
    m_nfc.init();

    // Start embedded HTTP file server & Web Manager on port 8080
    WebServerCallbacks cb;
    cb.getPlayerSnapshot = [this]() {
        std::lock_guard<std::mutex> lock(m_snapMutex);
        return m_snapshot;
    };
    cb.playPlaylist = [this](const std::string& id) {
        postAction([this, id]() { playPlaylist(id, true); });
    };
    cb.play = [this]() {
        postAction([this]() {
            if (m_cast.isActive()) {
                if (!m_cast.getStatus().loaded && !m_state.active_playlist_id.empty()) {
                    playPlaylist(m_state.active_playlist_id, true);
                } else {
                    m_cast.play();
                }
            } else if (!m_audio.getStatus().loaded && !m_state.active_playlist_id.empty()) {
                playPlaylist(m_state.active_playlist_id, true);
            } else {
                m_audio.play();
            }
        });
    };
    cb.pause = [this]() {
        postAction([this]() {
            if (m_cast.isActive()) m_cast.pause();
            else m_audio.pause();
            saveCurrentResumeState();
        });
    };
    cb.togglePlayPause = [this]() {
        postAction([this]() {
            if (m_cast.isActive()) {
                if (!m_cast.getStatus().loaded && !m_state.active_playlist_id.empty()) {
                    playPlaylist(m_state.active_playlist_id, true);
                } else {
                    m_cast.togglePlayPause();
                    saveCurrentResumeState();
                }
            } else if (!m_audio.getStatus().loaded && !m_state.active_playlist_id.empty()) {
                playPlaylist(m_state.active_playlist_id, true);
            } else {
                m_audio.togglePlayPause();
                if (!m_audio.getStatus().playing) saveCurrentResumeState();
            }
        });
    };
    cb.nextTrack = [this]() { postAction([this]() { nextTrack(false); }); };
    cb.prevTrack = [this]() { postAction([this]() { prevTrack(); }); };
    cb.seekTo = [this](double sec) {
        postAction([this, sec]() {
            if (m_cast.isActive()) m_cast.seekTo(sec);
            else m_audio.seekTo(sec);
        });
    };
    cb.seekRelative = [this](double d) {
        postAction([this, d]() {
            if (m_cast.isActive()) m_cast.seekRelative(d);
            else m_audio.seekRelative(d);
        });
    };
    cb.setVolume = [this](float v) {
        postAction([this, v]() {
            float clamped = std::clamp(v, 0.0f, 1.0f);
            if (m_cast.isActive()) {
                m_cast.setVolume(clamped);
            } else {
                m_audio.setVolume(clamped);
                m_library.setVolume(clamped);
            }
        });
    };
    cb.setRepeatMode = [this](RepeatMode m) {
        postAction([this, m]() {
            m_state.repeat_mode = m;
            m_library.setRepeatMode(m);
        });
    };
    cb.setShuffle = [this](bool s) {
        postAction([this, s]() {
            m_state.shuffle = s;
            m_library.setShuffle(s);
        });
    };
    cb.setPairingMode = [this](bool active, const std::string& plId, const std::string& label) {
        postAction([this, active, plId, label]() {
            if (active && !plId.empty()) {
                startPairing(plId, label);
            } else {
                cancelPairing();
            }
        });
    };
    cb.scanCastDevices = [this]() {
        postAction([this]() { scanCastDevices(); });
    };
    cb.connectCast = [this](const CastDevice& dev) {
        postAction([this, dev]() { connectCastDevice(dev); });
    };
    cb.disconnectCast = [this]() {
        postAction([this]() { disconnectCastDevice(); });
    };
    cb.toggleScreenDim = [this]() {
        postAction([this]() { cycleScreenMode(); });
    };
    cb.scanSyncPeers = [this]() {
        postAction([this]() { scanSyncPeers(); });
    };
    cb.startSyncFromPeer = [this](const std::string& ip, uint16_t port, SyncMode mode) {
        postAction([this, ip, port, mode]() { startSyncFromPeer(ip, port, mode); });
    };
    cb.cancelSync = [this]() {
        postAction([this]() { m_sync.cancelSync(); });
    };
    cb.setAlarmConfig = [this](const AlarmConfig& cfg) {
        postAction([this, cfg]() { applyAlarmConfig(cfg); });
    };
    cb.testAlarm = [this]() {
        postAction([this]() { triggerAlarmNow(false); });
    };
    cb.setWeatherConfig = [this](const WeatherConfig& cfg) {
        postAction([this, cfg]() { applyWeatherConfig(cfg, true); });
    };
    cb.refreshWeather = [this]() {
        postAction([this]() { m_weather.refreshNow(); });
    };
    cb.getWeatherStatus = [this]() {
        return m_weather.getStatus();
    };
    cb.beforeDeletePath = [this](const std::string& pathPrefix) {
        // Synchronously close the currently open MP3 if it is being deleted
        // (Switch FAT32/exFAT cannot unlink an open file handle!)
        AudioStatus st = m_audio.getStatus();
        if (!st.current_path.empty() && st.current_path.rfind(pathPrefix, 0) == 0) {
            m_audio.stop();
        }
    };
    cb.onLibraryChanged = [this]() {
        postAction([this]() {
            m_ui.invalidateCoverCache();
            m_state.playlists = m_library.getPlaylists();
            m_state.cards = m_library.getCards();
        });
    };

    m_server = std::make_unique<WebServer>(m_library, m_nfc, m_cast, m_sync, std::move(cb));
    m_server->start(8080);
    m_sync.startDiscoveryResponder(8080, &m_library);
    m_weather.start(settings.weather, [this](const WeatherConfig& resolved) {
        m_library.setWeatherConfig(resolved);
        postAction([this, resolved]() {
            if (m_state.weather_config.zip_code == resolved.zip_code) {
                m_state.weather_config = resolved;
            }
        });
    });

    // Load initial playlists into UI state
    m_state.playlists = m_library.getPlaylists();
    m_state.cards = m_library.getCards();

    if (!settings.last_playlist_id.empty() && m_library.getPlaylistById(settings.last_playlist_id)) {
        m_state.active_playlist_id = settings.last_playlist_id;
    } else if (!m_state.playlists.empty()) {
        m_state.active_playlist_id = m_state.playlists[0].id;
    }

    // Pre-load last track (paused) so resume info is visible immediately
    if (!m_state.active_playlist_id.empty()) {
        auto plOpt = m_library.getPlaylistById(m_state.active_playlist_id);
        if (plOpt && !plOpt->tracks.empty()) {
            int idx = std::clamp(plOpt->resume_track_index, 0, static_cast<int>(plOpt->tracks.size()) - 1);
            m_state.active_track_index = idx;
            m_audio.loadTrack(plOpt->tracks[idx].path, plOpt->resume_position_sec, false);
        }
    }

    showToast("YotoSwitch Ready — Tap an NTAG215 card or press [+/-] for Menu", 4000);
    return true;
}

void App::shutdown() {
    setScreenMode(ScreenMode::Normal);
    if (m_mediaPlaybackAwake) {
        appletSetMediaPlaybackState(false);
        m_mediaPlaybackAwake = false;
    }
    if (m_volumeDirty) {
        m_library.setVolume(m_audio.getVolume());
        m_volumeDirty = false;
    }
    saveCurrentResumeState();
    m_weather.shutdown();
    m_sync.shutdown();
    m_cast.disconnect();
    if (m_server) {
        m_server->stop();
        m_server.reset();
    }
    m_nfc.shutdown();
    m_audio.shutdown();
    m_ui.shutdown();
}

void App::saveCurrentResumeState() {
    if (m_state.active_playlist_id.empty() || m_state.active_track_index < 0) return;
    if (m_cast.isActive()) {
        CastStatus cst = m_cast.getStatus();
        if (cst.loaded || cst.position_sec > 0.0) {
            m_library.updateResumeState(m_state.active_playlist_id, m_state.active_track_index, cst.position_sec);
        }
        return;
    }
    AudioStatus st = m_audio.getStatus();
    if (!st.loaded) return;
    m_library.updateResumeState(m_state.active_playlist_id, m_state.active_track_index, st.position_sec);
}

void App::playPlaylist(const std::string& playlistId, bool useResume) {
    auto plOpt = m_library.getPlaylistById(playlistId);
    if (!plOpt) {
        showToast("Playlist not found!");
        return;
    }

    if (!m_state.active_playlist_id.empty() && m_state.active_playlist_id != playlistId) {
        saveCurrentResumeState();
    }

    m_state.active_playlist_id = plOpt->id;
    m_library.setLastPlaylistId(plOpt->id);

    if (plOpt->tracks.empty()) {
        m_audio.stop();
        m_state.active_track_index = -1;
        showToast("Playlist \"" + plOpt->name + "\" has no MP3s yet — upload via Web UI!");
        return;
    }

    int idx = useResume
        ? std::clamp(plOpt->resume_track_index, 0, static_cast<int>(plOpt->tracks.size()) - 1)
        : 0;
    double pos = useResume ? plOpt->resume_position_sec : 0.0;
    playTrack(plOpt->id, idx, pos);
}

void App::playTrack(const std::string& playlistId, int trackIndex, double startSec) {
    auto plOpt = m_library.getPlaylistById(playlistId);
    if (!plOpt || plOpt->tracks.empty()) return;

    int idx = std::clamp(trackIndex, 0, static_cast<int>(plOpt->tracks.size()) - 1);
    const auto& tr = plOpt->tracks[idx];

    m_state.active_playlist_id = plOpt->id;
    m_state.active_track_index = idx;
    m_library.setLastPlaylistId(plOpt->id);

    if (m_cast.isActive()) {
        m_audio.pause();
        loadCurrentTrackOnCast(startSec, true);
        m_library.updateResumeState(plOpt->id, idx, startSec);
        showToast("Casting: " + tr.title, 2600);
        return;
    }

    if (m_audio.loadTrack(tr.path, startSec, true)) {
        AudioStatus st = m_audio.getStatus();
        if (st.duration_sec > 0.0) {
            m_library.updateTrackDuration(plOpt->id, tr.filename, st.duration_sec);
        }
        m_library.updateResumeState(plOpt->id, idx, startSec);
        showToast("Playing: " + tr.title, 2400);
    } else {
        m_audio.playChime(ChimeType::Error);
        showToast("Failed to decode MP3: " + tr.filename, 3000);
    }
}

void App::nextTrack(bool fromAutoAdvance) {
    auto plOpt = m_library.getPlaylistById(m_state.active_playlist_id);
    if (!plOpt || plOpt->tracks.empty()) return;

    int count = static_cast<int>(plOpt->tracks.size());

    if (fromAutoAdvance && m_state.repeat_mode == RepeatMode::Single) {
        playTrack(plOpt->id, std::max(0, m_state.active_track_index), 0.0);
        return;
    }

    int nextIdx = m_state.active_track_index + 1;
    if (m_state.shuffle && count > 1) {
        do {
            nextIdx = std::rand() % count;
        } while (nextIdx == m_state.active_track_index);
    } else if (nextIdx >= count) {
        if (m_state.repeat_mode == RepeatMode::Playlist || !fromAutoAdvance) {
            nextIdx = 0;
        } else {
            // Reached end of playlist with Repeat Off
            if (m_cast.isActive()) m_cast.stopMedia();
            else m_audio.stop();
            m_library.updateResumeState(plOpt->id, 0, 0.0);
            showToast("Finished playlist: " + plOpt->name);
            return;
        }
    }

    playTrack(plOpt->id, nextIdx, 0.0);
}

void App::prevTrack() {
    auto plOpt = m_library.getPlaylistById(m_state.active_playlist_id);
    if (!plOpt || plOpt->tracks.empty()) return;

    if (m_cast.isActive()) {
        CastStatus cst = m_cast.getStatus();
        if (cst.loaded && cst.position_sec > 3.0) {
            m_cast.seekTo(0.0);
            showToast("Restarted track", 1500);
            return;
        }
    } else {
        AudioStatus st = m_audio.getStatus();
        if (st.loaded && st.position_sec > 3.0) {
            m_audio.seekTo(0.0);
            showToast("Restarted track", 1500);
            return;
        }
    }

    int count = static_cast<int>(plOpt->tracks.size());
    int prevIdx = m_state.active_track_index - 1;
    if (prevIdx < 0) prevIdx = count - 1;
    playTrack(plOpt->id, prevIdx, 0.0);
}

void App::adjustVolume(float delta) {
    if (m_cast.isActive()) {
        float cur = m_cast.getStatus().volume;
        m_cast.setVolume(std::clamp(cur + delta, 0.0f, 1.0f));
        return;
    }
    float newVol = std::clamp(m_audio.getVolume() + delta, 0.0f, 1.0f);
    m_audio.setVolume(newVol);
    m_volumeDirty = true;
    m_lastVolSaveTick = SDL_GetTicks();
}

void App::cycleRepeatMode() {
    int next = (static_cast<int>(m_state.repeat_mode) + 1) % 3;
    m_state.repeat_mode = static_cast<RepeatMode>(next);
    m_library.setRepeatMode(m_state.repeat_mode);
    const char* names[] = {"Repeat: Off", "Repeat: Playlist", "Repeat: Single Track"};
    showToast(names[next], 2000);
}

void App::toggleShuffle() {
    m_state.shuffle = !m_state.shuffle;
    m_library.setShuffle(m_state.shuffle);
    showToast(m_state.shuffle ? "Shuffle: On" : "Shuffle: Off", 2000);
}

void App::startPairing(const std::string& playlistId, const std::string& label) {
    auto plOpt = m_library.getPlaylistById(playlistId);
    if (!plOpt) {
        showToast("Create or select a playlist first!");
        return;
    }
    m_state.pairing_active = true;
    m_state.pairing_playlist_id = plOpt->id;
    m_state.pairing_playlist_name = plOpt->name;
    m_state.pairing_label = label;
    m_state.modal = UiModal::PairNfc;
}

void App::cancelPairing() {
    m_state.pairing_active = false;
    m_state.pairing_playlist_id.clear();
    m_state.pairing_playlist_name.clear();
    m_state.pairing_label.clear();
    if (m_state.modal == UiModal::PairNfc) {
        m_state.modal = UiModal::None;
    }
}

void App::renamePlaylistWithKeyboard(const std::string& playlistId) {
    auto plOpt = m_library.getPlaylistById(playlistId);
    if (!plOpt) return;

    SwkbdConfig kbd;
    if (R_FAILED(swkbdCreate(&kbd, 0))) {
        showToast("On-screen keyboard unavailable — rename via Web UI!");
        return;
    }

    swkbdConfigMakePresetDefault(&kbd);
    swkbdConfigSetHeaderText(&kbd, "Rename Playlist");
    swkbdConfigSetInitialText(&kbd, plOpt->name.c_str());
    swkbdConfigSetStringLenMax(&kbd, 48);

    char outName[128] = {};
    Result rc = swkbdShow(&kbd, outName, sizeof(outName));
    swkbdClose(&kbd);

    if (R_SUCCEEDED(rc) && outName[0] != '\0') {
        if (m_library.updatePlaylist(plOpt->id, outName, "", "")) {
            m_state.playlists = m_library.getPlaylists();
            showToast(std::string("Renamed playlist to \"") + outName + "\"", 2600);
        }
    }
}

std::string App::buildTrackStreamUrl(const std::string& playlistId, const std::string& filename) const {
    if (!m_server) return "";
    std::string ip = m_server->getIpAddress();
    if (ip.empty() || ip == "0.0.0.0") return "";
    return "http://" + ip + ":" + std::to_string(m_server->getPort()) +
           "/api/playlists/" + urlEncodeSegment(playlistId) +
           "/tracks/" + urlEncodeSegment(filename);
}

void App::scanCastDevices() {
    std::vector<CastDevice> saved;
    for (const auto& sd : m_library.getSavedCastDevices()) {
        CastDevice d;
        d.id = sd.ip + ":" + std::to_string(sd.port);
        d.name = sd.name;
        d.model = "Saved Speaker";
        d.ip = sd.ip;
        d.port = sd.port;
        d.saved = true;
        saved.push_back(std::move(d));
    }
    m_cast.startScan(saved);
}

void App::loadCurrentTrackOnCast(double startSec, bool autoplay) {
    if (m_state.active_playlist_id.empty() || m_state.active_track_index < 0) return;
    auto plOpt = m_library.getPlaylistById(m_state.active_playlist_id);
    if (!plOpt || m_state.active_track_index >= static_cast<int>(plOpt->tracks.size())) return;

    const auto& tr = plOpt->tracks[m_state.active_track_index];
    std::string streamUrl = buildTrackStreamUrl(plOpt->id, tr.filename);
    if (streamUrl.empty()) {
        showToast("Switch Wi-Fi IP unavailable — cannot cast!");
        return;
    }

    CastMediaRequest req;
    req.url = streamUrl;
    req.title = tr.title;
    req.artist = tr.artist.empty() ? plOpt->name : tr.artist;
    req.album = plOpt->name;
    req.start_sec = std::max(0.0, startSec);
    req.autoplay = autoplay;
    if (!plOpt->cover_file.empty() && m_server) {
        req.cover_url = "http://" + m_server->getIpAddress() + ":" +
                        std::to_string(m_server->getPort()) +
                        "/api/playlists/" + urlEncodeSegment(plOpt->id) + "/cover";
    }
    m_cast.loadMedia(req);
}

void App::connectCastDevice(const CastDevice& dev) {
    std::string ip = m_server ? m_server->getIpAddress() : "";
    if (ip.empty() || ip == "0.0.0.0") {
        showToast("Connect Switch to Wi-Fi before casting!");
        return;
    }

    // Capture current playback position before pausing local speakers
    double resumePos = 0.0;
    bool wasLoaded = false;
    if (m_cast.isActive()) {
        CastStatus prev = m_cast.getStatus();
        resumePos = prev.position_sec;
        wasLoaded = prev.loaded;
    } else {
        AudioStatus prev = m_audio.getStatus();
        resumePos = prev.position_sec;
        wasLoaded = prev.loaded;
        m_audio.pause();
    }

    if (m_cast.connect(dev)) {
        showToast("Casting to " + (dev.name.empty() ? dev.ip : dev.name) + "...", 3000);
        if (wasLoaded && !m_state.active_playlist_id.empty() && m_state.active_track_index >= 0) {
            loadCurrentTrackOnCast(resumePos, true);
        }
    }
}

void App::disconnectCastDevice() {
    if (!m_cast.isActive()) return;
    CastStatus prev = m_cast.getStatus();
    double resumePos = prev.position_sec;
    bool wasPlaying = prev.playing || prev.buffering;

    m_cast.disconnect();
    showToast("Switched back to Switch Speakers", 2600);

    if (!m_state.active_playlist_id.empty() && m_state.active_track_index >= 0) {
        auto plOpt = m_library.getPlaylistById(m_state.active_playlist_id);
        if (plOpt && m_state.active_track_index < static_cast<int>(plOpt->tracks.size())) {
            m_audio.loadTrack(plOpt->tracks[m_state.active_track_index].path, resumePos, wasPlaying);
        }
    }
}

void App::setScreenMode(ScreenMode mode) {
    m_state.screen_mode = mode;
}

void App::cycleScreenMode() {
    if (m_state.screen_mode == ScreenMode::Normal) {
        setScreenMode(ScreenMode::Clock);
    } else if (m_state.screen_mode == ScreenMode::Clock) {
        setScreenMode(ScreenMode::Dimmed);
    } else {
        setScreenMode(ScreenMode::Normal);
    }
}

void App::scanSyncPeers() {
    std::string selfIp = m_server ? m_server->getIpAddress() : "";
    std::string savedIp = m_library.getSettings().last_sync_ip;
    m_sync.startPeerScan(selfIp, savedIp);
}

void App::startSyncFromPeer(const std::string& ip, uint16_t port, SyncMode mode) {
    auto beforeDel = [this](const std::string& pathPrefix) {
        AudioStatus st = m_audio.getStatus();
        if (!st.current_path.empty() && st.current_path.rfind(pathPrefix, 0) == 0) {
            m_audio.stop();
        }
    };
    auto onDone = [this]() {
        postAction([this]() {
            m_ui.invalidateCoverCache();
            m_state.playlists = m_library.getPlaylists();
            m_state.cards = m_library.getCards();
            SyncProgress sp = m_sync.getProgress();
            if (sp.succeeded) {
                m_audio.playChime(ChimeType::CardPaired);
                showToast(sp.status_message, 4500);
            }
        });
    };
    if (m_sync.startSync(ip, port, mode, m_library, std::move(beforeDel), std::move(onDone))) {
        showToast("Syncing from " + ip + "...", 2400);
    } else {
        showToast("A sync is already in progress!");
    }
}

void App::enterSyncIpWithKeyboard() {
    SwkbdConfig kbd;
    if (R_FAILED(swkbdCreate(&kbd, 0))) {
        showToast("Keyboard unavailable — enter IP via Web Manager Sync tab!");
        return;
    }
    swkbdConfigMakePresetDefault(&kbd);
    swkbdConfigSetHeaderText(&kbd, "Enter Source Switch IP (e.g. 192.168.1.42)");
    std::string initIp = m_library.getSettings().last_sync_ip;
    if (!initIp.empty()) swkbdConfigSetInitialText(&kbd, initIp.c_str());
    swkbdConfigSetStringLenMax(&kbd, 32);

    char outIp[64] = {};
    Result rc = swkbdShow(&kbd, outIp, sizeof(outIp));
    swkbdClose(&kbd);

    if (R_SUCCEEDED(rc) && outIp[0] != '\0') {
        startSyncFromPeer(outIp, 8080, m_state.sync_selected_mode);
    }
}

void App::activateMainMenuItem(int index) {
    switch (index) {
        case 0: // Playlists & Tracks
            m_state.playlists = m_library.getPlaylists();
            m_state.browser_playlist_cursor = 0;
            for (size_t i = 0; i < m_state.playlists.size(); ++i) {
                if (m_state.playlists[i].id == m_state.active_playlist_id) {
                    m_state.browser_playlist_cursor = static_cast<int>(i);
                    break;
                }
            }
            m_state.browser_focus_tracks = false;
            m_state.modal = UiModal::Playlists;
            break;
        case 1: // Cast to Google Home
            scanCastDevices();
            m_state.cast_cursor = 0;
            m_state.modal = UiModal::CastDevices;
            break;
        case 2: // Repeat Mode (stay in menu so user sees updated badge)
            cycleRepeatMode();
            break;
        case 3: // Shuffle Playback (stay in menu)
            toggleShuffle();
            break;
        case 4: // Pair NFC Card
            if (!m_state.active_playlist_id.empty()) {
                startPairing(m_state.active_playlist_id);
            } else if (!m_state.playlists.empty()) {
                startPairing(m_state.playlists[0].id);
            } else {
                m_state.modal = UiModal::None;
                showToast("Create a playlist first via the Web Manager!");
            }
            break;
        case 5: // Sync From Another Switch
            scanSyncPeers();
            m_state.sync_cursor = 0;
            m_state.modal = UiModal::SyncSwitch;
            break;
        case 6: // Web Upload & QR Code
            m_state.modal = UiModal::ServerQr;
            break;
        case 7: // Standby Clock / Dim Mode
            m_state.modal = UiModal::None;
            setScreenMode(ScreenMode::Clock);
            break;
        case 8: // Alarm Clock
            m_state.playlists = m_library.getPlaylists();
            m_state.alarm_cursor = 0;
            m_state.modal = UiModal::AlarmSettings;
            break;
        case 9: // Weather & Zip Code
            m_state.weather_cursor = 0;
            m_state.modal = UiModal::WeatherSettings;
            break;
        case 10: // Customize Joy-Con Controls
            m_state.control_settings_cursor = 0;
            m_state.modal = UiModal::ControlSettings;
            break;
        case 11: // Exit YotoSwitch
            m_shouldExit = true;
            break;
        default:
            break;
    }
}

void App::applyAlarmConfig(const AlarmConfig& cfg) {
    m_state.alarm = cfg;
    m_state.alarm.hour24 = std::clamp(m_state.alarm.hour24, 0, 23);
    m_state.alarm.minute = std::clamp(m_state.alarm.minute, 0, 59);
    m_state.alarm.days_mask &= 0x7F;
    m_state.alarm.volume = std::clamp(m_state.alarm.volume, 0.10f, 1.0f);
    m_library.setAlarmConfig(m_state.alarm);
}

void App::adjustAlarmSetting(int rowIndex, int delta) {
    if (delta == 0) return;
    switch (rowIndex) {
        case 0: // Enabled toggle
            m_state.alarm.enabled = !m_state.alarm.enabled;
            break;
        case 1: // Hour (0..23)
            m_state.alarm.hour24 = (m_state.alarm.hour24 + delta + 24) % 24;
            break;
        case 2: // Minute (0..59)
            m_state.alarm.minute = (m_state.alarm.minute + delta + 60) % 60;
            break;
        case 3: { // Repeat schedule presets: Once -> Every Day -> Weekdays -> Weekends -> Once
            if (!m_state.alarm.repeat) {
                m_state.alarm.repeat = true;
                m_state.alarm.days_mask = (delta > 0) ? 0x7F : 0x41;
            } else if (m_state.alarm.days_mask == 0x7F) {
                if (delta > 0) {
                    m_state.alarm.days_mask = 0x3E; // Weekdays
                } else {
                    m_state.alarm.repeat = false;   // Once
                }
            } else if (m_state.alarm.days_mask == 0x3E) {
                m_state.alarm.days_mask = (delta > 0) ? 0x41 : 0x7F;
            } else if (m_state.alarm.days_mask == 0x41) {
                if (delta > 0) {
                    m_state.alarm.repeat = false;   // Once
                } else {
                    m_state.alarm.days_mask = 0x3E; // Weekdays
                }
            } else {
                // Custom mask -> jump to Every Day or Once
                if (delta > 0) {
                    m_state.alarm.days_mask = 0x7F;
                } else {
                    m_state.alarm.repeat = false;
                }
            }
            break;
        }
        case 4: // Individual day toggle via active cursor
            toggleAlarmDay(m_state.alarm_day_cursor);
            return;
        case 5: { // Wake-up playlist
            m_state.playlists = m_library.getPlaylists();
            int n = static_cast<int>(m_state.playlists.size());
            if (n > 0) {
                int cur = -1;
                for (int i = 0; i < n; ++i) {
                    if (m_state.playlists[i].id == m_state.alarm.playlist_id) {
                        cur = i;
                        break;
                    }
                }
                int totalChoices = n + 1; // index 0 = "(Current / First)", 1..n = playlists
                int choiceIdx = (cur + 1 + delta + totalChoices) % totalChoices;
                m_state.alarm.playlist_id = (choiceIdx == 0) ? "" : m_state.playlists[choiceIdx - 1].id;
            }
            break;
        }
        case 6: // Alarm volume (10% .. 100% in 5% steps)
            m_state.alarm.volume = std::clamp(
                std::round((m_state.alarm.volume + delta * 0.05f) * 20.0f) / 20.0f,
                0.10f, 1.0f);
            break;
        case 7: // Test Alarm Now
            triggerAlarmNow(false);
            return;
        default:
            return;
    }
    m_library.setAlarmConfig(m_state.alarm);
}

void App::toggleAlarmDay(int dayIndex) {
    if (dayIndex < 0 || dayIndex > 6) return;
    if (!m_state.alarm.repeat) {
        m_state.alarm.repeat = true;
        m_state.alarm.days_mask = static_cast<uint8_t>(1u << dayIndex);
    } else {
        m_state.alarm.days_mask ^= static_cast<uint8_t>(1u << dayIndex);
        if (m_state.alarm.days_mask == 0) {
            m_state.alarm.repeat = false;
        }
    }
    m_library.setAlarmConfig(m_state.alarm);
}

void App::triggerAlarmNow(bool fromSchedule) {
    m_state.playlists = m_library.getPlaylists();
    std::string targetId = m_state.alarm.playlist_id;
    if (targetId.empty() || !m_library.getPlaylistById(targetId)) {
        targetId = m_state.active_playlist_id;
    }
    if (targetId.empty() || !m_library.getPlaylistById(targetId)) {
        for (const auto& pl : m_state.playlists) {
            if (!pl.tracks.empty()) {
                targetId = pl.id;
                break;
            }
        }
        if (targetId.empty() && !m_state.playlists.empty()) {
            targetId = m_state.playlists[0].id;
        }
    }

    float vol = std::clamp(m_state.alarm.volume, 0.10f, 1.0f);
    if (m_cast.isActive()) {
        m_cast.setVolume(vol);
    } else {
        m_audio.setVolume(vol);
        m_library.setVolume(vol);
    }

    setScreenMode(ScreenMode::Normal);
    m_state.modal = UiModal::None;
    m_audio.playChime(ChimeType::CardPaired);

    if (!targetId.empty()) {
        playPlaylist(targetId, false);
        auto plOpt = m_library.getPlaylistById(targetId);
        std::string title = plOpt ? plOpt->name : targetId;
        showToast("Alarm! Playing \"" + title + "\" at " +
                  std::to_string(static_cast<int>(std::round(vol * 100.0f))) + "%", 5000);
    } else {
        showToast("Alarm triggered! Add MP3s to a playlist to wake up to music.", 4500);
    }

    if (fromSchedule && !m_state.alarm.repeat) {
        m_state.alarm.enabled = false;
        m_library.setAlarmConfig(m_state.alarm);
    }
}

void App::checkAlarmTrigger() {
    if (!m_state.alarm.enabled) return;
    uint32_t nowTicks = SDL_GetTicks();
    if (nowTicks - m_lastAlarmCheckTick < 1000) return;
    m_lastAlarmCheckTick = nowTicks;

    time_t now = time(nullptr);
    struct tm lt {};
    localtime_r(&now, &lt);

    if (shouldAlarmTrigger(m_state.alarm, lt.tm_wday, lt.tm_hour, lt.tm_min)) {
        int64_t key = static_cast<int64_t>(lt.tm_year) * 10000000LL +
                      static_cast<int64_t>(lt.tm_yday) * 10000LL +
                      static_cast<int64_t>(lt.tm_hour) * 60LL +
                      static_cast<int64_t>(lt.tm_min);
        if (key != m_lastAlarmTriggerKey) {
            m_lastAlarmTriggerKey = key;
            triggerAlarmNow(true);
        }
    }
}

void App::applyWeatherConfig(const WeatherConfig& cfg, bool forceRefresh) {
    bool zipChanged = (cfg.zip_code != m_state.weather_config.zip_code);
    m_state.weather_config = cfg;
    if (zipChanged) {
        m_state.weather_config.has_coords = false;
        m_state.weather_config.location_name.clear();
    }
    m_library.setWeatherConfig(m_state.weather_config);
    m_weather.updateConfig(m_state.weather_config, forceRefresh);
}

void App::enterWeatherZipWithKeyboard() {
    SwkbdConfig kbd;
    if (R_FAILED(swkbdCreate(&kbd, 0))) {
        showToast("Keyboard unavailable — set Zip Code in Web Manager!");
        return;
    }
    swkbdConfigMakePresetDefault(&kbd);
    swkbdConfigSetHeaderText(&kbd, "Enter Zip Code or City (e.g. 90210 or Seattle)");
    if (!m_state.weather_config.zip_code.empty()) {
        swkbdConfigSetInitialText(&kbd, m_state.weather_config.zip_code.c_str());
    }
    swkbdConfigSetStringLenMax(&kbd, 40);

    char outZip[64] = {};
    Result rc = swkbdShow(&kbd, outZip, sizeof(outZip));
    swkbdClose(&kbd);

    if (R_SUCCEEDED(rc)) {
        WeatherConfig next = m_state.weather_config;
        next.zip_code = outZip;
        applyWeatherConfig(next, true);
        if (!next.zip_code.empty()) {
            showToast("Fetching weather for " + next.zip_code + "...", 2600);
        } else {
            showToast("Cleared weather location", 2000);
        }
    }
}

void App::activateWeatherRow(int rowIndex) {
    switch (rowIndex) {
        case 0: // Zip Code / City
            enterWeatherZipWithKeyboard();
            break;
        case 1: { // Toggle °F / °C
            WeatherConfig next = m_state.weather_config;
            next.use_celsius = !next.use_celsius;
            applyWeatherConfig(next, true);
            showToast(next.use_celsius ? "Weather units: Celsius (°C)" : "Weather units: Fahrenheit (°F)", 2000);
            break;
        }
        case 2: // Refresh now
            if (m_state.weather_config.zip_code.empty()) {
                enterWeatherZipWithKeyboard();
            } else {
                m_weather.refreshNow();
                showToast("Refreshing weather from Open-Meteo...", 2200);
            }
            break;
        case 3: { // Clear zip
            WeatherConfig empty;
            empty.use_celsius = m_state.weather_config.use_celsius;
            applyWeatherConfig(empty, false);
            showToast("Weather cleared from Standby Clock", 2200);
            break;
        }
        default:
            break;
    }
}

void App::cycleControlSetting(int rowIndex, int delta) {
    auto stepAction = [&](ControlAction& act) {
        int n = static_cast<int>(ControlAction::Count);
        int cur = static_cast<int>(act);
        act = static_cast<ControlAction>((cur + delta + n) % n);
    };

    switch (rowIndex) {
        case 0: stepAction(m_state.controls.triggers);   break;
        case 1: stepAction(m_state.controls.stickClick); break;
        case 2: stepAction(m_state.controls.faceUp);     break;
        case 3: stepAction(m_state.controls.faceDown);   break;
        case 4: stepAction(m_state.controls.faceRight);  break;
        case 5: stepAction(m_state.controls.faceLeft);   break;
        case 6: stepAction(m_state.controls.railSL);     break;
        case 7: stepAction(m_state.controls.railSR);     break;
        case 8: {
            int n = static_cast<int>(StickPlaybackMode::Count);
            int cur = static_cast<int>(m_state.controls.stickTilt);
            m_state.controls.stickTilt = static_cast<StickPlaybackMode>((cur + delta + n) % n);
            break;
        }
        case 9:
            m_state.controls = ControlConfig{};
            showToast("Controls reset to kid-friendly defaults", 2400);
            break;
        default:
            return;
    }
    m_library.setControlConfig(m_state.controls);
}

void App::executeControlAction(ControlAction action) {
    switch (action) {
        case ControlAction::PlayPause:
            if (m_cast.isActive()) {
                if (!m_cast.getStatus().loaded && !m_state.active_playlist_id.empty()) {
                    playPlaylist(m_state.active_playlist_id, true);
                } else {
                    m_cast.togglePlayPause();
                    saveCurrentResumeState();
                }
            } else if (!m_audio.getStatus().loaded && !m_state.active_playlist_id.empty()) {
                playPlaylist(m_state.active_playlist_id, true);
            } else {
                m_audio.togglePlayPause();
                if (!m_audio.getStatus().playing) saveCurrentResumeState();
            }
            break;
        case ControlAction::NextTrack:
            nextTrack(false);
            break;
        case ControlAction::PrevTrack:
            prevTrack();
            break;
        case ControlAction::VolumeUp:
            adjustVolume(0.05f);
            break;
        case ControlAction::VolumeDown:
            adjustVolume(-0.05f);
            break;
        case ControlAction::FastForward:
            if (m_cast.isActive()) m_cast.seekRelative(15.0);
            else m_audio.seekRelative(15.0);
            showToast("Fast Forward +15s", 1200);
            break;
        case ControlAction::Rewind:
            if (m_cast.isActive()) m_cast.seekRelative(-15.0);
            else m_audio.seekRelative(-15.0);
            showToast("Rewind -15s", 1200);
            break;
        case ControlAction::DimScreen:
            cycleScreenMode();
            break;
        case ControlAction::ToggleRepeat:
            cycleRepeatMode();
            break;
        case ControlAction::ToggleShuffle:
            toggleShuffle();
            break;
        case ControlAction::OpenPlaylists:
            activateMainMenuItem(0);
            break;
        case ControlAction::OpenCast:
            activateMainMenuItem(1);
            break;
        case ControlAction::OpenPairNfc:
            activateMainMenuItem(4);
            break;
        case ControlAction::OpenServerQr:
            activateMainMenuItem(6);
            break;
        case ControlAction::None:
        default:
            break;
    }
}

void App::processPendingActions() {
    std::deque<std::function<void()>> local;
    {
        std::lock_guard<std::mutex> lock(m_actionMutex);
        local.swap(m_pendingActions);
    }
    for (auto& fn : local) {
        if (fn) fn();
    }
}

void App::processNfcEvents() {
    NfcTapEvent ev;
    while (m_nfc.pollTapEvent(ev)) {
        if (m_state.pairing_active && m_state.screen_mode != ScreenMode::Normal) {
            setScreenMode(ScreenMode::Normal);
        } else if (m_state.screen_mode == ScreenMode::Dimmed) {
            setScreenMode(ScreenMode::Clock);
        }
        // Case 1: Pairing mode active -> assign this NTAG215 card to target playlist!
        if (m_state.pairing_active && !m_state.pairing_playlist_id.empty()) {
            bool ok = m_library.bindCard(ev.uid, m_state.pairing_playlist_id, m_state.pairing_label);
            if (ok) {
                m_audio.playChime(ChimeType::CardPaired);
                showToast("Card (" + ev.uid + ") paired to \"" + m_state.pairing_playlist_name + "\"!", 3800);
                m_state.cards = m_library.getCards();
                cancelPairing();
            } else {
                m_audio.playChime(ChimeType::Error);
                showToast("Failed to bind NFC card.");
            }
            continue;
        }

        // Case 2: Normal Tap-to-Play mode -> resolve card UID or optional NDEF text
        std::string targetPlaylistId;
        std::string cardLabel;

        auto mapping = m_library.findCardByUid(ev.uid);
        if (mapping) {
            targetPlaylistId = mapping->playlist_id;
            cardLabel = mapping->label;
        } else if (!ev.ndef_text.empty()) {
            // Support optional NDEF text record written to NTAG215 ("yoto:<playlist_id>" or "<playlist_id>")
            std::string candidate = ev.ndef_text;
            if (candidate.rfind("yoto:", 0) == 0) {
                candidate = candidate.substr(5);
            }
            if (m_library.getPlaylistById(candidate)) {
                targetPlaylistId = candidate;
            }
        }

        if (!targetPlaylistId.empty()) {
            m_audio.playChime(ChimeType::CardTap);
            if (m_state.modal != UiModal::None) {
                m_state.modal = UiModal::None;
            }
            if (targetPlaylistId == m_state.active_playlist_id &&
                (m_cast.isActive() ? m_cast.getStatus().loaded : m_audio.getStatus().loaded)) {
                if (m_cast.isActive()) {
                    m_cast.togglePlayPause();
                    showToast("Toggled Cast playback", 2200);
                    saveCurrentResumeState();
                } else {
                    m_audio.togglePlayPause();
                    AudioStatus st = m_audio.getStatus();
                    showToast(st.playing ? "Resumed card playback" : "Paused card playback", 2200);
                    if (!st.playing) saveCurrentResumeState();
                }
            } else {
                playPlaylist(targetPlaylistId, true);
            }
        } else {
            m_audio.playChime(ChimeType::CardTap);
            showToast("New NFC Card (" + ev.uid + ") — Open [+/-] Menu to link to playlist!", 4500);
        }
    }
}

void App::processInput(PadState& pad) {
    padUpdate(&pad);
    u64 kDown = padGetButtonsDown(&pad);
    u64 kHeld = padGetButtons(&pad);
    u64 kUp   = padGetButtonsUp(&pad);
    uint32_t now = SDL_GetTicks();

    // Physical symmetrical Joy-Con button groups
    constexpr u64 kMaskTriggers   = HidNpadButton_L | HidNpadButton_ZL | HidNpadButton_R | HidNpadButton_ZR;
    constexpr u64 kMaskStickClick = HidNpadButton_StickL | HidNpadButton_StickR;
    constexpr u64 kMaskFaceUp     = HidNpadButton_Up | HidNpadButton_X;
    constexpr u64 kMaskFaceDown   = HidNpadButton_Down | HidNpadButton_B;
    constexpr u64 kMaskFaceRight  = HidNpadButton_Right | HidNpadButton_A;
    constexpr u64 kMaskFaceLeft   = HidNpadButton_Left | HidNpadButton_Y;
    constexpr u64 kMaskRailSL     = HidNpadButton_AnySL;
    constexpr u64 kMaskRailSR     = HidNpadButton_AnySR;
    constexpr u64 kBtnMenu        = HidNpadButton_Plus | HidNpadButton_Minus;

    // Menu navigation masks (fixed so users can never lock themselves out of menus!)
    constexpr u64 kMenuConfirm    = HidNpadButton_A | HidNpadButton_Right | kMaskTriggers | kMaskStickClick;
    constexpr u64 kMenuBack       = HidNpadButton_B | HidNpadButton_Down;
    constexpr u64 kMenuSecondary  = HidNpadButton_Y | HidNpadButton_Left;
    constexpr u64 kMenuTertiary   = HidNpadButton_X | HidNpadButton_Up;

    // Dominant-axis analog stick reader for crisp menu navigation (zero diagonal misfires!)
    // Returns: 0=None, 1=Up, 2=Down, 3=Left, 4=Right
    auto readDominantStickDir = [&]() -> int {
        HidAnalogStickState s0 = padGetStickPos(&pad, 0);
        HidAnalogStickState s1 = padGetStickPos(&pad, 1);
        int m0 = std::max(std::abs(s0.x), std::abs(s0.y));
        int m1 = std::max(std::abs(s1.x), std::abs(s1.y));
        HidAnalogStickState s = (m0 >= m1) ? s0 : s1;
        int ax = std::abs(s.x);
        int ay = std::abs(s.y);
        constexpr int kDeadzone = 22000; // ~67% tilt
        if (ax < kDeadzone && ay < kDeadzone) return 0;
        if (ay > ax * 3 / 2) return (s.y > 0) ? 1 : 2;
        if (ax > ay * 3 / 2) return (s.x > 0) ? 4 : 3;
        return 0; // Diagonal deadzone
    };

    int stickDir = readDominantStickDir();
    bool stickJustPressed = (stickDir != 0 && stickDir != m_prevStickDir);
    bool stickUpFire    = (stickDir == 1) && (stickJustPressed || (now - m_lastNavRepeatTick >= 180));
    bool stickDownFire  = (stickDir == 2) && (stickJustPressed || (now - m_lastNavRepeatTick >= 180));
    bool stickLeftFire  = (stickDir == 3) && stickJustPressed;
    bool stickRightFire = (stickDir == 4) && stickJustPressed;
    bool stickLeftRep   = (stickDir == 3) && (stickJustPressed || (now - m_lastHorizRepeatTick >= 150));
    bool stickRightRep  = (stickDir == 4) && (stickJustPressed || (now - m_lastHorizRepeatTick >= 150));
    if (stickUpFire || stickDownFire) {
        m_lastNavRepeatTick = now;
    }
    if (stickLeftRep || stickRightRep) {
        m_lastHorizRepeatTick = now;
    }
    m_prevStickDir = stickDir;

    // Standby Clock (1st click) -> Night Dim (2nd click) -> Normal (3rd click or any other button)
    if (m_state.screen_mode != ScreenMode::Normal) {
        u64 dimMask = 0;
        if (m_state.controls.triggers   == ControlAction::DimScreen) dimMask |= kMaskTriggers;
        if (m_state.controls.stickClick == ControlAction::DimScreen) dimMask |= kMaskStickClick;
        if (m_state.controls.faceUp     == ControlAction::DimScreen) dimMask |= kMaskFaceUp;
        if (m_state.controls.faceDown   == ControlAction::DimScreen) dimMask |= kMaskFaceDown;
        if (m_state.controls.faceRight  == ControlAction::DimScreen) dimMask |= kMaskFaceRight;
        if (m_state.controls.faceLeft   == ControlAction::DimScreen) dimMask |= kMaskFaceLeft;
        if (m_state.controls.railSL     == ControlAction::DimScreen) dimMask |= kMaskRailSL;
        if (m_state.controls.railSR     == ControlAction::DimScreen) dimMask |= kMaskRailSR;
        if (dimMask == 0) dimMask = kMaskStickClick;

        if (kDown & dimMask) {
            cycleScreenMode();
        } else if (kDown != 0) {
            setScreenMode(ScreenMode::Normal);
        }
        return;
    }

    // Unified +/- Grouped Main Menu (Left col: 0..6, Right col: 7..11)
    if (m_state.modal == UiModal::MainMenu) {
        if (kDown & (kMenuBack | kBtnMenu)) {
            m_state.modal = UiModal::None;
            return;
        }
        int& cur = m_state.main_menu_cursor;
        if (stickUpFire) {
            if (cur <= 6) cur = (cur == 0) ? 6 : (cur - 1);
            else          cur = (cur == 7) ? 11 : (cur - 1);
        } else if (stickDownFire) {
            if (cur <= 6) cur = (cur == 6) ? 0 : (cur + 1);
            else          cur = (cur == 11) ? 7 : (cur + 1);
        } else if (stickRightFire && cur <= 6) {
            static const int kLeftToRight[7] = {7, 8, 9, 9, 10, 11, 11};
            cur = kLeftToRight[cur];
        } else if (stickLeftFire && cur >= 7) {
            static const int kRightToLeft[5] = {0, 1, 2, 4, 5};
            cur = kRightToLeft[cur - 7];
        } else if (kDown & kMenuConfirm) {
            activateMainMenuItem(cur);
        }
        return;
    }

    // Wake-Up Alarm Clock Modal
    if (m_state.modal == UiModal::AlarmSettings) {
        constexpr int kAlarmRowCount = 8;
        if (kDown & (kMenuBack | kBtnMenu)) {
            m_state.modal = UiModal::MainMenu;
            return;
        }
        if (stickUpFire) {
            m_state.alarm_cursor = (m_state.alarm_cursor - 1 + kAlarmRowCount) % kAlarmRowCount;
        } else if (stickDownFire) {
            m_state.alarm_cursor = (m_state.alarm_cursor + 1) % kAlarmRowCount;
        } else if (m_state.alarm_cursor == 4) {
            if (stickLeftFire) {
                m_state.alarm_day_cursor = (m_state.alarm_day_cursor - 1 + 7) % 7;
            } else if (stickRightFire) {
                m_state.alarm_day_cursor = (m_state.alarm_day_cursor + 1) % 7;
            } else if (kDown & kMenuConfirm) {
                toggleAlarmDay(m_state.alarm_day_cursor);
            }
        } else if (m_state.alarm_cursor == 2) {
            if (kDown & kMaskRailSL) adjustAlarmSetting(2, -5);
            else if (kDown & kMaskRailSR) adjustAlarmSetting(2, 5);
            else if (stickLeftRep) adjustAlarmSetting(2, -1);
            else if (stickRightRep || (kDown & kMenuConfirm)) adjustAlarmSetting(2, 1);
        } else if (m_state.alarm_cursor == 1 || m_state.alarm_cursor == 6) {
            if (stickLeftRep) adjustAlarmSetting(m_state.alarm_cursor, -1);
            else if (stickRightRep || (kDown & kMenuConfirm)) adjustAlarmSetting(m_state.alarm_cursor, 1);
        } else {
            if (stickLeftFire) adjustAlarmSetting(m_state.alarm_cursor, -1);
            else if (stickRightFire || (kDown & kMenuConfirm)) adjustAlarmSetting(m_state.alarm_cursor, 1);
        }
        return;
    }

    // Weather & Zip Code Modal
    if (m_state.modal == UiModal::WeatherSettings) {
        constexpr int kWeatherRowCount = 4;
        if (kDown & (kMenuBack | kBtnMenu)) {
            m_state.modal = UiModal::MainMenu;
            return;
        }
        if (stickUpFire) {
            m_state.weather_cursor = (m_state.weather_cursor - 1 + kWeatherRowCount) % kWeatherRowCount;
        } else if (stickDownFire) {
            m_state.weather_cursor = (m_state.weather_cursor + 1) % kWeatherRowCount;
        } else if ((stickLeftFire || stickRightFire) && m_state.weather_cursor == 1) {
            activateWeatherRow(1);
        } else if (kDown & kMenuConfirm) {
            activateWeatherRow(m_state.weather_cursor);
        }
        return;
    }

    // Switch-to-Switch Wi-Fi Sync Modal
    if (m_state.modal == UiModal::SyncSwitch) {
        int peerCount = static_cast<int>(m_state.sync_peers.size());
        if (kDown & kMenuBack) {
            m_state.modal = UiModal::MainMenu;
            return;
        }
        if (stickUpFire && peerCount > 0) {
            m_state.sync_cursor = (m_state.sync_cursor - 1 + peerCount) % peerCount;
        } else if (stickDownFire && peerCount > 0) {
            m_state.sync_cursor = (m_state.sync_cursor + 1) % peerCount;
        } else if (kDown & kMenuTertiary) {
            m_state.sync_selected_mode = (m_state.sync_selected_mode == SyncMode::Merge)
                ? SyncMode::Mirror : SyncMode::Merge;
        } else if (kDown & kMenuSecondary) {
            scanSyncPeers();
            showToast("Scanning Wi-Fi for other YotoSwitches...", 2000);
        } else if (kDown & kBtnMenu) {
            enterSyncIpWithKeyboard();
        } else if ((kDown & kMenuConfirm) && peerCount > 0) {
            int idx = std::clamp(m_state.sync_cursor, 0, peerCount - 1);
            startSyncFromPeer(m_state.sync_peers[idx].ip, m_state.sync_peers[idx].port, m_state.sync_selected_mode);
        }
        return;
    }

    // Customize Joy-Con Controls Modal
    if (m_state.modal == UiModal::ControlSettings) {
        constexpr int kCtrlRowCount = 10;
        if (kDown & (kMenuBack | kBtnMenu)) {
            m_state.modal = UiModal::MainMenu;
            return;
        }
        if (stickUpFire) {
            m_state.control_settings_cursor = (m_state.control_settings_cursor - 1 + kCtrlRowCount) % kCtrlRowCount;
        } else if (stickDownFire) {
            m_state.control_settings_cursor = (m_state.control_settings_cursor + 1) % kCtrlRowCount;
        } else if (stickLeftFire) {
            cycleControlSetting(m_state.control_settings_cursor, -1);
        } else if (stickRightFire || (kDown & kMenuConfirm)) {
            cycleControlSetting(m_state.control_settings_cursor, 1);
        }
        return;
    }

    // Playlists & Tracks Browser Modal
    if (m_state.modal == UiModal::Playlists) {
        int plCount = static_cast<int>(m_state.playlists.size());
        if (kDown & kMenuBack) {
            m_state.modal = UiModal::None;
            return;
        }
        if (stickRightFire) {
            m_state.browser_focus_tracks = true;
            m_state.browser_track_cursor = 0;
        } else if (stickLeftFire) {
            m_state.browser_focus_tracks = false;
        } else if (stickUpFire) {
            if (!m_state.browser_focus_tracks && plCount > 0) {
                m_state.browser_playlist_cursor = (m_state.browser_playlist_cursor - 1 + plCount) % plCount;
                m_state.browser_track_cursor = 0;
            } else if (m_state.browser_focus_tracks && plCount > 0) {
                int tc = static_cast<int>(m_state.playlists[m_state.browser_playlist_cursor].tracks.size());
                if (tc > 0) m_state.browser_track_cursor = (m_state.browser_track_cursor - 1 + tc) % tc;
            }
        } else if (stickDownFire) {
            if (!m_state.browser_focus_tracks && plCount > 0) {
                m_state.browser_playlist_cursor = (m_state.browser_playlist_cursor + 1) % plCount;
                m_state.browser_track_cursor = 0;
            } else if (m_state.browser_focus_tracks && plCount > 0) {
                int tc = static_cast<int>(m_state.playlists[m_state.browser_playlist_cursor].tracks.size());
                if (tc > 0) m_state.browser_track_cursor = (m_state.browser_track_cursor + 1) % tc;
            }
        } else if ((kDown & kMenuConfirm) && plCount > 0) {
            const auto& pl = m_state.playlists[m_state.browser_playlist_cursor];
            if (m_state.browser_focus_tracks && !pl.tracks.empty()) {
                playTrack(pl.id, m_state.browser_track_cursor, 0.0);
            } else {
                playPlaylist(pl.id, true);
            }
            m_state.modal = UiModal::None;
        } else if ((kDown & kMenuSecondary) && plCount > 0) {
            startPairing(m_state.playlists[m_state.browser_playlist_cursor].id);
        } else if ((kDown & kBtnMenu) && plCount > 0) {
            renamePlaylistWithKeyboard(m_state.playlists[m_state.browser_playlist_cursor].id);
        }
        return;
    }

    // NFC Card Pairing Modal
    if (m_state.modal == UiModal::PairNfc) {
        if (kDown & (kMenuBack | kBtnMenu)) {
            cancelPairing();
        } else if (kDown & kMenuConfirm) {
            NfcReaderStatus ns = m_nfc.getStatus();
            if (!ns.last_uid.empty() && !m_state.pairing_playlist_id.empty()) {
                if (m_library.bindCard(ns.last_uid, m_state.pairing_playlist_id, m_state.pairing_label)) {
                    m_audio.playChime(ChimeType::CardPaired);
                    showToast("Card (" + ns.last_uid + ") paired to \"" + m_state.pairing_playlist_name + "\"!", 3600);
                    m_state.cards = m_library.getCards();
                    cancelPairing();
                }
            }
        }
        return;
    }

    // Web Server QR Modal
    if (m_state.modal == UiModal::ServerQr) {
        if (kDown & (kMenuBack | kBtnMenu)) {
            m_state.modal = UiModal::None;
        }
        return;
    }

    // Cast Speakers Modal
    if (m_state.modal == UiModal::CastDevices) {
        int totalRows = 1 + static_cast<int>(m_state.cast_devices.size());
        if (kDown & (kMenuBack | kBtnMenu)) {
            m_state.modal = UiModal::None;
        } else if (stickUpFire) {
            m_state.cast_cursor = (m_state.cast_cursor - 1 + totalRows) % totalRows;
        } else if (stickDownFire) {
            m_state.cast_cursor = (m_state.cast_cursor + 1) % totalRows;
        } else if (kDown & kMenuSecondary) {
            scanCastDevices();
            showToast("Scanning Wi-Fi for Google Home speakers...", 2200);
        } else if (kDown & kMenuTertiary) {
            m_state.modal = UiModal::None;
            setScreenMode(ScreenMode::Clock);
        } else if (kDown & kMenuConfirm) {
            if (m_state.cast_cursor == 0) {
                disconnectCastDevice();
            } else if (m_state.cast_cursor - 1 < static_cast<int>(m_state.cast_devices.size())) {
                connectCastDevice(m_state.cast_devices[m_state.cast_cursor - 1]);
            }
            m_state.modal = UiModal::None;
        }
        return;
    }

    // =========================================================================
    // Main Playback Screen (Customizable, symmetrical on Left & Right Joy-Con!)
    // =========================================================================

    // + or - always opens the unified parent/setup Menu
    if (kDown & kBtnMenu) {
        m_state.playlists = m_library.getPlaylists();
        m_state.cards = m_library.getCards();
        m_state.main_menu_cursor = 0;
        m_state.modal = UiModal::MainMenu;
        return;
    }

    struct SlotBinding {
        u64 mask;
        ControlAction action;
    };
    const SlotBinding bindings[] = {
        {kMaskTriggers,   m_state.controls.triggers},
        {kMaskStickClick, m_state.controls.stickClick},
        {kMaskFaceUp,     m_state.controls.faceUp},
        {kMaskFaceDown,   m_state.controls.faceDown},
        {kMaskFaceRight,  m_state.controls.faceRight},
        {kMaskFaceLeft,   m_state.controls.faceLeft},
        {kMaskRailSL,     m_state.controls.railSL},
        {kMaskRailSR,     m_state.controls.railSR},
    };

    // Build dynamic hold-action masks for Volume Up/Down and Fast Forward/Rewind
    u64 volUpMask = 0, volDnMask = 0, ffMask = 0, rwMask = 0;
    for (const auto& b : bindings) {
        if (b.action == ControlAction::VolumeUp)         volUpMask |= b.mask;
        else if (b.action == ControlAction::VolumeDown)  volDnMask |= b.mask;
        else if (b.action == ControlAction::FastForward) ffMask    |= b.mask;
        else if (b.action == ControlAction::Rewind)      rwMask    |= b.mask;
        else if (b.action != ControlAction::None && (kDown & b.mask)) {
            executeControlAction(b.action);
            if (m_state.modal != UiModal::None || m_state.screen_mode != ScreenMode::Normal) return;
        }
    }

    // Volume Up / Down (tap + smooth hold repeat)
    if (volUpMask) {
        if (kDown & volUpMask) {
            adjustVolume(0.05f);
            m_lastVolRepeatTick = now;
        } else if ((kHeld & volUpMask) && (now - m_lastVolRepeatTick >= 140)) {
            adjustVolume(0.05f);
            m_lastVolRepeatTick = now;
        }
    }
    if (volDnMask) {
        if (kDown & volDnMask) {
            adjustVolume(-0.05f);
            m_lastVolRepeatTick = now;
        } else if ((kHeld & volDnMask) && (now - m_lastVolRepeatTick >= 140)) {
            adjustVolume(-0.05f);
            m_lastVolRepeatTick = now;
        }
    }

    // Fast Forward (tap = +15s; hold = continuous scrub)
    if (ffMask) {
        if (kDown & ffMask) {
            m_ffHoldStart = now;
            m_ffScrubbed = false;
        }
        if (kHeld & ffMask) {
            if (now - m_ffHoldStart >= 320) {
                m_state.scrubbing_ff = true;
                if (now - m_lastScrubTick >= 120) {
                    if (m_cast.isActive()) m_cast.seekRelative(5.0);
                    else m_audio.seekRelative(3.0);
                    m_lastScrubTick = now;
                    m_ffScrubbed = true;
                }
            }
        } else {
            m_state.scrubbing_ff = false;
        }
        if ((kUp & ffMask) && !(kHeld & ffMask)) {
            if (!m_ffScrubbed) {
                executeControlAction(ControlAction::FastForward);
            }
            m_state.scrubbing_ff = false;
        }
    } else {
        m_state.scrubbing_ff = false;
    }

    // Rewind (tap = -15s; hold = continuous scrub)
    if (rwMask) {
        if (kDown & rwMask) {
            m_rwHoldStart = now;
            m_rwScrubbed = false;
        }
        if (kHeld & rwMask) {
            if (now - m_rwHoldStart >= 320) {
                m_state.scrubbing_rw = true;
                if (now - m_lastScrubTick >= 120) {
                    if (m_cast.isActive()) m_cast.seekRelative(-5.0);
                    else m_audio.seekRelative(-3.0);
                    m_lastScrubTick = now;
                    m_rwScrubbed = true;
                }
            }
        } else {
            m_state.scrubbing_rw = false;
        }
        if ((kUp & rwMask) && !(kHeld & rwMask)) {
            if (!m_rwScrubbed) {
                executeControlAction(ControlAction::Rewind);
            }
            m_state.scrubbing_rw = false;
        }
    } else {
        m_state.scrubbing_rw = false;
    }

    // Optional Analog Stick Tilt playback mode (defaults to Disabled / Kid-Safe)
    if (m_state.controls.stickTilt == StickPlaybackMode::Tracks) {
        if (stickRightFire) nextTrack(false);
        else if (stickLeftFire) prevTrack();
    } else if (m_state.controls.stickTilt == StickPlaybackMode::Volume) {
        if (stickUpFire) adjustVolume(0.05f);
        else if (stickDownFire) adjustVolume(-0.05f);
    }
}

void App::processTouch() {
    HidTouchScreenState touchState{};
    if (hidGetTouchScreenStates(&touchState, 1) > 0 && touchState.count > 0) {
        if (!m_prevTouchDown) {
            m_prevTouchDown = true;
            if (m_state.screen_mode != ScreenMode::Normal) {
                cycleScreenMode();
                return;
            }
            int tx = static_cast<int>(touchState.touches[0].x);
            int ty = static_cast<int>(touchState.touches[0].y);
            TouchEventResult res = m_ui.handleTouchTap(tx, ty, m_state);

            switch (res.action) {
                case TouchAction::TogglePlayPause:
                    if (m_cast.isActive()) {
                        if (!m_cast.getStatus().loaded && !m_state.active_playlist_id.empty()) {
                            playPlaylist(m_state.active_playlist_id, true);
                        } else {
                            m_cast.togglePlayPause();
                            saveCurrentResumeState();
                        }
                    } else if (!m_audio.getStatus().loaded && !m_state.active_playlist_id.empty()) {
                        playPlaylist(m_state.active_playlist_id, true);
                    } else {
                        m_audio.togglePlayPause();
                        if (!m_audio.getStatus().playing) saveCurrentResumeState();
                    }
                    break;
                case TouchAction::PrevTrack:
                    prevTrack();
                    break;
                case TouchAction::NextTrack:
                    nextTrack(false);
                    break;
                case TouchAction::Rewind15:
                    if (m_cast.isActive()) m_cast.seekRelative(-15.0);
                    else m_audio.seekRelative(-15.0);
                    showToast("Rewind -15s", 1200);
                    break;
                case TouchAction::FastForward15:
                    if (m_cast.isActive()) m_cast.seekRelative(15.0);
                    else m_audio.seekRelative(15.0);
                    showToast("Fast Forward +15s", 1200);
                    break;
                case TouchAction::SeekFraction: {
                    if (m_cast.isActive()) {
                        CastStatus cst = m_cast.getStatus();
                        if (cst.duration_sec > 0.0) m_cast.seekTo(res.fraction * cst.duration_sec);
                    } else {
                        AudioStatus st = m_audio.getStatus();
                        if (st.loaded && st.duration_sec > 0.0) {
                            m_audio.seekTo(res.fraction * st.duration_sec);
                        }
                    }
                    break;
                }
                case TouchAction::OpenMainMenu:
                    m_state.playlists = m_library.getPlaylists();
                    m_state.cards = m_library.getCards();
                    m_state.main_menu_cursor = 0;
                    m_state.modal = UiModal::MainMenu;
                    break;
                case TouchAction::SelectMainMenuIndex:
                    m_state.main_menu_cursor = res.index;
                    activateMainMenuItem(res.index);
                    break;
                case TouchAction::OpenPlaylists:
                    m_state.playlists = m_library.getPlaylists();
                    m_state.modal = UiModal::Playlists;
                    break;
                case TouchAction::OpenPairNfc:
                    if (!m_state.active_playlist_id.empty()) startPairing(m_state.active_playlist_id);
                    else if (!m_state.playlists.empty()) startPairing(m_state.playlists[0].id);
                    break;
                case TouchAction::OpenServerQr:
                    m_state.modal = UiModal::ServerQr;
                    break;
                case TouchAction::OpenCastDevices:
                    scanCastDevices();
                    m_state.cast_cursor = 0;
                    m_state.modal = UiModal::CastDevices;
                    break;
                case TouchAction::CloseModal:
                    if (m_state.modal == UiModal::PairNfc) cancelPairing();
                    else if (m_state.modal == UiModal::ControlSettings ||
                             m_state.modal == UiModal::SyncSwitch ||
                             m_state.modal == UiModal::AlarmSettings ||
                             m_state.modal == UiModal::WeatherSettings) {
                        m_state.modal = UiModal::MainMenu;
                    } else {
                        m_state.modal = UiModal::None;
                    }
                    break;
                case TouchAction::SelectPlaylistIndex:
                    if (res.index >= 0 && res.index < static_cast<int>(m_state.playlists.size())) {
                        m_state.browser_playlist_cursor = res.index;
                        m_state.browser_track_cursor = 0;
                        m_state.browser_focus_tracks = false;
                        playPlaylist(m_state.playlists[res.index].id, true);
                    }
                    break;
                case TouchAction::SelectTrackIndex:
                    if (m_state.modal == UiModal::Playlists) {
                        if (m_state.browser_playlist_cursor >= 0 &&
                            m_state.browser_playlist_cursor < static_cast<int>(m_state.playlists.size())) {
                            playTrack(m_state.playlists[m_state.browser_playlist_cursor].id, res.index, 0.0);
                            m_state.modal = UiModal::None;
                        }
                    } else if (!m_state.active_playlist_id.empty()) {
                        playTrack(m_state.active_playlist_id, res.index, 0.0);
                    }
                    break;
                case TouchAction::BindLastUidNow: {
                    NfcReaderStatus ns = m_nfc.getStatus();
                    if (!ns.last_uid.empty() && !m_state.pairing_playlist_id.empty()) {
                        if (m_library.bindCard(ns.last_uid, m_state.pairing_playlist_id, m_state.pairing_label)) {
                            m_audio.playChime(ChimeType::CardPaired);
                            showToast("Card paired to \"" + m_state.pairing_playlist_name + "\"!", 3600);
                            m_state.cards = m_library.getCards();
                            cancelPairing();
                        }
                    }
                    break;
                }
                case TouchAction::ToggleRepeat:
                    cycleRepeatMode();
                    break;
                case TouchAction::ToggleShuffle:
                    toggleShuffle();
                    break;
                case TouchAction::VolumeUp:
                    adjustVolume(0.05f);
                    break;
                case TouchAction::VolumeDown:
                    adjustVolume(-0.05f);
                    break;
                case TouchAction::RenameSelectedPlaylist:
                    if (m_state.browser_playlist_cursor >= 0 &&
                        m_state.browser_playlist_cursor < static_cast<int>(m_state.playlists.size())) {
                        renamePlaylistWithKeyboard(m_state.playlists[m_state.browser_playlist_cursor].id);
                    }
                    break;
                case TouchAction::SelectCastDeviceIndex:
                    if (res.index == 0) {
                        disconnectCastDevice();
                    } else if (res.index - 1 >= 0 &&
                               res.index - 1 < static_cast<int>(m_state.cast_devices.size())) {
                        connectCastDevice(m_state.cast_devices[res.index - 1]);
                    }
                    m_state.modal = UiModal::None;
                    break;
                case TouchAction::RescanCastDevices:
                    scanCastDevices();
                    showToast("Scanning Wi-Fi for Google Home speakers...", 2200);
                    break;
                case TouchAction::ToggleScreenDim:
                    m_state.modal = UiModal::None;
                    cycleScreenMode();
                    break;
                case TouchAction::CycleControlSettingIndex:
                    m_state.control_settings_cursor = res.index;
                    cycleControlSetting(res.index, 1);
                    break;
                case TouchAction::SelectSyncPeerIndex:
                    if (res.index >= 0 && res.index < static_cast<int>(m_state.sync_peers.size())) {
                        m_state.sync_cursor = res.index;
                        startSyncFromPeer(m_state.sync_peers[res.index].ip,
                                          m_state.sync_peers[res.index].port,
                                          m_state.sync_selected_mode);
                    }
                    break;
                case TouchAction::RescanSyncPeers:
                    scanSyncPeers();
                    showToast("Scanning Wi-Fi for other YotoSwitches...", 2000);
                    break;
                case TouchAction::ToggleSyncMode:
                    m_state.sync_selected_mode = (m_state.sync_selected_mode == SyncMode::Merge)
                        ? SyncMode::Mirror : SyncMode::Merge;
                    break;
                case TouchAction::EnterSyncIpKeyboard:
                    enterSyncIpWithKeyboard();
                    break;
                case TouchAction::CancelSync:
                    m_sync.cancelSync();
                    showToast("Cancelling sync...", 1800);
                    break;
                case TouchAction::AlarmRowAction:
                    m_state.alarm_cursor = res.index;
                    adjustAlarmSetting(res.index, 1);
                    break;
                case TouchAction::AlarmToggleDay:
                    m_state.alarm_cursor = 4;
                    m_state.alarm_day_cursor = res.index;
                    toggleAlarmDay(res.index);
                    break;
                case TouchAction::WeatherRowAction:
                    m_state.weather_cursor = res.index;
                    activateWeatherRow(res.index);
                    break;
                case TouchAction::None:
                default:
                    break;
            }
        }
    } else {
        m_prevTouchDown = false;
    }
}

void App::updatePlaybackState() {
    if (m_cast.isActive()) {
        if (m_cast.consumeTrackFinished()) {
            nextTrack(true);
        }
    } else {
        if (m_audio.consumeTrackFinished()) {
            nextTrack(true);
        }
    }

    // Keep Switch awake while playing locally, casting, syncing, or displaying Standby Clock / Night Dim
    bool shouldStayAwake = m_cast.isActive() || m_audio.getStatus().playing ||
                           m_sync.getProgress().syncing || m_state.screen_mode != ScreenMode::Normal;
    if (shouldStayAwake != m_mediaPlaybackAwake) {
        appletSetMediaPlaybackState(shouldStayAwake);
        m_mediaPlaybackAwake = shouldStayAwake;
    }

    uint32_t now = SDL_GetTicks();
    if (m_volumeDirty && (now - m_lastVolSaveTick) >= 1000) {
        m_library.setVolume(m_audio.getVolume());
        m_volumeDirty = false;
    }
    bool activelyPlaying = m_cast.isActive() ? m_cast.getStatus().playing : m_audio.getStatus().playing;
    if (activelyPlaying && (now - m_lastResumeSaveTick) >= 10000) {
        saveCurrentResumeState();
        m_lastResumeSaveTick = now;
    }

    checkAlarmTrigger();
}

void App::refreshUiSnapshot() {
    m_state.weather = m_weather.getStatus();
    m_state.sync = m_sync.getProgress();
    m_state.sync_peers = m_sync.getPeers();
    std::string savedSyncIp = m_library.getSettings().last_sync_ip;
    if (!savedSyncIp.empty()) {
        bool exists = std::any_of(m_state.sync_peers.begin(), m_state.sync_peers.end(),
                                  [&](const SyncPeer& p) { return p.ip == savedSyncIp; });
        if (!exists && savedSyncIp != m_state.server_ip) {
            SyncPeer sp;
            sp.ip = savedSyncIp;
            sp.port = 8080;
            sp.saved = true;
            m_state.sync_peers.push_back(std::move(sp));
        }
    }

    m_state.cast = m_cast.getStatus();
    m_state.cast_devices = m_cast.getDevices();
    // Ensure saved speakers are always listed even before mDNS scan completes
    for (const auto& sd : m_library.getSavedCastDevices()) {
        bool exists = std::any_of(m_state.cast_devices.begin(), m_state.cast_devices.end(),
                                  [&](const CastDevice& d) { return d.ip == sd.ip && d.port == sd.port; });
        if (!exists) {
            CastDevice d;
            d.id = sd.ip + ":" + std::to_string(sd.port);
            d.name = sd.name;
            d.model = "Saved Speaker";
            d.ip = sd.ip;
            d.port = sd.port;
            d.saved = true;
            m_state.cast_devices.push_back(std::move(d));
        }
    }

    if (m_cast.isActive()) {
        // Mirror active Cast playback state into m_state.audio so progress bar & controls reflect speaker live
        m_state.audio.loaded = m_state.cast.loaded || (m_state.active_track_index >= 0);
        m_state.audio.playing = m_state.cast.playing || m_state.cast.buffering;
        m_state.audio.paused = m_state.cast.paused;
        m_state.audio.position_sec = m_state.cast.position_sec;
        m_state.audio.duration_sec = m_state.cast.duration_sec;
        m_state.audio.volume = m_state.cast.volume;
        // Gentle animated wave on LED EQ while casting
        if (m_state.cast.playing) {
            float t = SDL_GetTicks() * 0.006f;
            for (size_t i = 0; i < 16; ++i) {
                m_state.audio.eq_bars[i] = 0.25f + 0.55f * (0.5f + 0.5f * std::sin(t + static_cast<float>(i) * 0.65f));
            }
        } else {
            for (float& b : m_state.audio.eq_bars) b *= 0.85f;
        }
    } else {
        m_state.audio = m_audio.getStatus();
    }

    m_state.nfc = m_nfc.getStatus();
    if (m_server) {
        m_state.server_running = m_server->isRunning();
        m_state.server_ip = m_server->getIpAddress();
        m_state.server_url = m_server->getUrl();
    }

    uint32_t now = SDL_GetTicks();
    if (m_lastBatteryPollTick == 0 || (now - m_lastBatteryPollTick) >= 2000) {
        u32 pct = 0;
        if (R_SUCCEEDED(psmGetBatteryChargePercentage(&pct))) {
            m_state.battery_percent = static_cast<int>(pct);
        }
        PsmChargerType charger = PsmChargerType_Unconnected;
        if (R_SUCCEEDED(psmGetChargerType(&charger))) {
            m_state.battery_charging = (charger != PsmChargerType_Unconnected);
        }
        m_lastBatteryPollTick = now;
    }

    PlayerSnapshot snap;
    snap.playlist_id = m_state.active_playlist_id;
    snap.track_index = m_state.active_track_index;
    snap.playing = m_state.audio.playing;
    snap.paused = m_state.audio.paused;
    snap.position_sec = m_state.audio.position_sec;
    snap.duration_sec = m_state.audio.duration_sec;
    snap.volume = m_state.audio.volume;
    snap.repeat_mode = static_cast<int>(m_state.repeat_mode);
    snap.shuffle = m_state.shuffle;
    snap.pairing_active = m_state.pairing_active;
    snap.pairing_playlist_id = m_state.pairing_playlist_id;
    snap.pairing_label = m_state.pairing_label;
    snap.battery_percent = m_state.battery_percent;
    snap.battery_charging = m_state.battery_charging;
    snap.cast_active = m_cast.isActive();
    snap.cast_connected = m_state.cast.connected;
    snap.cast_device_name = m_state.cast.device_name;
    snap.cast_device_ip = m_state.cast.device_ip;
    snap.cast_status = m_state.cast.status_message;
    snap.screen_dimmed = (m_state.screen_mode != ScreenMode::Normal);
    snap.screen_mode = static_cast<int>(m_state.screen_mode);

    for (const auto& pl : m_state.playlists) {
        if (pl.id == m_state.active_playlist_id) {
            snap.playlist_name = pl.name;
            if (m_state.active_track_index >= 0 &&
                m_state.active_track_index < static_cast<int>(pl.tracks.size())) {
                const auto& tr = pl.tracks[m_state.active_track_index];
                snap.track_filename = tr.filename;
                snap.track_title = tr.title;
                snap.track_artist = tr.artist;
            }
            break;
        }
    }

    std::lock_guard<std::mutex> lock(m_snapMutex);
    m_snapshot = std::move(snap);
}

void App::run() {
    // Support up to 2 independent controllers (including detached single Left & Right Joy-Cons in vertical remote mode!)
    padConfigureInput(2, HidNpadStyleSet_NpadStandard);
    hidSetNpadJoyHoldType(HidNpadJoyHoldType_Vertical);
    PadState pad;
    padInitializeAny(&pad);
    hidInitializeTouchScreen();

    while (appletMainLoop() && !m_shouldExit) {
        // Pump SDL events so window focus/system events stay healthy
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) m_shouldExit = true;
        }

        processPendingActions();
        processNfcEvents();
        processInput(pad);
        processTouch();
        updatePlaybackState();
        refreshUiSnapshot();

        m_ui.render(m_state);
    }
}
