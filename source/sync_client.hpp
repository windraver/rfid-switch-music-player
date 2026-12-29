#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "library.hpp"

enum class SyncMode {
    Merge = 0,  // Add/update playlists, download missing MP3s & covers, merge NFC cards (keep local extras)
    Mirror = 1  // Exact mirror of source Switch (also removes local playlists/tracks/cards absent from source)
};

struct SyncPeer {
    std::string ip;
    uint16_t port = 8080;
    int playlist_count = 0;
    int card_count = 0;
    bool saved = false;
};

struct SyncProgress {
    bool syncing = false;
    bool scanning = false;
    bool succeeded = false;
    bool failed = false;
    SyncMode mode = SyncMode::Merge;
    std::string peer_ip;
    uint16_t peer_port = 8080;
    int completed_items = 0;
    int total_items = 0;
    int playlists_synced = 0;
    int tracks_downloaded = 0;
    int tracks_skipped = 0;
    int covers_downloaded = 0;
    int cards_synced = 0;
    std::string current_item;
    std::string status_message = "Ready to sync";
    std::string error_message;
};

class SyncClient {
public:
    static constexpr uint16_t kDiscoveryUdpPort = 8081;

    SyncClient() = default;
    ~SyncClient();

    // Background UDP responder so other YotoSwitches on LAN can auto-discover this Switch
    void startDiscoveryResponder(uint16_t httpPort, Library* library);
    void stopDiscoveryResponder();

    // Non-blocking LAN scan for other running YotoSwitches
    void startPeerScan(const std::string& selfIp, const std::string& savedIp = "");
    std::vector<SyncPeer> getPeers() const;

    // Non-blocking incremental HTTP sync from another YotoSwitch
    bool startSync(const std::string& peerIp, uint16_t peerPort, SyncMode mode,
                   Library& library,
                   std::function<void(const std::string& pathPrefix)> beforeDeletePath = nullptr,
                   std::function<void()> onCompleted = nullptr);
    void cancelSync();
    void shutdown();

    SyncProgress getProgress() const;

private:
    void responderThreadFunc(uint16_t httpPort, Library* library);
    void scanThreadFunc(std::string selfIp, std::string savedIp);
    void syncThreadFunc(std::string peerIp, uint16_t peerPort, SyncMode mode,
                        Library* library,
                        std::function<void(const std::string&)> beforeDeletePath,
                        std::function<void()> onCompleted);

    bool httpGetSmall(const std::string& ip, uint16_t port, const std::string& path,
                      std::string& outBody, int& outStatus);
    bool httpDownloadToFile(const std::string& ip, uint16_t port, const std::string& path,
                            const std::string& destPath);

    // UDP discovery responder
    std::atomic<bool> m_responderRunning{false};
    int m_responderFd = -1;
    std::thread m_responderThread;

    // Peer scan
    std::atomic<bool> m_scanning{false};
    std::thread m_scanThread;
    mutable std::mutex m_peersMutex;
    std::vector<SyncPeer> m_peers;

    // Active sync job
    std::atomic<bool> m_syncRunning{false};
    std::atomic<bool> m_cancelRequested{false};
    std::thread m_syncThread;
    mutable std::mutex m_progressMutex;
    SyncProgress m_progress;
};
