#include "sync_client.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <set>
#include <sstream>

#include "json.hpp"

using json = nlohmann::json;

namespace {

constexpr const char* kDiscoveryPing = "YOTOSWITCH_PING";
constexpr const char* kDiscoveryPongPrefix = "YOTOSWITCH_PONG|";

uint64_t steadyNowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

std::string urlEncodePathSeg(const std::string& s) {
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

std::string toLowerCopy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

uint64_t localFileSize(const std::string& path) {
    struct stat st {};
    if (stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
        return static_cast<uint64_t>(st.st_size);
    }
    return 0;
}

int connectTcpTimeout(const std::string& ip, uint16_t port, int timeoutMs) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;

    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);

    struct sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, ip.c_str(), &addr.sin_addr) != 1) {
        close(fd);
        return -1;
    }

    int rc = connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr));
    if (rc < 0 && errno != EINPROGRESS) {
        close(fd);
        return -1;
    }

    if (rc != 0) {
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(fd, &wfds);
        struct timeval tv {};
        tv.tv_sec = timeoutMs / 1000;
        tv.tv_usec = (timeoutMs % 1000) * 1000;
        int sel = select(fd + 1, nullptr, &wfds, nullptr, &tv);
        if (sel <= 0) {
            close(fd);
            return -1;
        }
        int soErr = 0;
        socklen_t errLen = sizeof(soErr);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &soErr, &errLen) < 0 || soErr != 0) {
            close(fd);
            return -1;
        }
    }

    if (flags >= 0) fcntl(fd, F_SETFL, flags);
    struct timeval ioTimeout {};
    ioTimeout.tv_sec = 15;
    ioTimeout.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &ioTimeout, sizeof(ioTimeout));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &ioTimeout, sizeof(ioTimeout));
    return fd;
}

bool sendAllBytes(int fd, const void* data, size_t len) {
    const char* ptr = static_cast<const char*>(data);
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, ptr + sent, len - sent, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

bool parseHttpResponseHeaders(const std::string& headerPart, int& outStatus, int64_t& outContentLength) {
    outStatus = 0;
    outContentLength = -1;
    size_t lineEnd = headerPart.find("\r\n");
    std::string statusLine = headerPart.substr(0, lineEnd);
    std::istringstream ss(statusLine);
    std::string ver;
    ss >> ver >> outStatus;
    if (outStatus <= 0) return false;

    size_t pos = (lineEnd == std::string::npos) ? headerPart.size() : (lineEnd + 2);
    while (pos < headerPart.size()) {
        size_t next = headerPart.find("\r\n", pos);
        if (next == std::string::npos) next = headerPart.size();
        std::string line = headerPart.substr(pos, next - pos);
        size_t colon = line.find(':');
        if (colon != std::string::npos) {
            std::string k = toLowerCopy(line.substr(0, colon));
            if (k == "content-length") {
                std::string v = line.substr(colon + 1);
                outContentLength = std::strtoll(v.c_str(), nullptr, 10);
            }
        }
        pos = next + 2;
    }
    return true;
}

} // namespace

SyncClient::~SyncClient() {
    shutdown();
}

void SyncClient::shutdown() {
    stopDiscoveryResponder();
    cancelSync();
    if (m_scanThread.joinable()) {
        m_scanThread.join();
    }
    if (m_syncThread.joinable()) {
        m_syncThread.join();
    }
}

void SyncClient::startDiscoveryResponder(uint16_t httpPort, Library* library) {
    if (m_responderRunning.exchange(true)) return;
    if (m_responderThread.joinable()) {
        m_responderThread.join();
    }
    m_responderThread = std::thread(&SyncClient::responderThreadFunc, this, httpPort, library);
}

void SyncClient::stopDiscoveryResponder() {
    if (!m_responderRunning.exchange(false)) return;
    if (m_responderFd >= 0) {
        close(m_responderFd);
        m_responderFd = -1;
    }
    if (m_responderThread.joinable()) {
        m_responderThread.join();
    }
}

void SyncClient::responderThreadFunc(uint16_t httpPort, Library* library) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        m_responderRunning.store(false);
        return;
    }

    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(kDiscoveryUdpPort);

    if (bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0) {
        close(fd);
        m_responderRunning.store(false);
        return;
    }

    m_responderFd = fd;
    char buf[256];

    while (m_responderRunning.load()) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(fd, &rfds);
        struct timeval tv {};
        tv.tv_sec = 0;
        tv.tv_usec = 250000;

        int ready = select(fd + 1, &rfds, nullptr, nullptr, &tv);
        if (ready <= 0) continue;

        struct sockaddr_in src {};
        socklen_t srcLen = sizeof(src);
        ssize_t n = recvfrom(fd, buf, sizeof(buf) - 1, 0,
                             reinterpret_cast<struct sockaddr*>(&src), &srcLen);
        if (n <= 0) continue;
        buf[n] = '\0';

        if (std::strcmp(buf, kDiscoveryPing) == 0) {
            int plCount = library ? static_cast<int>(library->getPlaylists().size()) : 0;
            int cardCount = library ? static_cast<int>(library->getCards().size()) : 0;
            char reply[128];
            int rlen = std::snprintf(reply, sizeof(reply), "%s%u|%d|%d",
                                     kDiscoveryPongPrefix, httpPort, plCount, cardCount);
            if (rlen > 0) {
                sendto(fd, reply, static_cast<size_t>(rlen), 0,
                       reinterpret_cast<struct sockaddr*>(&src), srcLen);
            }
        }
    }

    if (m_responderFd >= 0) {
        close(m_responderFd);
        m_responderFd = -1;
    }
}

void SyncClient::startPeerScan(const std::string& selfIp, const std::string& savedIp) {
    if (m_scanning.exchange(true)) return;
    if (m_scanThread.joinable()) {
        m_scanThread.join();
    }
    {
        std::lock_guard<std::mutex> lock(m_progressMutex);
        m_progress.scanning = true;
    }
    m_scanThread = std::thread(&SyncClient::scanThreadFunc, this, selfIp, savedIp);
}

std::vector<SyncPeer> SyncClient::getPeers() const {
    std::lock_guard<std::mutex> lock(m_peersMutex);
    return m_peers;
}

void SyncClient::scanThreadFunc(std::string selfIp, std::string savedIp) {
    std::vector<SyncPeer> found;

    auto addOrMerge = [&](const SyncPeer& p) {
        if (p.ip.empty() || (!selfIp.empty() && p.ip == selfIp)) return;
        for (auto& ex : found) {
            if (ex.ip == p.ip && ex.port == p.port) {
                if (!p.saved) {
                    ex.playlist_count = p.playlist_count;
                    ex.card_count = p.card_count;
                }
                return;
            }
        }
        found.push_back(p);
    };

    if (!savedIp.empty() && savedIp != selfIp) {
        SyncPeer sp;
        sp.ip = savedIp;
        sp.port = 8080;
        sp.saved = true;
        addOrMerge(sp);
    }

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd >= 0) {
        int bcast = 1;
        setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &bcast, sizeof(bcast));

        struct sockaddr_in bindAddr {};
        bindAddr.sin_family = AF_INET;
        bindAddr.sin_addr.s_addr = INADDR_ANY;
        bindAddr.sin_port = 0;
        bind(fd, reinterpret_cast<struct sockaddr*>(&bindAddr), sizeof(bindAddr));

        struct sockaddr_in bcastAddr {};
        bcastAddr.sin_family = AF_INET;
        bcastAddr.sin_port = htons(kDiscoveryUdpPort);
        bcastAddr.sin_addr.s_addr = htonl(INADDR_BROADCAST);

        sendto(fd, kDiscoveryPing, std::strlen(kDiscoveryPing), 0,
               reinterpret_cast<struct sockaddr*>(&bcastAddr), sizeof(bcastAddr));

        uint64_t startMs = steadyNowMs();
        bool sentSecond = false;
        char buf[256];

        while (steadyNowMs() - startMs < 1400) {
            if (!sentSecond && (steadyNowMs() - startMs >= 350)) {
                sendto(fd, kDiscoveryPing, std::strlen(kDiscoveryPing), 0,
                       reinterpret_cast<struct sockaddr*>(&bcastAddr), sizeof(bcastAddr));
                sentSecond = true;
            }
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(fd, &rfds);
            struct timeval tv {};
            tv.tv_sec = 0;
            tv.tv_usec = 150000;

            if (select(fd + 1, &rfds, nullptr, nullptr, &tv) > 0) {
                struct sockaddr_in src {};
                socklen_t srcLen = sizeof(src);
                ssize_t n = recvfrom(fd, buf, sizeof(buf) - 1, 0,
                                     reinterpret_cast<struct sockaddr*>(&src), &srcLen);
                if (n > 0) {
                    buf[n] = '\0';
                    if (std::strncmp(buf, kDiscoveryPongPrefix, std::strlen(kDiscoveryPongPrefix)) == 0) {
                        unsigned int port = 8080;
                        int plc = 0, cc = 0;
                        if (std::sscanf(buf + std::strlen(kDiscoveryPongPrefix), "%u|%d|%d", &port, &plc, &cc) >= 1) {
                            char ipStr[32] = {};
                            inet_ntop(AF_INET, &src.sin_addr, ipStr, sizeof(ipStr));
                            SyncPeer peer;
                            peer.ip = ipStr;
                            peer.port = static_cast<uint16_t>(std::clamp<unsigned int>(port, 1, 65535));
                            peer.playlist_count = plc;
                            peer.card_count = cc;
                            addOrMerge(peer);
                        }
                    }
                }
            }
        }
        close(fd);
    }

    {
        std::lock_guard<std::mutex> lock(m_peersMutex);
        m_peers = std::move(found);
    }
    {
        std::lock_guard<std::mutex> lock(m_progressMutex);
        m_progress.scanning = false;
    }
    m_scanning.store(false);
}

bool SyncClient::httpGetSmall(const std::string& ip, uint16_t port, const std::string& path,
                              std::string& outBody, int& outStatus) {
    outBody.clear();
    outStatus = 0;

    int fd = connectTcpTimeout(ip, port, 4000);
    if (fd < 0) return false;

    std::ostringstream req;
    req << "GET " << path << " HTTP/1.1\r\n"
        << "Host: " << ip << ":" << port << "\r\n"
        << "Connection: close\r\n\r\n";
    std::string reqStr = req.str();
    if (!sendAllBytes(fd, reqStr.data(), reqStr.size())) {
        close(fd);
        return false;
    }

    std::string raw;
    char buf[4096];
    size_t headerEnd = std::string::npos;
    int64_t contentLength = -1;

    while (!m_cancelRequested.load()) {
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        raw.append(buf, static_cast<size_t>(n));
        if (raw.size() > 4 * 1024 * 1024) break;

        if (headerEnd == std::string::npos) {
            headerEnd = raw.find("\r\n\r\n");
            if (headerEnd != std::string::npos) {
                parseHttpResponseHeaders(raw.substr(0, headerEnd), outStatus, contentLength);
            }
        }
        if (headerEnd != std::string::npos && contentLength >= 0) {
            if (raw.size() >= headerEnd + 4 + static_cast<size_t>(contentLength)) break;
        }
    }
    close(fd);

    if (headerEnd == std::string::npos || outStatus <= 0) return false;
    outBody = raw.substr(headerEnd + 4);
    if (contentLength >= 0 && outBody.size() > static_cast<size_t>(contentLength)) {
        outBody.resize(static_cast<size_t>(contentLength));
    }
    return true;
}

bool SyncClient::httpDownloadToFile(const std::string& ip, uint16_t port, const std::string& path,
                                    const std::string& destPath) {
    int fd = connectTcpTimeout(ip, port, 5000);
    if (fd < 0) return false;

    std::ostringstream req;
    req << "GET " << path << " HTTP/1.1\r\n"
        << "Host: " << ip << ":" << port << "\r\n"
        << "Connection: close\r\n\r\n";
    std::string reqStr = req.str();
    if (!sendAllBytes(fd, reqStr.data(), reqStr.size())) {
        close(fd);
        return false;
    }

    std::string headerBuf;
    char chunk[16384];
    size_t headerEnd = std::string::npos;
    while (headerEnd == std::string::npos && headerBuf.size() < 32768 && !m_cancelRequested.load()) {
        ssize_t n = recv(fd, chunk, sizeof(chunk), 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return false;
        }
        if (n == 0) {
            close(fd);
            return false;
        }
        headerBuf.append(chunk, static_cast<size_t>(n));
        headerEnd = headerBuf.find("\r\n\r\n");
    }
    if (headerEnd == std::string::npos) {
        close(fd);
        return false;
    }

    int status = 0;
    int64_t contentLength = -1;
    if (!parseHttpResponseHeaders(headerBuf.substr(0, headerEnd), status, contentLength) ||
        (status != 200 && status != 206)) {
        close(fd);
        return false;
    }

    std::string tmpPath = destPath + ".syncing";
    FILE* fp = fopen(tmpPath.c_str(), "wb");
    if (!fp) {
        close(fd);
        return false;
    }

    uint64_t written = 0;
    std::string initial = headerBuf.substr(headerEnd + 4);
    if (!initial.empty()) {
        size_t toWrite = initial.size();
        if (contentLength >= 0 && static_cast<int64_t>(toWrite) > contentLength) {
            toWrite = static_cast<size_t>(contentLength);
        }
        if (fwrite(initial.data(), 1, toWrite, fp) != toWrite) {
            fclose(fp);
            unlink(tmpPath.c_str());
            close(fd);
            return false;
        }
        written += toWrite;
    }

    while (!m_cancelRequested.load()) {
        if (contentLength >= 0 && static_cast<int64_t>(written) >= contentLength) break;
        ssize_t n = recv(fd, chunk, sizeof(chunk), 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            fclose(fp);
            unlink(tmpPath.c_str());
            close(fd);
            return false;
        }
        if (n == 0) break;
        size_t toWrite = static_cast<size_t>(n);
        if (contentLength >= 0 && static_cast<int64_t>(written + toWrite) > contentLength) {
            toWrite = static_cast<size_t>(contentLength - static_cast<int64_t>(written));
        }
        if (fwrite(chunk, 1, toWrite, fp) != toWrite) {
            fclose(fp);
            unlink(tmpPath.c_str());
            close(fd);
            return false;
        }
        written += toWrite;
    }

    fflush(fp);
    fclose(fp);
    close(fd);

    if (m_cancelRequested.load() || (contentLength >= 0 && static_cast<int64_t>(written) < contentLength)) {
        unlink(tmpPath.c_str());
        return false;
    }

    unlink(destPath.c_str());
    if (rename(tmpPath.c_str(), destPath.c_str()) != 0) {
        unlink(tmpPath.c_str());
        return false;
    }
    return true;
}

bool SyncClient::startSync(const std::string& peerIp, uint16_t peerPort, SyncMode mode,
                           Library& library,
                           std::function<void(const std::string&)> beforeDeletePath,
                           std::function<void()> onCompleted) {
    if (peerIp.empty() || m_syncRunning.exchange(true)) return false;
    if (m_syncThread.joinable()) {
        m_syncThread.join();
    }

    m_cancelRequested.store(false);
    {
        std::lock_guard<std::mutex> lock(m_progressMutex);
        SyncProgress fresh;
        fresh.syncing = true;
        fresh.mode = mode;
        fresh.peer_ip = peerIp;
        fresh.peer_port = peerPort > 0 ? peerPort : 8080;
        fresh.status_message = "Connecting to " + peerIp + "...";
        m_progress = std::move(fresh);
    }

    m_syncThread = std::thread(&SyncClient::syncThreadFunc, this,
                               peerIp, peerPort > 0 ? peerPort : static_cast<uint16_t>(8080),
                               mode, &library, std::move(beforeDeletePath), std::move(onCompleted));
    return true;
}

void SyncClient::cancelSync() {
    m_cancelRequested.store(true);
}

SyncProgress SyncClient::getProgress() const {
    std::lock_guard<std::mutex> lock(m_progressMutex);
    return m_progress;
}

void SyncClient::syncThreadFunc(std::string peerIp, uint16_t peerPort, SyncMode mode,
                                Library* library,
                                std::function<void(const std::string&)> beforeDeletePath,
                                std::function<void()> onCompleted) {
    auto failWith = [&](const std::string& err) {
        std::lock_guard<std::mutex> lock(m_progressMutex);
        m_progress.syncing = false;
        m_progress.succeeded = false;
        m_progress.failed = true;
        m_progress.error_message = err;
        m_progress.status_message = "Sync failed: " + err;
        m_syncRunning.store(false);
    };

    if (!library) {
        failWith("Library unavailable");
        return;
    }

    std::string plBody, cardsBody;
    int plStatus = 0, cardsStatus = 0;

    if (!httpGetSmall(peerIp, peerPort, "/api/playlists", plBody, plStatus) || plStatus != 200) {
        failWith("Could not reach YotoSwitch at " + peerIp + ":" + std::to_string(peerPort));
        return;
    }
    if (!httpGetSmall(peerIp, peerPort, "/api/cards", cardsBody, cardsStatus) || cardsStatus != 200) {
        failWith("Failed to fetch NFC cards from " + peerIp);
        return;
    }

    json plRoot, cardsRoot;
    try {
        plRoot = json::parse(plBody);
        cardsRoot = json::parse(cardsBody);
    } catch (...) {
        failWith("Invalid JSON from source Switch");
        return;
    }

    if (!plRoot.contains("playlists") || !plRoot["playlists"].is_array()) {
        failWith("Unexpected playlists response");
        return;
    }

    const auto& remotePlaylists = plRoot["playlists"];
    int totalItems = 0;
    for (const auto& pj : remotePlaylists) {
        if (!pj.is_object()) continue;
        if (pj.contains("tracks") && pj["tracks"].is_array()) {
            totalItems += static_cast<int>(pj["tracks"].size());
        }
        if (!pj.value("cover_file", std::string("")).empty()) {
            ++totalItems;
        }
    }

    {
        std::lock_guard<std::mutex> lock(m_progressMutex);
        m_progress.total_items = std::max(1, totalItems);
        m_progress.status_message = "Syncing playlists & MP3s from " + peerIp + "...";
    }

    std::set<std::string> remotePlaylistIds;

    for (const auto& pj : remotePlaylists) {
        if (m_cancelRequested.load()) {
            failWith("Cancelled");
            return;
        }
        if (!pj.is_object()) continue;
        std::string plId = pj.value("id", std::string(""));
        if (plId.empty()) continue;

        std::string name  = pj.value("name", plId);
        std::string color = pj.value("color", std::string("#FF7043"));
        std::string icon  = pj.value("icon", std::string("music"));
        std::string coverFile = pj.value("cover_file", std::string(""));

        if (!library->upsertPlaylistWithId(plId, name, color, icon)) continue;
        remotePlaylistIds.insert(plId);

        {
            std::lock_guard<std::mutex> lock(m_progressMutex);
            m_progress.playlists_synced++;
        }

        // Sync cover image if present on remote
        if (!coverFile.empty()) {
            std::string safeCover = Library::sanitizeFilename(coverFile);
            std::string destCover = library->getPlaylistDir(plId) + "/" + safeCover;
            bool needCover = (localFileSize(destCover) == 0) || (mode == SyncMode::Mirror);
            if (needCover) {
                {
                    std::lock_guard<std::mutex> lock(m_progressMutex);
                    m_progress.current_item = name + " (cover)";
                }
                if (httpDownloadToFile(peerIp, peerPort,
                                       "/api/playlists/" + urlEncodePathSeg(plId) + "/cover",
                                       destCover)) {
                    library->setPlaylistCover(plId, safeCover);
                    std::lock_guard<std::mutex> lock(m_progressMutex);
                    m_progress.covers_downloaded++;
                }
            }
            std::lock_guard<std::mutex> lock(m_progressMutex);
            m_progress.completed_items++;
        }

        // Sync tracks incrementally (skip MP3s that already match file_size!)
        std::vector<std::string> remoteOrder;
        std::set<std::string> remoteTrackSet;

        if (pj.contains("tracks") && pj["tracks"].is_array()) {
            for (const auto& tj : pj["tracks"]) {
                if (m_cancelRequested.load()) {
                    failWith("Cancelled");
                    return;
                }
                if (!tj.is_object()) continue;
                std::string rawFn = tj.value("filename", std::string(""));
                if (rawFn.empty()) continue;
                std::string safeFn = Library::sanitizeFilename(rawFn);
                uint64_t remoteSize = tj.value("file_size", static_cast<uint64_t>(0));

                remoteOrder.push_back(safeFn);
                remoteTrackSet.insert(safeFn);

                std::string destTrack = library->getPlaylistDir(plId) + "/" + safeFn;
                uint64_t curLocalSize = localFileSize(destTrack);
                bool alreadyHave = (curLocalSize > 0) && (remoteSize == 0 || curLocalSize == remoteSize);

                if (alreadyHave) {
                    library->addTrackFile(plId, safeFn);
                    std::lock_guard<std::mutex> lock(m_progressMutex);
                    m_progress.tracks_skipped++;
                    m_progress.completed_items++;
                } else {
                    {
                        std::lock_guard<std::mutex> lock(m_progressMutex);
                        m_progress.current_item = safeFn;
                        m_progress.status_message = "Downloading: " + safeFn;
                    }
                    if (beforeDeletePath && curLocalSize > 0) {
                        beforeDeletePath(destTrack);
                    }
                    std::string trackUrl = "/api/playlists/" + urlEncodePathSeg(plId) +
                                           "/tracks/" + urlEncodePathSeg(rawFn);
                    if (httpDownloadToFile(peerIp, peerPort, trackUrl, destTrack)) {
                        library->addTrackFile(plId, safeFn);
                        std::lock_guard<std::mutex> lock(m_progressMutex);
                        m_progress.tracks_downloaded++;
                    }
                    std::lock_guard<std::mutex> lock(m_progressMutex);
                    m_progress.completed_items++;
                }
            }
        }

        if (!remoteOrder.empty()) {
            library->reorderTracks(plId, remoteOrder);
        }

        // In Mirror mode, remove local tracks not present on source Switch
        if (mode == SyncMode::Mirror) {
            auto localPl = library->getPlaylistById(plId);
            if (localPl) {
                for (const auto& lt : localPl->tracks) {
                    if (remoteTrackSet.find(lt.filename) == remoteTrackSet.end()) {
                        if (beforeDeletePath) beforeDeletePath(lt.path);
                        library->deleteTrack(plId, lt.filename);
                    }
                }
            }
        }
    }

    // In Mirror mode, remove local playlists not present on source Switch
    if (mode == SyncMode::Mirror) {
        auto localPlaylists = library->getPlaylists();
        for (const auto& lp : localPlaylists) {
            if (remotePlaylistIds.find(lp.id) == remotePlaylistIds.end()) {
                if (beforeDeletePath) beforeDeletePath(library->getPlaylistDir(lp.id));
                library->deletePlaylist(lp.id);
            }
        }
    }

    // Sync NFC card UID mappings (so shared physical NTAG215 cards trigger identically on both Switches!)
    std::set<std::string> remoteCardUids;
    if (cardsRoot.contains("cards") && cardsRoot["cards"].is_array()) {
        for (const auto& cj : cardsRoot["cards"]) {
            if (!cj.is_object()) continue;
            std::string uid = Library::normalizeUid(cj.value("uid", std::string("")));
            std::string plId = cj.value("playlist_id", std::string(""));
            std::string label = cj.value("label", std::string(""));
            if (!uid.empty() && !plId.empty()) {
                remoteCardUids.insert(uid);
                if (library->bindCard(uid, plId, label)) {
                    std::lock_guard<std::mutex> lock(m_progressMutex);
                    m_progress.cards_synced++;
                }
            }
        }
    }

    if (mode == SyncMode::Mirror) {
        auto localCards = library->getCards();
        for (const auto& lc : localCards) {
            if (remoteCardUids.find(lc.uid) == remoteCardUids.end()) {
                library->deleteCard(lc.uid);
            }
        }
    }

    library->setLastSyncIp(peerIp);

    {
        std::lock_guard<std::mutex> lock(m_progressMutex);
        m_progress.syncing = false;
        m_progress.succeeded = true;
        m_progress.failed = false;
        m_progress.completed_items = m_progress.total_items;
        m_progress.current_item.clear();
        m_progress.status_message = "Synced " + std::to_string(m_progress.playlists_synced) + " playlists, " +
                                    std::to_string(m_progress.tracks_downloaded) + " new MP3s (" +
                                    std::to_string(m_progress.tracks_skipped) + " skipped), " +
                                    std::to_string(m_progress.cards_synced) + " NFC cards!";
    }
    m_syncRunning.store(false);

    if (onCompleted) {
        onCompleted();
    }
}
