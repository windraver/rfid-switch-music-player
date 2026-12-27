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
        postAction([this]() { setScreenDimmed(!m_state.screen_dimmed); });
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

    m_server = std::make_unique<WebServer>(m_library, m_nfc, m_cast, std::move(cb));
    m_server->start(8080);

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
    setScreenDimmed(false);
    if (m_mediaPlaybackAwake) {
        appletSetMediaPlaybackState(false);
        m_mediaPlaybackAwake = false;
    }
    if (m_volumeDirty) {
        m_library.setVolume(m_audio.getVolume());
        m_volumeDirty = false;
    }
    saveCurrentResumeState();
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

void App::setScreenDimmed(bool dimmed) {
    m_state.screen_dimmed = dimmed;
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
        case 2: // Pair NFC Card
            if (!m_state.active_playlist_id.empty()) {
                startPairing(m_state.active_playlist_id);
            } else if (!m_state.playlists.empty()) {
                startPairing(m_state.playlists[0].id);
            } else {
                m_state.modal = UiModal::None;
                showToast("Create a playlist first via the Web Manager!");
            }
            break;
        case 3: // Web Upload & QR Code
            m_state.modal = UiModal::ServerQr;
            break;
        case 4: // Dim Screen / Night Mode
            m_state.modal = UiModal::None;
            setScreenDimmed(true);
            break;
        case 5: // Repeat Mode (stay in menu so user sees updated badge)
            cycleRepeatMode();
            break;
        case 6: // Shuffle Playback (stay in menu)
            toggleShuffle();
            break;
        case 7: // Exit YotoSwitch
            m_shouldExit = true;
            break;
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
        if (m_state.screen_dimmed) {
            setScreenDimmed(false);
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

    // Kid-friendly symmetrical Left & Right single-Joy-Con remote control masks (vertical hold)
    constexpr u64 kBtnPlayPause  = HidNpadButton_L | HidNpadButton_ZL | HidNpadButton_R | HidNpadButton_ZR |
                                   HidNpadButton_StickL | HidNpadButton_StickR;
    constexpr u64 kBtnVolUp      = HidNpadButton_Up | HidNpadButton_X;
    constexpr u64 kBtnVolDown    = HidNpadButton_Down | HidNpadButton_B;
    constexpr u64 kBtnNext       = HidNpadButton_Right | HidNpadButton_A;
    constexpr u64 kBtnPrev       = HidNpadButton_Left | HidNpadButton_Y;
    constexpr u64 kBtnRewind     = HidNpadButton_AnySL;
    constexpr u64 kBtnFastFwd    = HidNpadButton_AnySR;
    constexpr u64 kBtnMenu       = HidNpadButton_Plus | HidNpadButton_Minus;

    // Menu navigation masks (confirm = A / D-Pad Right / any trigger / Stick Click; back = B / D-Pad Down)
    constexpr u64 kMenuConfirm   = HidNpadButton_A | HidNpadButton_Right | kBtnPlayPause;
    constexpr u64 kMenuBack      = HidNpadButton_B | HidNpadButton_Down;
    constexpr u64 kMenuSecondary = HidNpadButton_Y | HidNpadButton_Left;
    constexpr u64 kMenuTertiary  = HidNpadButton_X | HidNpadButton_Up;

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
    if (stickUpFire || stickDownFire) {
        m_lastNavRepeatTick = now;
    }
    m_prevStickDir = stickDir;

    // Any button press wakes Screen Dim / Night Mode
    if (m_state.screen_dimmed) {
        if (kDown != 0) {
            setScreenDimmed(false);
        }
        return;
    }

    // Unified +/- Main Menu
    if (m_state.modal == UiModal::MainMenu) {
        constexpr int kMenuCount = 8;
        if (kDown & (kMenuBack | kBtnMenu)) {
            m_state.modal = UiModal::None;
            return;
        }
        if (stickUpFire) {
            m_state.main_menu_cursor = (m_state.main_menu_cursor - 1 + kMenuCount) % kMenuCount;
        } else if (stickDownFire) {
            m_state.main_menu_cursor = (m_state.main_menu_cursor + 1) % kMenuCount;
        } else if (kDown & kMenuConfirm) {
            activateMainMenuItem(m_state.main_menu_cursor);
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
            setScreenDimmed(true);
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
    // Main Playback Screen (Kid-friendly, 100% symmetrical on Left & Right Joy-Con!)
    // Analog stick tilt is intentionally ignored here so kids never skip by accident.
    // =========================================================================

    // + or - opens the unified parent/setup Menu
    if (kDown & kBtnMenu) {
        m_state.playlists = m_library.getPlaylists();
        m_state.cards = m_library.getCards();
        m_state.main_menu_cursor = 0;
        m_state.modal = UiModal::MainMenu;
        return;
    }

    // L / ZL / R / ZR / Stick Click = Play / Pause
    if (kDown & kBtnPlayPause) {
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
    }

    // Discrete Face Buttons: A / D-Pad Right = Next Track; Y / D-Pad Left = Prev Track
    if (kDown & kBtnNext) {
        nextTrack(false);
    }

    if (kDown & kBtnPrev) {
        prevTrack();
    }

    // Discrete Face Buttons: X / D-Pad Up = Volume Up; B / D-Pad Down = Volume Down
    if (kDown & kBtnVolUp) {
        adjustVolume(0.05f);
        m_lastVolRepeatTick = now;
    } else if ((kHeld & kBtnVolUp) && (now - m_lastVolRepeatTick >= 140)) {
        adjustVolume(0.05f);
        m_lastVolRepeatTick = now;
    }

    if (kDown & kBtnVolDown) {
        adjustVolume(-0.05f);
        m_lastVolRepeatTick = now;
    } else if ((kHeld & kBtnVolDown) && (now - m_lastVolRepeatTick >= 140)) {
        adjustVolume(-0.05f);
        m_lastVolRepeatTick = now;
    }

    // Rail SR: tap = +15s fast forward; hold = continuous fast-forward scrub
    if (kDown & kBtnFastFwd) {
        m_ffHoldStart = now;
        m_ffScrubbed = false;
    }
    if (kHeld & kBtnFastFwd) {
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
    if ((kUp & kBtnFastFwd) && !(kHeld & kBtnFastFwd)) {
        if (!m_ffScrubbed) {
            if (m_cast.isActive()) m_cast.seekRelative(15.0);
            else m_audio.seekRelative(15.0);
            showToast("Fast Forward +15s", 1200);
        }
        m_state.scrubbing_ff = false;
    }

    // Rail SL: tap = -15s rewind; hold = continuous rewind scrub
    if (kDown & kBtnRewind) {
        m_rwHoldStart = now;
        m_rwScrubbed = false;
    }
    if (kHeld & kBtnRewind) {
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
    if ((kUp & kBtnRewind) && !(kHeld & kBtnRewind)) {
        if (!m_rwScrubbed) {
            if (m_cast.isActive()) m_cast.seekRelative(-15.0);
            else m_audio.seekRelative(-15.0);
            showToast("Rewind -15s", 1200);
        }
        m_state.scrubbing_rw = false;
    }
}

void App::processTouch() {
    HidTouchScreenState touchState{};
    if (hidGetTouchScreenStates(&touchState, 1) > 0 && touchState.count > 0) {
        if (!m_prevTouchDown) {
            m_prevTouchDown = true;
            if (m_state.screen_dimmed) {
                setScreenDimmed(false);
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
                    else m_state.modal = UiModal::None;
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
                    setScreenDimmed(!m_state.screen_dimmed);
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

    // Keep Switch awake while playing locally or casting over Wi-Fi so HTTP streams never die
    bool shouldStayAwake = m_cast.isActive() || m_audio.getStatus().playing;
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
}

void App::refreshUiSnapshot() {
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
    snap.screen_dimmed = m_state.screen_dimmed;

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
