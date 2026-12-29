#include "web_server.hpp"
#include "web_ui.hpp"

#include <switch.h>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <vector>

#include "json.hpp"

using json = nlohmann::json;

namespace {

constexpr size_t kMaxJsonBodyBytes = 512 * 1024;
constexpr size_t kMaxCoverBytes = 6 * 1024 * 1024;
constexpr size_t kMaxMp3Bytes = 512 * 1024 * 1024; // 512 MB max per MP3 audiobook

std::string toLowerCopy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string trimCopy(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::vector<std::string> splitPath(const std::string& path) {
    std::vector<std::string> parts;
    size_t i = 0;
    while (i < path.size()) {
        while (i < path.size() && path[i] == '/') ++i;
        if (i >= path.size()) break;
        size_t j = path.find('/', i);
        if (j == std::string::npos) j = path.size();
        parts.push_back(path.substr(i, j - i));
        i = j;
    }
    return parts;
}

bool isSafePathSegment(const std::string& seg) {
    if (seg.empty() || seg == "." || seg == "..") return false;
    return seg.find('/') == std::string::npos &&
           seg.find('\\') == std::string::npos &&
           seg.find("..") == std::string::npos &&
           seg.find('\0') == std::string::npos;
}

} // namespace

WebServer::WebServer(Library& library, NfcReader& nfcReader, CastClient& castClient,
                     SyncClient& syncClient, WebServerCallbacks callbacks)
    : m_library(library), m_nfc(nfcReader), m_cast(castClient), m_sync(syncClient), m_cb(std::move(callbacks)) {}

WebServer::~WebServer() {
    stop();
}

void WebServer::refreshIpAddress() {
    u32 ip = 0;
    Result rc = nifmGetCurrentIpAddress(&ip);
    char buf[32] = "0.0.0.0";
    if (R_SUCCEEDED(rc) && ip != 0) {
        struct in_addr addr {};
        addr.s_addr = ip;
        const char* s = inet_ntoa(addr);
        if (s) std::snprintf(buf, sizeof(buf), "%s", s);
    } else {
        u32 hostIp = static_cast<u32>(gethostid());
        if (hostIp != 0 && hostIp != 0x7F000001) {
            struct in_addr addr {};
            addr.s_addr = hostIp;
            const char* s = inet_ntoa(addr);
            if (s) std::snprintf(buf, sizeof(buf), "%s", s);
        }
    }
    std::lock_guard<std::mutex> lock(m_ipMutex);
    m_ipAddress = buf;
}

std::string WebServer::getIpAddress() const {
    std::lock_guard<std::mutex> lock(m_ipMutex);
    return m_ipAddress;
}

std::string WebServer::getUrl() const {
    std::string ip = getIpAddress();
    if (ip == "0.0.0.0" || ip.empty()) return "Wi-Fi not connected";
    return "http://" + ip + ":" + std::to_string(m_port);
}

bool WebServer::start(uint16_t port) {
    if (m_running.load()) return true;
    m_port = port;
    refreshIpAddress();

    m_serverFd = socket(AF_INET, SOCK_STREAM, 0);
    if (m_serverFd < 0) return false;

    int opt = 1;
    setsockopt(m_serverFd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(m_port);

    if (bind(m_serverFd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0) {
        close(m_serverFd);
        m_serverFd = -1;
        return false;
    }

    if (listen(m_serverFd, 16) < 0) {
        close(m_serverFd);
        m_serverFd = -1;
        return false;
    }

    m_running.store(true);
    m_workers.clear();
    for (int i = 0; i < 6; ++i) {
        m_workers.emplace_back(&WebServer::workerThreadFunc, this);
    }
    m_thread = std::thread(&WebServer::serverThreadFunc, this);
    return true;
}

void WebServer::stop() {
    if (!m_running.load()) return;
    m_running.store(false);
    if (m_serverFd >= 0) {
        shutdown(m_serverFd, SHUT_RDWR);
        close(m_serverFd);
        m_serverFd = -1;
    }
    if (m_thread.joinable()) {
        m_thread.join();
    }
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        while (!m_clientQueue.empty()) {
            close(m_clientQueue.front());
            m_clientQueue.pop_front();
        }
    }
    m_queueCv.notify_all();
    for (auto& w : m_workers) {
        if (w.joinable()) w.join();
    }
    m_workers.clear();
}

void WebServer::workerThreadFunc() {
    while (true) {
        int clientFd = -1;
        {
            std::unique_lock<std::mutex> lock(m_queueMutex);
            m_queueCv.wait(lock, [this]() {
                return !m_running.load() || !m_clientQueue.empty();
            });
            if (!m_running.load() && m_clientQueue.empty()) break;
            if (m_clientQueue.empty()) continue;
            clientFd = m_clientQueue.front();
            m_clientQueue.pop_front();
        }
        if (clientFd >= 0) {
            handleClient(clientFd);
            close(clientFd);
        }
    }
}

void WebServer::serverThreadFunc() {
    int ipRefreshTicks = 0;

    while (m_running.load()) {
        if (++ipRefreshTicks >= 15) {
            refreshIpAddress();
            ipRefreshTicks = 0;
        }

        if (m_serverFd < 0) break;

        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(m_serverFd, &rfds);

        struct timeval tv {};
        tv.tv_sec = 0;
        tv.tv_usec = 200000; // 200ms

        int ready = select(m_serverFd + 1, &rfds, nullptr, nullptr, &tv);
        if (ready <= 0) continue;

        struct sockaddr_in clientAddr {};
        socklen_t clientLen = sizeof(clientAddr);
        int clientFd = accept(m_serverFd, reinterpret_cast<struct sockaddr*>(&clientAddr), &clientLen);
        if (clientFd < 0) continue;

        struct timeval ioTimeout {};
        ioTimeout.tv_sec = 15;
        ioTimeout.tv_usec = 0;
        setsockopt(clientFd, SOL_SOCKET, SO_RCVTIMEO, &ioTimeout, sizeof(ioTimeout));
        setsockopt(clientFd, SOL_SOCKET, SO_SNDTIMEO, &ioTimeout, sizeof(ioTimeout));

        {
            std::lock_guard<std::mutex> lock(m_queueMutex);
            if (m_clientQueue.size() < 24) {
                m_clientQueue.push_back(clientFd);
                clientFd = -1;
            }
        }
        if (clientFd >= 0) {
            close(clientFd);
        } else {
            m_queueCv.notify_one();
        }
    }
}

void WebServer::sendAll(int fd, const void* data, size_t len) {
    const char* ptr = static_cast<const char*>(data);
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, ptr + sent, len - sent, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        sent += static_cast<size_t>(n);
    }
}

void WebServer::sendResponse(int fd, int statusCode, const char* statusText,
                             const char* contentType, const std::string& body) {
    std::ostringstream hdr;
    hdr << "HTTP/1.1 " << statusCode << " " << statusText << "\r\n"
        << "Content-Type: " << contentType << "\r\n"
        << "Content-Length: " << body.size() << "\r\n"
        << "Access-Control-Allow-Origin: *\r\n"
        << "Access-Control-Allow-Methods: GET, POST, PUT, DELETE, OPTIONS\r\n"
        << "Access-Control-Allow-Headers: Content-Type\r\n"
        << "Cache-Control: no-store\r\n"
        << "Connection: close\r\n\r\n";
    std::string h = hdr.str();
    sendAll(fd, h.data(), h.size());
    if (!body.empty()) {
        sendAll(fd, body.data(), body.size());
    }
}

void WebServer::sendJson(int fd, int statusCode, const std::string& jsonBody) {
    const char* txt = (statusCode == 200) ? "OK" :
                      (statusCode == 201) ? "Created" :
                      (statusCode == 400) ? "Bad Request" :
                      (statusCode == 404) ? "Not Found" : "Error";
    sendResponse(fd, statusCode, txt, "application/json; charset=utf-8", jsonBody);
}

std::string WebServer::urlDecode(const std::string& str) {
    std::string out;
    out.reserve(str.size());
    for (size_t i = 0; i < str.size(); ++i) {
        if (str[i] == '%' && i + 2 < str.size()) {
            char hex[3] = {str[i + 1], str[i + 2], '\0'};
            char* end = nullptr;
            long val = std::strtol(hex, &end, 16);
            if (end && *end == '\0') {
                out.push_back(static_cast<char>(val));
                i += 2;
                continue;
            }
        } else if (str[i] == '+') {
            out.push_back(' ');
            continue;
        }
        out.push_back(str[i]);
    }
    return out;
}

std::string WebServer::getQueryParam(const std::string& query, const std::string& key) {
    size_t pos = 0;
    while (pos < query.size()) {
        size_t amp = query.find('&', pos);
        if (amp == std::string::npos) amp = query.size();
        size_t eq = query.find('=', pos);
        if (eq != std::string::npos && eq < amp) {
            if (query.substr(pos, eq - pos) == key) {
                return urlDecode(query.substr(eq + 1, amp - eq - 1));
            }
        }
        pos = amp + 1;
    }
    return "";
}

bool WebServer::streamBodyToFile(int fd, const std::string& initialBytes,
                                 size_t contentLength, const std::string& destPath,
                                 size_t maxBytes) {
    if (contentLength == 0 || contentLength > maxBytes) return false;

    std::string tmpPath = destPath + ".uploading";
    FILE* fp = fopen(tmpPath.c_str(), "wb");
    if (!fp) return false;

    size_t written = 0;
    if (!initialBytes.empty()) {
        size_t toWrite = std::min(initialBytes.size(), contentLength);
        if (fwrite(initialBytes.data(), 1, toWrite, fp) != toWrite) {
            fclose(fp);
            unlink(tmpPath.c_str());
            return false;
        }
        written += toWrite;
    }

    std::vector<char> buf(16384);
    while (written < contentLength) {
        size_t want = std::min(buf.size(), contentLength - written);
        ssize_t n = recv(fd, buf.data(), want, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            fclose(fp);
            unlink(tmpPath.c_str());
            return false;
        }
        if (fwrite(buf.data(), 1, static_cast<size_t>(n), fp) != static_cast<size_t>(n)) {
            fclose(fp);
            unlink(tmpPath.c_str());
            return false;
        }
        written += static_cast<size_t>(n);
    }

    fflush(fp);
    fclose(fp);

    unlink(destPath.c_str());
    if (rename(tmpPath.c_str(), destPath.c_str()) != 0) {
        unlink(tmpPath.c_str());
        return false;
    }
    return true;
}

void WebServer::streamAudioFile(int fd, const std::string& filePath,
                                const std::string& rangeHeader, bool headOnly) {
    struct stat st {};
    if (stat(filePath.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
        sendResponse(fd, 404, "Not Found", "text/plain", "Track not found");
        return;
    }

    uint64_t totalSize = static_cast<uint64_t>(st.st_size);
    if (totalSize == 0) {
        sendResponse(fd, 404, "Not Found", "text/plain", "Empty track");
        return;
    }

    uint64_t startByte = 0;
    uint64_t endByte = totalSize - 1;
    bool isPartial = false;

    if (!rangeHeader.empty()) {
        std::string r = toLowerCopy(rangeHeader);
        size_t eq = r.find("bytes=");
        if (eq != std::string::npos) {
            std::string spec = r.substr(eq + 6);
            size_t comma = spec.find(',');
            if (comma != std::string::npos) spec = spec.substr(0, comma);
            size_t dash = spec.find('-');
            if (dash != std::string::npos) {
                std::string sStart = trimCopy(spec.substr(0, dash));
                std::string sEnd   = trimCopy(spec.substr(dash + 1));
                if (!sStart.empty()) {
                    startByte = std::strtoull(sStart.c_str(), nullptr, 10);
                    if (!sEnd.empty()) {
                        endByte = std::strtoull(sEnd.c_str(), nullptr, 10);
                    }
                    isPartial = true;
                } else if (!sEnd.empty()) {
                    // Suffix range: bytes=-N
                    uint64_t suffix = std::strtoull(sEnd.c_str(), nullptr, 10);
                    startByte = (suffix >= totalSize) ? 0 : (totalSize - suffix);
                    isPartial = true;
                }
            }
        }
    }

    if (startByte >= totalSize) {
        std::ostringstream hdr;
        hdr << "HTTP/1.1 416 Range Not Satisfiable\r\n"
            << "Content-Range: bytes */" << totalSize << "\r\n"
            << "Content-Length: 0\r\n"
            << "Connection: close\r\n\r\n";
        std::string h = hdr.str();
        sendAll(fd, h.data(), h.size());
        return;
    }
    if (endByte >= totalSize) endByte = totalSize - 1;
    if (endByte < startByte) endByte = startByte;
    uint64_t contentLen = (endByte - startByte) + 1;

    FILE* fp = fopen(filePath.c_str(), "rb");
    if (!fp) {
        sendResponse(fd, 404, "Not Found", "text/plain", "Cannot open track");
        return;
    }

    // Tune socket for long-lived Cast MP3 streaming:
    // Cast speakers (especially older Insignia units with small audio buffers) routinely pause
    // reading from TCP for 20-90+ seconds while playing buffered audio. Never abort on EAGAIN!
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
    int sndBuf = 65536;
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sndBuf, sizeof(sndBuf));
    struct timeval streamSndTv {};
    streamSndTv.tv_sec = 2;
    streamSndTv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &streamSndTv, sizeof(streamSndTv));

    std::ostringstream hdr;
    if (isPartial) {
        hdr << "HTTP/1.1 206 Partial Content\r\n"
            << "Content-Range: bytes " << startByte << "-" << endByte << "/" << totalSize << "\r\n";
    } else {
        hdr << "HTTP/1.1 200 OK\r\n";
    }
    hdr << "Content-Type: audio/mpeg\r\n"
        << "Accept-Ranges: bytes\r\n"
        << "Content-Length: " << contentLen << "\r\n"
        << "Access-Control-Allow-Origin: *\r\n"
        << "Connection: close\r\n\r\n";

    std::string h = hdr.str();
    sendAll(fd, h.data(), h.size());

    if (!headOnly) {
        size_t sl = filePath.find_last_of('/');
        std::string shortName = (sl != std::string::npos) ? filePath.substr(sl + 1) : filePath;
        m_cast.logEvent("HTTP STREAM start " + shortName +
                        " range=" + (rangeHeader.empty() ? "full" : rangeHeader) +
                        " bytes=" + std::to_string(startByte) + "-" + std::to_string(endByte) +
                        "/" + std::to_string(totalSize));
        if (startByte > 0) {
            fseeko(fp, static_cast<off_t>(startByte), SEEK_SET);
        }
        std::vector<char> buf(16384);
        uint64_t remaining = contentLen;
        uint64_t totalSent = 0;
        int stalledMs = 0;
        std::string endReason = "complete";
        constexpr int kMaxStallMs = 180000; // Wait up to 3 minutes during pause / full speaker buffer
#ifdef MSG_NOSIGNAL
        constexpr int kSendFlags = MSG_NOSIGNAL;
#else
        constexpr int kSendFlags = 0;
#endif
        while (remaining > 0 && m_running.load()) {
            size_t toRead = static_cast<size_t>(std::min<uint64_t>(buf.size(), remaining));
            size_t got = fread(buf.data(), 1, toRead, fp);
            if (got == 0) {
                endReason = "fread_eof";
                break;
            }

            size_t sent = 0;
            bool ok = true;
            while (sent < got && m_running.load()) {
                fd_set rfds, wfds;
                FD_ZERO(&rfds);
                FD_ZERO(&wfds);
                FD_SET(fd, &rfds);
                FD_SET(fd, &wfds);
                struct timeval tv {};
                tv.tv_sec = 0;
                tv.tv_usec = 500000; // 500ms poll

                int ready = select(fd + 1, &rfds, &wfds, nullptr, &tv);
                if (ready < 0) {
                    if (errno == EINTR) continue;
                    endReason = "select_err=" + std::to_string(errno);
                    ok = false;
                    break;
                }
                if (ready > 0 && FD_ISSET(fd, &rfds)) {
                    char peek = 0;
                    ssize_t pr = recv(fd, &peek, 1, MSG_PEEK);
                    if (pr == 0) {
                        endReason = "peer_closed";
                        ok = false;
                        break;
                    }
                    if (pr < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                        endReason = "peer_err=" + std::to_string(errno);
                        ok = false;
                        break;
                    }
                }
                if (ready == 0 || !FD_ISSET(fd, &wfds)) {
                    stalledMs += 500;
                    if (stalledMs >= kMaxStallMs) {
                        endReason = "stalled_180s";
                        ok = false;
                        break;
                    }
                    continue;
                }

                ssize_t n = send(fd, buf.data() + sent, got - sent, kSendFlags);
                if (n < 0) {
                    if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
                        stalledMs += 500;
                        if (stalledMs >= kMaxStallMs) {
                            endReason = "send_stalled";
                            ok = false;
                            break;
                        }
                        continue;
                    }
                    endReason = "send_err=" + std::to_string(errno);
                    ok = false;
                    break;
                }
                if (n == 0) {
                    endReason = "send_zero";
                    ok = false;
                    break;
                }
                sent += static_cast<size_t>(n);
                totalSent += static_cast<size_t>(n);
                stalledMs = 0;
            }
            if (!ok) break;
            remaining -= got;
        }
        m_cast.logEvent("HTTP STREAM end " + shortName +
                        " sent=" + std::to_string(totalSent) + "/" + std::to_string(contentLen) +
                        " reason=" + endReason);
    }

    fclose(fp);
}

void WebServer::handleClient(int clientFd) {
    std::string raw;
    raw.reserve(4096);
    char chunk[4096];
    size_t headerEnd = std::string::npos;

    while (headerEnd == std::string::npos && raw.size() < 32768) {
        ssize_t n = recv(clientFd, chunk, sizeof(chunk), 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return;
        raw.append(chunk, static_cast<size_t>(n));
        headerEnd = raw.find("\r\n\r\n");
    }
    if (headerEnd == std::string::npos) {
        sendJson(clientFd, 400, R"({"ok":false,"error":"Malformed HTTP headers"})");
        return;
    }

    std::string headerPart = raw.substr(0, headerEnd);
    std::string bodyInitial = raw.substr(headerEnd + 4);

    // Parse request line
    size_t lineEnd = headerPart.find("\r\n");
    std::string requestLine = headerPart.substr(0, lineEnd);
    std::istringstream rl(requestLine);
    std::string method, target, httpVer;
    rl >> method >> target >> httpVer;

    if (method == "OPTIONS") {
        sendResponse(clientFd, 204, "No Content", "text/plain", "");
        return;
    }

    // Parse headers
    size_t contentLength = 0;
    std::string rangeHeader;
    size_t pos = (lineEnd == std::string::npos) ? headerPart.size() : (lineEnd + 2);
    while (pos < headerPart.size()) {
        size_t next = headerPart.find("\r\n", pos);
        if (next == std::string::npos) next = headerPart.size();
        std::string line = headerPart.substr(pos, next - pos);
        size_t colon = line.find(':');
        if (colon != std::string::npos) {
            std::string k = toLowerCopy(trimCopy(line.substr(0, colon)));
            std::string v = trimCopy(line.substr(colon + 1));
            if (k == "content-length") {
                contentLength = static_cast<size_t>(std::strtoull(v.c_str(), nullptr, 10));
            } else if (k == "range") {
                rangeHeader = v;
            }
        }
        pos = next + 2;
    }

    // Split path & query
    std::string path = target;
    std::string query;
    size_t qPos = target.find('?');
    if (qPos != std::string::npos) {
        path = target.substr(0, qPos);
        query = target.substr(qPos + 1);
    }

    auto readSmallBody = [&]() -> std::string {
        std::string body = bodyInitial;
        if (contentLength > kMaxJsonBodyBytes) return "";
        while (body.size() < contentLength) {
            char b[4096];
            size_t want = std::min(sizeof(b), contentLength - body.size());
            ssize_t n = recv(clientFd, b, want, 0);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            body.append(b, static_cast<size_t>(n));
        }
        if (body.size() > contentLength) body.resize(contentLength);
        return body;
    };

    // Route 1: Embedded Web UI
    if (method == "GET" && (path == "/" || path == "/index.html")) {
        sendResponse(clientFd, 200, "OK", "text/html; charset=utf-8", kWebUiHtml);
        return;
    }

    // Route 2: GET /api/status
    if (method == "GET" && path == "/api/status") {
        PlayerSnapshot snap = m_cb.getPlayerSnapshot ? m_cb.getPlayerSnapshot() : PlayerSnapshot{};
        NfcReaderStatus nfc = m_nfc.getStatus();
        json res = {
            {"ok", true},
            {"ip", getIpAddress()},
            {"port", m_port},
            {"url", getUrl()},
            {"playlist_id", snap.playlist_id},
            {"playlist_name", snap.playlist_name},
            {"track_filename", snap.track_filename},
            {"track_title", snap.track_title},
            {"track_artist", snap.track_artist},
            {"track_index", snap.track_index},
            {"playing", snap.playing},
            {"paused", snap.paused},
            {"position_sec", snap.position_sec},
            {"duration_sec", snap.duration_sec},
            {"volume", snap.volume},
            {"repeat_mode", snap.repeat_mode},
            {"shuffle", snap.shuffle},
            {"pairing_active", snap.pairing_active},
            {"pairing_playlist_id", snap.pairing_playlist_id},
            {"pairing_label", snap.pairing_label},
            {"battery_percent", snap.battery_percent},
            {"battery_charging", snap.battery_charging},
            {"cast_active", snap.cast_active},
            {"cast_connected", snap.cast_connected},
            {"cast_device_name", snap.cast_device_name},
            {"cast_device_ip", snap.cast_device_ip},
            {"cast_status", snap.cast_status},
            {"screen_dimmed", snap.screen_dimmed},
            {"screen_mode", snap.screen_mode},
            {"playlist_count", m_library.getPlaylists().size()},
            {"card_count", m_library.getCards().size()},
            {"nfc", {
                {"initialized", nfc.initialized},
                {"nfc_enabled", nfc.nfc_enabled},
                {"has_system_nfc", nfc.has_system_nfc},
                {"device_count", nfc.device_count},
                {"tag_present", nfc.tag_present},
                {"last_uid", nfc.last_uid},
                {"last_ndef", nfc.last_ndef},
                {"last_tag_type", nfc.last_tag_type},
                {"status_message", nfc.status_message}
            }}
        };
        sendJson(clientFd, 200, res.dump());
        return;
    }

    // Route 3: GET /api/playlists
    if (method == "GET" && path == "/api/playlists") {
        auto playlists = m_library.getPlaylists();
        json arr = json::array();
        for (const auto& pl : playlists) {
            json tracks = json::array();
            for (const auto& t : pl.tracks) {
                tracks.push_back({
                    {"filename", t.filename},
                    {"title", t.title},
                    {"artist", t.artist},
                    {"duration_sec", t.duration_sec},
                    {"file_size", t.file_size}
                });
            }
            arr.push_back({
                {"id", pl.id},
                {"name", pl.name},
                {"color", pl.color},
                {"icon", pl.icon},
                {"cover_file", pl.cover_file},
                {"resume_track_index", pl.resume_track_index},
                {"resume_position_sec", pl.resume_position_sec},
                {"tracks", tracks}
            });
        }
        sendJson(clientFd, 200, json({{"ok", true}, {"playlists", arr}}).dump());
        return;
    }

    // Route 4: POST /api/playlists
    if (method == "POST" && path == "/api/playlists") {
        try {
            auto body = json::parse(readSmallBody());
            std::string name = body.value("name", std::string(""));
            std::string color = body.value("color", std::string("#FF7043"));
            std::string icon = body.value("icon", std::string("music"));
            std::string id = m_library.createPlaylist(name, color, icon);
            if (m_cb.onLibraryChanged) m_cb.onLibraryChanged();
            sendJson(clientFd, 201, json({{"ok", true}, {"id", id}}).dump());
        } catch (...) {
            sendJson(clientFd, 400, R"({"ok":false,"error":"Invalid JSON"})");
        }
        return;
    }

    // Sub-routes under /api/playlists/<id>/...
    auto segs = splitPath(path);
    if (segs.size() >= 3 && segs[0] == "api" && segs[1] == "playlists") {
        std::string plId = urlDecode(segs[2]);
        if (!isSafePathSegment(plId)) {
            sendJson(clientFd, 400, R"({"ok":false,"error":"Invalid playlist id"})");
            return;
        }

        // PUT /api/playlists/<id>
        if (segs.size() == 3 && method == "PUT") {
            try {
                auto body = json::parse(readSmallBody());
                bool ok = m_library.updatePlaylist(
                    plId,
                    body.value("name", std::string("")),
                    body.value("color", std::string("")),
                    body.value("icon", std::string("")));
                if (ok && m_cb.onLibraryChanged) m_cb.onLibraryChanged();
                sendJson(clientFd, ok ? 200 : 404, json({{"ok", ok}}).dump());
            } catch (...) {
                sendJson(clientFd, 400, R"({"ok":false,"error":"Invalid JSON"})");
            }
            return;
        }

        // DELETE /api/playlists/<id>
        if (segs.size() == 3 && method == "DELETE") {
            if (m_cb.beforeDeletePath) {
                m_cb.beforeDeletePath(m_library.getPlaylistDir(plId));
            }
            bool ok = m_library.deletePlaylist(plId);
            if (ok && m_cb.onLibraryChanged) m_cb.onLibraryChanged();
            sendJson(clientFd, ok ? 200 : 404, json({{"ok", ok}}).dump());
            return;
        }

        // POST /api/playlists/<id>/upload?filename=...
        if (segs.size() == 4 && segs[3] == "upload" && method == "POST") {
            auto plOpt = m_library.getPlaylistById(plId);
            if (!plOpt) {
                sendJson(clientFd, 404, R"({"ok":false,"error":"Playlist not found"})");
                return;
            }
            std::string rawName = getQueryParam(query, "filename");
            std::string safeName = Library::sanitizeFilename(rawName);
            if (!Library::isMp3Filename(safeName)) {
                safeName += ".mp3";
            }
            std::string destPath = m_library.getPlaylistDir(plId) + "/" + safeName;
            Library::ensureDirectory(m_library.getPlaylistDir(plId));

            bool ok = streamBodyToFile(clientFd, bodyInitial, contentLength, destPath, kMaxMp3Bytes);
            if (ok) {
                m_library.addTrackFile(plId, safeName);
                if (m_cb.onLibraryChanged) m_cb.onLibraryChanged();
                sendJson(clientFd, 200, json({{"ok", true}, {"filename", safeName}}).dump());
            } else {
                sendJson(clientFd, 400, R"({"ok":false,"error":"Upload failed"})");
            }
            return;
        }

        // POST /api/playlists/<id>/cover?ext=jpg|png
        if (segs.size() == 4 && segs[3] == "cover" && method == "POST") {
            auto plOpt = m_library.getPlaylistById(plId);
            if (!plOpt) {
                sendJson(clientFd, 404, R"({"ok":false,"error":"Playlist not found"})");
                return;
            }
            std::string ext = toLowerCopy(getQueryParam(query, "ext"));
            std::string fname = (ext == "png") ? "cover.png" : "cover.jpg";
            std::string destPath = m_library.getPlaylistDir(plId) + "/" + fname;
            bool ok = streamBodyToFile(clientFd, bodyInitial, contentLength, destPath, kMaxCoverBytes);
            if (ok) {
                m_library.setPlaylistCover(plId, fname);
                if (m_cb.onLibraryChanged) m_cb.onLibraryChanged();
                sendJson(clientFd, 200, json({{"ok", true}, {"cover_file", fname}}).dump());
            } else {
                sendJson(clientFd, 400, R"({"ok":false,"error":"Cover upload failed"})");
            }
            return;
        }

        // GET /api/playlists/<id>/cover
        if (segs.size() == 4 && segs[3] == "cover" && method == "GET") {
            auto plOpt = m_library.getPlaylistById(plId);
            if (!plOpt || plOpt->cover_file.empty()) {
                sendResponse(clientFd, 404, "Not Found", "text/plain", "No cover");
                return;
            }
            std::string coverPath = m_library.getCoverPath(*plOpt);
            std::ifstream f(coverPath, std::ios::binary);
            if (!f.is_open()) {
                sendResponse(clientFd, 404, "Not Found", "text/plain", "Missing cover");
                return;
            }
            std::ostringstream ss;
            ss << f.rdbuf();
            const char* mime = (toLowerCopy(plOpt->cover_file).rfind(".png") != std::string::npos)
                               ? "image/png" : "image/jpeg";
            sendResponse(clientFd, 200, "OK", mime, ss.str());
            return;
        }

        // POST /api/playlists/<id>/reorder
        if (segs.size() == 4 && segs[3] == "reorder" && method == "POST") {
            try {
                auto body = json::parse(readSmallBody());
                std::vector<std::string> order = body.value("tracks", std::vector<std::string>{});
                bool ok = m_library.reorderTracks(plId, order);
                if (ok && m_cb.onLibraryChanged) m_cb.onLibraryChanged();
                sendJson(clientFd, ok ? 200 : 404, json({{"ok", ok}}).dump());
            } catch (...) {
                sendJson(clientFd, 400, R"({"ok":false,"error":"Invalid JSON"})");
            }
            return;
        }

        // GET / HEAD /api/playlists/<id>/tracks/<filename> (MP3 streaming with Range support for Google Home Cast!)
        if (segs.size() == 5 && segs[3] == "tracks" && (method == "GET" || method == "HEAD")) {
            std::string fn = urlDecode(segs[4]);
            if (!isSafePathSegment(fn)) {
                sendJson(clientFd, 400, R"({"ok":false,"error":"Invalid filename"})");
                return;
            }
            std::string fullPath = m_library.getPlaylistDir(plId) + "/" + fn;
            streamAudioFile(clientFd, fullPath, rangeHeader, method == "HEAD");
            return;
        }

        // DELETE /api/playlists/<id>/tracks/<filename>
        if (segs.size() == 5 && segs[3] == "tracks" && method == "DELETE") {
            std::string fn = urlDecode(segs[4]);
            if (!isSafePathSegment(fn)) {
                sendJson(clientFd, 400, R"({"ok":false,"error":"Invalid filename"})");
                return;
            }
            if (m_cb.beforeDeletePath) {
                m_cb.beforeDeletePath(m_library.getPlaylistDir(plId) + "/" + fn);
            }
            bool ok = m_library.deleteTrack(plId, fn);
            if (ok && m_cb.onLibraryChanged) m_cb.onLibraryChanged();
            sendJson(clientFd, ok ? 200 : 404, json({{"ok", ok}}).dump());
            return;
        }
    }

    // Route 5: NFC Cards CRUD
    if (path == "/api/cards" && method == "GET") {
        auto cards = m_library.getCards();
        json arr = json::array();
        for (const auto& c : cards) {
            arr.push_back({
                {"uid", c.uid},
                {"playlist_id", c.playlist_id},
                {"label", c.label}
            });
        }
        sendJson(clientFd, 200, json({{"ok", true}, {"cards", arr}}).dump());
        return;
    }

    if (path == "/api/cards" && method == "POST") {
        try {
            auto body = json::parse(readSmallBody());
            std::string uid = body.value("uid", std::string(""));
            std::string plId = body.value("playlist_id", std::string(""));
            std::string label = body.value("label", std::string(""));
            bool ok = m_library.bindCard(uid, plId, label);
            if (ok && m_cb.onLibraryChanged) m_cb.onLibraryChanged();
            sendJson(clientFd, ok ? 200 : 400, json({{"ok", ok}}).dump());
        } catch (...) {
            sendJson(clientFd, 400, R"({"ok":false,"error":"Invalid JSON"})");
        }
        return;
    }

    if (segs.size() == 3 && segs[0] == "api" && segs[1] == "cards" && method == "DELETE") {
        std::string uid = urlDecode(segs[2]);
        bool ok = m_library.deleteCard(uid);
        if (ok && m_cb.onLibraryChanged) m_cb.onLibraryChanged();
        sendJson(clientFd, ok ? 200 : 404, json({{"ok", ok}}).dump());
        return;
    }

    // Route 6: Live NFC Pairing & Simulation
    if (path == "/api/nfc/pair" && method == "POST") {
        try {
            auto body = json::parse(readSmallBody());
            bool active = body.value("active", false);
            std::string plId = body.value("playlist_id", std::string(""));
            std::string label = body.value("label", std::string(""));
            if (m_cb.setPairingMode) m_cb.setPairingMode(active, plId, label);
            sendJson(clientFd, 200, R"({"ok":true})");
        } catch (...) {
            sendJson(clientFd, 400, R"({"ok":false,"error":"Invalid JSON"})");
        }
        return;
    }

    if (path == "/api/nfc/simulate" && method == "POST") {
        try {
            auto body = json::parse(readSmallBody());
            std::string uid = body.value("uid", std::string(""));
            std::string ndef = body.value("ndef", std::string(""));
            m_nfc.injectSimulatedTap(uid, ndef);
            sendJson(clientFd, 200, R"({"ok":true})");
        } catch (...) {
            sendJson(clientFd, 400, R"({"ok":false,"error":"Invalid JSON"})");
        }
        return;
    }

    // Route 7: Remote Player Control
    if (path == "/api/player/control" && method == "POST") {
        try {
            auto body = json::parse(readSmallBody());
            std::string action = body.value("action", std::string(""));
            if (action == "play" && m_cb.play) m_cb.play();
            else if (action == "pause" && m_cb.pause) m_cb.pause();
            else if (action == "toggle" && m_cb.togglePlayPause) m_cb.togglePlayPause();
            else if (action == "next" && m_cb.nextTrack) m_cb.nextTrack();
            else if (action == "prev" && m_cb.prevTrack) m_cb.prevTrack();
            else if (action == "seek" && m_cb.seekTo) m_cb.seekTo(body.value("value", 0.0));
            else if (action == "seek_rel" && m_cb.seekRelative) m_cb.seekRelative(body.value("value", 0.0));
            else if (action == "volume" && m_cb.setVolume) m_cb.setVolume(body.value("value", 0.85f));
            else if (action == "repeat" && m_cb.setRepeatMode) {
                int m = std::clamp(body.value("value", 1), 0, 2);
                m_cb.setRepeatMode(static_cast<RepeatMode>(m));
            } else if (action == "shuffle" && m_cb.setShuffle) {
                m_cb.setShuffle(body.value("value", false));
            } else if (action == "play_playlist" && m_cb.playPlaylist) {
                m_cb.playPlaylist(body.value("playlist_id", std::string("")));
            } else if (action == "toggle_dim" && m_cb.toggleScreenDim) {
                m_cb.toggleScreenDim();
            } else if (action == "rescan") {
                m_library.rescanDisk();
                if (m_cb.onLibraryChanged) m_cb.onLibraryChanged();
            }
            sendJson(clientFd, 200, R"({"ok":true})");
        } catch (...) {
            sendJson(clientFd, 400, R"({"ok":false,"error":"Invalid JSON"})");
        }
        return;
    }

    // Route 8: Google Home / Chromecast Discovery & Control
    if (path == "/api/cast/devices" && method == "GET") {
        CastStatus cst = m_cast.getStatus();
        auto devs = m_cast.getDevices();
        auto saved = m_library.getSavedCastDevices();

        // Ensure saved devices are always visible even before first mDNS scan
        for (const auto& sd : saved) {
            bool exists = std::any_of(devs.begin(), devs.end(), [&](const CastDevice& d) {
                return d.ip == sd.ip && d.port == sd.port;
            });
            if (!exists) {
                CastDevice d;
                d.id = sd.ip + ":" + std::to_string(sd.port);
                d.name = sd.name;
                d.model = "Saved Speaker";
                d.ip = sd.ip;
                d.port = sd.port;
                d.saved = true;
                devs.push_back(std::move(d));
            }
        }

        json arr = json::array();
        for (const auto& d : devs) {
            arr.push_back({
                {"id", d.id},
                {"name", d.name},
                {"model", d.model},
                {"ip", d.ip},
                {"port", d.port},
                {"is_group", d.is_group},
                {"saved", d.saved}
            });
        }
        json res = {
            {"ok", true},
            {"scanning", cst.scanning},
            {"connected", cst.connected},
            {"connecting", cst.connecting},
            {"active_name", cst.device_name},
            {"active_ip", cst.device_ip},
            {"status_message", cst.status_message},
            {"devices", arr}
        };
        sendJson(clientFd, 200, res.dump());
        return;
    }

    if (path == "/api/cast/scan" && method == "POST") {
        if (m_cb.scanCastDevices) m_cb.scanCastDevices();
        sendJson(clientFd, 200, R"({"ok":true})");
        return;
    }

    if (path == "/api/cast/log" && method == "GET") {
        auto lines = m_cast.getDebugLog();
        std::ostringstream oss;
        for (const auto& l : lines) oss << l << "\n";
        sendResponse(clientFd, 200, "OK", "text/plain; charset=utf-8", oss.str());
        return;
    }

    if (path == "/api/cast/log" && method == "DELETE") {
        m_cast.clearDebugLog();
        sendJson(clientFd, 200, R"({"ok":true})");
        return;
    }

    if (path == "/api/cast/connect" && method == "POST") {
        try {
            auto body = json::parse(readSmallBody());
            if (body.value("disconnect", false)) {
                if (m_cb.disconnectCast) m_cb.disconnectCast();
                sendJson(clientFd, 200, R"({"ok":true})");
                return;
            }
            CastDevice dev;
            dev.ip = body.value("ip", std::string(""));
            dev.port = static_cast<uint16_t>(std::clamp(body.value("port", 8009), 1, 65535));
            dev.name = body.value("name", dev.ip);
            if (dev.ip.empty()) {
                sendJson(clientFd, 400, R"({"ok":false,"error":"Missing speaker ip"})");
                return;
            }
            if (m_cb.connectCast) m_cb.connectCast(dev);
            sendJson(clientFd, 200, R"({"ok":true})");
        } catch (...) {
            sendJson(clientFd, 400, R"({"ok":false,"error":"Invalid JSON"})");
        }
        return;
    }

    if (path == "/api/cast/save" && method == "POST") {
        try {
            auto body = json::parse(readSmallBody());
            std::string name = body.value("name", std::string(""));
            std::string ip = body.value("ip", std::string(""));
            uint16_t port = static_cast<uint16_t>(std::clamp(body.value("port", 8009), 1, 65535));
            bool ok = m_library.saveCastDevice(name, ip, port);
            if (ok && m_cb.onLibraryChanged) m_cb.onLibraryChanged();
            sendJson(clientFd, ok ? 200 : 400, json({{"ok", ok}}).dump());
        } catch (...) {
            sendJson(clientFd, 400, R"({"ok":false,"error":"Invalid JSON"})");
        }
        return;
    }

    if (segs.size() == 4 && segs[0] == "api" && segs[1] == "cast" && segs[2] == "saved" && method == "DELETE") {
        std::string ip = urlDecode(segs[3]);
        bool ok = m_library.deleteSavedCastDevice(ip);
        if (ok && m_cb.onLibraryChanged) m_cb.onLibraryChanged();
        sendJson(clientFd, ok ? 200 : 404, json({{"ok", ok}}).dump());
        return;
    }

    // Route 9: Switch-to-Switch Wi-Fi Sync
    if (path == "/api/sync/status" && method == "GET") {
        SyncProgress p = m_sync.getProgress();
        auto peers = m_sync.getPeers();
        json peerArr = json::array();
        for (const auto& pr : peers) {
            peerArr.push_back({
                {"ip", pr.ip},
                {"port", pr.port},
                {"playlist_count", pr.playlist_count},
                {"card_count", pr.card_count},
                {"saved", pr.saved}
            });
        }
        json res = {
            {"ok", true},
            {"self_ip", getIpAddress()},
            {"last_sync_ip", m_library.getSettings().last_sync_ip},
            {"syncing", p.syncing},
            {"scanning", p.scanning},
            {"succeeded", p.succeeded},
            {"failed", p.failed},
            {"mode", p.mode == SyncMode::Mirror ? "mirror" : "merge"},
            {"peer_ip", p.peer_ip},
            {"peer_port", p.peer_port},
            {"completed_items", p.completed_items},
            {"total_items", p.total_items},
            {"playlists_synced", p.playlists_synced},
            {"tracks_downloaded", p.tracks_downloaded},
            {"tracks_skipped", p.tracks_skipped},
            {"covers_downloaded", p.covers_downloaded},
            {"cards_synced", p.cards_synced},
            {"current_item", p.current_item},
            {"status_message", p.status_message},
            {"error_message", p.error_message},
            {"peers", peerArr}
        };
        sendJson(clientFd, 200, res.dump());
        return;
    }

    if (path == "/api/sync/scan" && method == "POST") {
        if (m_cb.scanSyncPeers) m_cb.scanSyncPeers();
        sendJson(clientFd, 200, R"({"ok":true})");
        return;
    }

    if (path == "/api/sync/start" && method == "POST") {
        try {
            auto body = json::parse(readSmallBody());
            std::string ip = body.value("ip", std::string(""));
            uint16_t port = static_cast<uint16_t>(std::clamp(body.value("port", 8080), 1, 65535));
            std::string modeStr = toLowerCopy(body.value("mode", std::string("merge")));
            SyncMode mode = (modeStr == "mirror") ? SyncMode::Mirror : SyncMode::Merge;
            if (ip.empty()) {
                sendJson(clientFd, 400, R"({"ok":false,"error":"Missing source Switch IP"})");
                return;
            }
            if (m_cb.startSyncFromPeer) m_cb.startSyncFromPeer(ip, port, mode);
            sendJson(clientFd, 200, R"({"ok":true})");
        } catch (...) {
            sendJson(clientFd, 400, R"({"ok":false,"error":"Invalid JSON"})");
        }
        return;
    }

    if (path == "/api/sync/cancel" && method == "POST") {
        if (m_cb.cancelSync) m_cb.cancelSync();
        sendJson(clientFd, 200, R"({"ok":true})");
        return;
    }

    // Route 10: Wake-Up Alarm Clock
    if (path == "/api/alarm" && method == "GET") {
        AlarmConfig a = m_library.getSettings().alarm;
        json res = {
            {"ok", true},
            {"enabled", a.enabled},
            {"hour24", a.hour24},
            {"minute", a.minute},
            {"repeat", a.repeat},
            {"days_mask", static_cast<int>(a.days_mask & 0x7F)},
            {"playlist_id", a.playlist_id},
            {"volume", a.volume},
            {"time_12h", formatAlarmTime12h(a.hour24, a.minute)},
            {"schedule_text", formatAlarmSchedule(a)}
        };
        sendJson(clientFd, 200, res.dump());
        return;
    }

    if (path == "/api/alarm" && method == "POST") {
        try {
            auto body = json::parse(readSmallBody());
            AlarmConfig a = m_library.getSettings().alarm;
            if (body.contains("enabled"))     a.enabled = body["enabled"].get<bool>();
            if (body.contains("hour24"))      a.hour24 = std::clamp(body["hour24"].get<int>(), 0, 23);
            if (body.contains("minute"))      a.minute = std::clamp(body["minute"].get<int>(), 0, 59);
            if (body.contains("repeat"))      a.repeat = body["repeat"].get<bool>();
            if (body.contains("days_mask"))   a.days_mask = static_cast<uint8_t>(body["days_mask"].get<int>() & 0x7F);
            if (body.contains("playlist_id")) a.playlist_id = body["playlist_id"].get<std::string>();
            if (body.contains("volume"))      a.volume = std::clamp(body["volume"].get<float>(), 0.10f, 1.0f);
            m_library.setAlarmConfig(a);
            if (m_cb.setAlarmConfig) m_cb.setAlarmConfig(a);
            json res = {
                {"ok", true},
                {"enabled", a.enabled},
                {"time_12h", formatAlarmTime12h(a.hour24, a.minute)},
                {"schedule_text", formatAlarmSchedule(a)}
            };
            sendJson(clientFd, 200, res.dump());
        } catch (...) {
            sendJson(clientFd, 400, R"({"ok":false,"error":"Invalid alarm JSON"})");
        }
        return;
    }

    if (path == "/api/alarm/test" && method == "POST") {
        if (m_cb.testAlarm) m_cb.testAlarm();
        sendJson(clientFd, 200, R"({"ok":true})");
        return;
    }

    // Route 11: Weather (Open-Meteo)
    if (path == "/api/weather" && method == "GET") {
        WeatherConfig wc = m_library.getSettings().weather;
        WeatherStatus ws = m_cb.getWeatherStatus ? m_cb.getWeatherStatus() : WeatherStatus{};
        json res = {
            {"ok", true},
            {"zip_code", wc.zip_code},
            {"location_name", ws.location_name.empty() ? wc.location_name : ws.location_name},
            {"use_celsius", wc.use_celsius},
            {"valid", ws.valid},
            {"fetching", ws.fetching},
            {"temp", ws.temp},
            {"temp_high", ws.temp_high},
            {"temp_low", ws.temp_low},
            {"weather_code", ws.weather_code},
            {"condition_text", ws.condition_text},
            {"status_message", ws.status_message}
        };
        sendJson(clientFd, 200, res.dump());
        return;
    }

    if (path == "/api/weather" && method == "POST") {
        try {
            auto body = json::parse(readSmallBody());
            WeatherConfig wc = m_library.getSettings().weather;
            if (body.contains("zip_code")) {
                std::string nextZip = trimCopy(body["zip_code"].get<std::string>());
                if (nextZip != wc.zip_code) {
                    wc.zip_code = nextZip;
                    wc.has_coords = false;
                    wc.location_name.clear();
                }
            }
            if (body.contains("use_celsius")) {
                wc.use_celsius = body["use_celsius"].get<bool>();
            }
            m_library.setWeatherConfig(wc);
            if (m_cb.setWeatherConfig) m_cb.setWeatherConfig(wc);
            sendJson(clientFd, 200, R"({"ok":true})");
        } catch (...) {
            sendJson(clientFd, 400, R"({"ok":false,"error":"Invalid weather JSON"})");
        }
        return;
    }

    if (path == "/api/weather/refresh" && method == "POST") {
        if (m_cb.refreshWeather) m_cb.refreshWeather();
        sendJson(clientFd, 200, R"({"ok":true})");
        return;
    }

    sendResponse(clientFd, 404, "Not Found", "application/json", R"({"ok":false,"error":"Route not found"})");
}
