#include "cast_client.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <memory>
#include <optional>

#include "json.hpp"

#ifdef __SWITCH__
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>
#endif

using json = nlohmann::json;

namespace {

constexpr const char* kNsConnection = "urn:x-cast:com.google.cast.tp.connection";
constexpr const char* kNsHeartbeat  = "urn:x-cast:com.google.cast.tp.heartbeat";
constexpr const char* kNsReceiver   = "urn:x-cast:com.google.cast.receiver";
constexpr const char* kNsMedia      = "urn:x-cast:com.google.cast.media";
constexpr const char* kDefaultMediaReceiverAppId = "CC1AD845";

void appendVarint(std::vector<uint8_t>& out, uint64_t val) {
    while (val >= 0x80) {
        out.push_back(static_cast<uint8_t>((val & 0x7F) | 0x80));
        val >>= 7;
    }
    out.push_back(static_cast<uint8_t>(val));
}

bool readVarint(const uint8_t* data, size_t len, size_t& pos, uint64_t& out) {
    out = 0;
    unsigned shift = 0;
    while (pos < len && shift < 64) {
        uint8_t b = data[pos++];
        out |= static_cast<uint64_t>(b & 0x7F) << shift;
        if ((b & 0x80) == 0) return true;
        shift += 7;
    }
    return false;
}

void appendStringField(std::vector<uint8_t>& out, uint32_t fieldNum, const std::string& val) {
    appendVarint(out, (static_cast<uint64_t>(fieldNum) << 3) | 2ULL);
    appendVarint(out, val.size());
    out.insert(out.end(), val.begin(), val.end());
}

void appendVarintField(std::vector<uint8_t>& out, uint32_t fieldNum, uint64_t val) {
    appendVarint(out, (static_cast<uint64_t>(fieldNum) << 3) | 0ULL);
    appendVarint(out, val);
}

// Safely decode a DNS wire-format name with compression pointer support and loop protection
bool readDnsName(const uint8_t* pkt, size_t pktLen, size_t& offset, std::string& outName) {
    outName.clear();
    size_t pos = offset;
    bool jumped = false;
    int jumps = 0;

    while (pos < pktLen) {
        uint8_t labelLen = pkt[pos];
        if (labelLen == 0) {
            if (!jumped) offset = pos + 1;
            return true;
        }
        if ((labelLen & 0xC0) == 0xC0) {
            if (pos + 1 >= pktLen) return false;
            uint16_t ptr = static_cast<uint16_t>(((labelLen & 0x3F) << 8) | pkt[pos + 1]);
            if (ptr >= pktLen || ++jumps > 16) return false;
            if (!jumped) {
                offset = pos + 2;
                jumped = true;
            }
            pos = ptr;
            continue;
        }
        if ((labelLen & 0xC0) != 0) return false;
        ++pos;
        if (pos + labelLen > pktLen) return false;
        if (!outName.empty()) outName.push_back('.');
        outName.append(reinterpret_cast<const char*>(pkt + pos), labelLen);
        pos += labelLen;
    }
    return false;
}

std::string toLowerStr(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

#ifdef __SWITCH__
struct SocketBioCtx {
    int fd = -1;
    int recvTimeoutMs = 150;
};

int bioSendCb(void* ctx, const unsigned char* buf, size_t len) {
    auto* bio = static_cast<SocketBioCtx*>(ctx);
    if (!bio || bio->fd < 0) return MBEDTLS_ERR_NET_INVALID_CONTEXT;
    ssize_t ret = send(bio->fd, buf, len, 0);
    if (ret < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            return MBEDTLS_ERR_SSL_WANT_WRITE;
        }
        return MBEDTLS_ERR_NET_SEND_FAILED;
    }
    return static_cast<int>(ret);
}

int bioRecvTimeoutCb(void* ctx, unsigned char* buf, size_t len, uint32_t timeoutMs) {
    auto* bio = static_cast<SocketBioCtx*>(ctx);
    if (!bio || bio->fd < 0) return MBEDTLS_ERR_NET_INVALID_CONTEXT;

    uint32_t waitMs = (timeoutMs > 0) ? timeoutMs : static_cast<uint32_t>(bio->recvTimeoutMs);
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(bio->fd, &rfds);

    struct timeval tv {};
    tv.tv_sec = static_cast<long>(waitMs / 1000);
    tv.tv_usec = static_cast<long>((waitMs % 1000) * 1000);

    int ready = select(bio->fd + 1, &rfds, nullptr, nullptr, &tv);
    if (ready == 0) {
        return MBEDTLS_ERR_SSL_TIMEOUT;
    }
    if (ready < 0) {
        if (errno == EINTR) return MBEDTLS_ERR_SSL_WANT_READ;
        return MBEDTLS_ERR_NET_RECV_FAILED;
    }

    ssize_t ret = recv(bio->fd, buf, len, 0);
    if (ret < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            return MBEDTLS_ERR_SSL_WANT_READ;
        }
        return MBEDTLS_ERR_NET_RECV_FAILED;
    }
    if (ret == 0) {
        return MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY;
    }
    return static_cast<int>(ret);
}

int bioRecvCb(void* ctx, unsigned char* buf, size_t len) {
    return bioRecvTimeoutCb(ctx, buf, len, 150);
}

int connectTcpWithTimeout(const std::string& ip, uint16_t port, int timeoutMs) {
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
    return fd;
}

bool sslWriteAll(mbedtls_ssl_context* ssl, const uint8_t* data, size_t len) {
    size_t written = 0;
    int retries = 0;
    while (written < len) {
        int r = mbedtls_ssl_write(ssl, data + written, len - written);
        if (r > 0) {
            written += static_cast<size_t>(r);
            retries = 0;
        } else if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) {
            if (++retries > 50) return false;
            usleep(10000);
        } else {
            return false;
        }
    }
    return true;
}

// Returns: 1 = message read, 0 = timeout (no message yet), -1 = fatal error / disconnect
int sslReadCastMessage(mbedtls_ssl_context* ssl, CastMessage& outMsg) {
    uint8_t lenBuf[4] = {};
    size_t got = 0;
    while (got < 4) {
        int r = mbedtls_ssl_read(ssl, lenBuf + got, 4 - got);
        if (r > 0) {
            got += static_cast<size_t>(r);
        } else if (r == MBEDTLS_ERR_SSL_TIMEOUT) {
            if (got == 0) return 0; // Idle timeout
            continue;
        } else if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) {
            if (got == 0) return 0;
            continue;
        } else {
            return -1;
        }
    }

    uint32_t msgLen = (static_cast<uint32_t>(lenBuf[0]) << 24) |
                      (static_cast<uint32_t>(lenBuf[1]) << 16) |
                      (static_cast<uint32_t>(lenBuf[2]) << 8) |
                      static_cast<uint32_t>(lenBuf[3]);
    if (msgLen == 0 || msgLen > 256 * 1024) {
        return -1;
    }

    std::vector<uint8_t> body(msgLen);
    size_t bodyGot = 0;
    int timeouts = 0;
    while (bodyGot < msgLen) {
        int r = mbedtls_ssl_read(ssl, body.data() + bodyGot, msgLen - bodyGot);
        if (r > 0) {
            bodyGot += static_cast<size_t>(r);
            timeouts = 0;
        } else if (r == MBEDTLS_ERR_SSL_TIMEOUT || r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) {
            if (++timeouts > 20) return -1;
        } else {
            return -1;
        }
    }

    return CastClient::decodeCastMessage(body.data(), body.size(), outMsg) ? 1 : -1;
}
#endif

} // namespace

CastClient::~CastClient() {
    disconnect();
    if (m_scanThread.joinable()) {
        m_scanThread.join();
    }
}

uint64_t CastClient::nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

std::vector<uint8_t> CastClient::buildMdnsQueryPacket(const std::string& serviceName) {
    std::vector<uint8_t> pkt = {
        0x00, 0x00, // Transaction ID
        0x00, 0x00, // Standard query flags
        0x00, 0x01, // QDCOUNT = 1
        0x00, 0x00, // ANCOUNT = 0
        0x00, 0x00, // NSCOUNT = 0
        0x00, 0x00  // ARCOUNT = 0
    };

    size_t start = 0;
    while (start < serviceName.size()) {
        size_t dot = serviceName.find('.', start);
        if (dot == std::string::npos) dot = serviceName.size();
        size_t len = dot - start;
        if (len > 0 && len <= 63) {
            pkt.push_back(static_cast<uint8_t>(len));
            pkt.insert(pkt.end(), serviceName.begin() + static_cast<ptrdiff_t>(start),
                       serviceName.begin() + static_cast<ptrdiff_t>(dot));
        }
        if (dot == serviceName.size()) break;
        start = dot + 1;
    }
    pkt.push_back(0x00); // Root label

    // QTYPE = PTR (12), QCLASS = IN (1) | QU unicast-response bit (0x8000)
    pkt.push_back(0x00);
    pkt.push_back(0x0C);
    pkt.push_back(0x80);
    pkt.push_back(0x01);
    return pkt;
}

std::vector<CastDevice> CastClient::parseMdnsResponsePacket(const uint8_t* data, size_t len) {
    std::vector<CastDevice> out;
    if (!data || len < 12) return out;

    uint16_t qdCount = static_cast<uint16_t>((data[4] << 8) | data[5]);
    uint16_t anCount = static_cast<uint16_t>((data[6] << 8) | data[7]);
    uint16_t nsCount = static_cast<uint16_t>((data[8] << 8) | data[9]);
    uint16_t arCount = static_cast<uint16_t>((data[10] << 8) | data[11]);

    size_t pos = 12;
    for (uint16_t i = 0; i < qdCount; ++i) {
        std::string qname;
        if (!readDnsName(data, len, pos, qname)) return out;
        if (pos + 4 > len) return out;
        pos += 4;
    }

    struct PartialService {
        std::string instance;
        std::string targetHost;
        uint16_t port = 0;
        std::string friendlyName;
        std::string model;
        std::string id;
    };

    std::map<std::string, PartialService> services;
    std::map<std::string, std::string> hostToIp;

    uint32_t totalRR = static_cast<uint32_t>(anCount) + nsCount + arCount;
    for (uint32_t i = 0; i < totalRR && pos < len; ++i) {
        std::string rrName;
        if (!readDnsName(data, len, pos, rrName)) break;
        if (pos + 10 > len) break;

        uint16_t rrType = static_cast<uint16_t>((data[pos] << 8) | data[pos + 1]);
        uint16_t rdLen  = static_cast<uint16_t>((data[pos + 8] << 8) | data[pos + 9]);
        pos += 10;
        if (pos + rdLen > len) break;

        size_t rdataStart = pos;
        std::string key = toLowerStr(rrName);

        if (rrType == 12) {
            // PTR
            size_t tmp = rdataStart;
            std::string inst;
            if (readDnsName(data, len, tmp, inst) && !inst.empty()) {
                std::string ikey = toLowerStr(inst);
                services[ikey].instance = inst;
            }
        } else if (rrType == 33 && rdLen >= 6) {
            // SRV: priority(2), weight(2), port(2), target(name)
            uint16_t port = static_cast<uint16_t>((data[rdataStart + 4] << 8) | data[rdataStart + 5]);
            size_t tmp = rdataStart + 6;
            std::string target;
            if (readDnsName(data, len, tmp, target)) {
                auto& s = services[key];
                if (s.instance.empty()) s.instance = rrName;
                s.port = port;
                s.targetHost = toLowerStr(target);
            }
        } else if (rrType == 16) {
            // TXT: length-prefixed key=value strings
            auto& s = services[key];
            if (s.instance.empty()) s.instance = rrName;
            size_t tpos = rdataStart;
            size_t tend = rdataStart + rdLen;
            while (tpos < tend) {
                uint8_t slen = data[tpos++];
                if (tpos + slen > tend) break;
                std::string kv(reinterpret_cast<const char*>(data + tpos), slen);
                tpos += slen;
                size_t eq = kv.find('=');
                if (eq != std::string::npos) {
                    std::string k = kv.substr(0, eq);
                    std::string v = kv.substr(eq + 1);
                    if (k == "fn") s.friendlyName = v;
                    else if (k == "md") s.model = v;
                    else if (k == "id") s.id = v;
                }
            }
        } else if (rrType == 1 && rdLen == 4) {
            // A record: IPv4
            char ipBuf[32];
            std::snprintf(ipBuf, sizeof(ipBuf), "%u.%u.%u.%u",
                          data[rdataStart], data[rdataStart + 1],
                          data[rdataStart + 2], data[rdataStart + 3]);
            hostToIp[key] = ipBuf;
        }

        pos = rdataStart + rdLen;
    }

    for (const auto& kv : services) {
        const auto& s = kv.second;
        if (s.port == 0 || s.targetHost.empty()) continue;
        auto ipIt = hostToIp.find(s.targetHost);
        if (ipIt == hostToIp.end() || ipIt->second.empty()) continue;

        CastDevice dev;
        dev.id = !s.id.empty() ? s.id : (ipIt->second + ":" + std::to_string(s.port));
        dev.name = !s.friendlyName.empty() ? s.friendlyName : s.instance;
        dev.model = !s.model.empty() ? s.model : "Google Cast";
        dev.ip = ipIt->second;
        dev.port = s.port;
        dev.is_group = (toLowerStr(dev.model).find("group") != std::string::npos);
        out.push_back(std::move(dev));
    }

    return out;
}

std::vector<uint8_t> CastClient::encodeCastMessage(const CastMessage& msg) {
    std::vector<uint8_t> body;
    body.reserve(msg.source_id.size() + msg.destination_id.size() + msg.ns.size() + msg.payload_utf8.size() + 24);
    appendVarintField(body, 1, 0); // protocol_version = CASTV2_1_0 (0)
    appendStringField(body, 2, msg.source_id);
    appendStringField(body, 3, msg.destination_id);
    appendStringField(body, 4, msg.ns);
    appendVarintField(body, 5, 0); // payload_type = STRING (0)
    appendStringField(body, 6, msg.payload_utf8);

    std::vector<uint8_t> framed;
    framed.reserve(4 + body.size());
    uint32_t sz = static_cast<uint32_t>(body.size());
    framed.push_back(static_cast<uint8_t>((sz >> 24) & 0xFF));
    framed.push_back(static_cast<uint8_t>((sz >> 16) & 0xFF));
    framed.push_back(static_cast<uint8_t>((sz >> 8) & 0xFF));
    framed.push_back(static_cast<uint8_t>(sz & 0xFF));
    framed.insert(framed.end(), body.begin(), body.end());
    return framed;
}

bool CastClient::decodeCastMessage(const uint8_t* data, size_t len, CastMessage& outMsg) {
    outMsg = CastMessage{};
    size_t pos = 0;
    while (pos < len) {
        uint64_t tag = 0;
        if (!readVarint(data, len, pos, tag)) return false;
        uint32_t fieldNum = static_cast<uint32_t>(tag >> 3);
        uint32_t wireType = static_cast<uint32_t>(tag & 0x07);

        if (wireType == 0) {
            uint64_t v = 0;
            if (!readVarint(data, len, pos, v)) return false;
        } else if (wireType == 2) {
            uint64_t slen = 0;
            if (!readVarint(data, len, pos, slen)) return false;
            if (pos + slen > len) return false;
            std::string val(reinterpret_cast<const char*>(data + pos), static_cast<size_t>(slen));
            pos += static_cast<size_t>(slen);
            if (fieldNum == 2) outMsg.source_id = std::move(val);
            else if (fieldNum == 3) outMsg.destination_id = std::move(val);
            else if (fieldNum == 4) outMsg.ns = std::move(val);
            else if (fieldNum == 6) outMsg.payload_utf8 = std::move(val);
        } else if (wireType == 1) {
            if (pos + 8 > len) return false;
            pos += 8;
        } else if (wireType == 5) {
            if (pos + 4 > len) return false;
            pos += 4;
        } else {
            return false;
        }
    }
    return !outMsg.ns.empty();
}

void CastClient::startScan(const std::vector<CastDevice>& savedDevices) {
    if (m_scanning.exchange(true)) return;
    if (m_scanThread.joinable()) {
        m_scanThread.join();
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_status.scanning = true;
    }
    m_scanThread = std::thread(&CastClient::scanThreadFunc, this, savedDevices);
}

std::vector<CastDevice> CastClient::getDevices() const {
    std::lock_guard<std::mutex> lock(m_devicesMutex);
    return m_devices;
}

void CastClient::scanThreadFunc(std::vector<CastDevice> savedDevices) {
    std::vector<CastDevice> found;

    auto addOrMerge = [&](const CastDevice& dev) {
        for (auto& existing : found) {
            if (existing.ip == dev.ip && existing.port == dev.port) {
                if (existing.saved && !dev.saved) {
                    existing.name = dev.name;
                    existing.model = dev.model;
                    existing.is_group = dev.is_group;
                }
                return;
            }
        }
        found.push_back(dev);
    };

    for (auto d : savedDevices) {
        d.saved = true;
        addOrMerge(d);
    }

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd >= 0) {
        int reuse = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

        struct sockaddr_in bindAddr {};
        bindAddr.sin_family = AF_INET;
        bindAddr.sin_addr.s_addr = INADDR_ANY;
        bindAddr.sin_port = 0; // Ephemeral port for unicast QU replies
        bind(fd, reinterpret_cast<struct sockaddr*>(&bindAddr), sizeof(bindAddr));

        struct sockaddr_in mdnsAddr {};
        mdnsAddr.sin_family = AF_INET;
        mdnsAddr.sin_port = htons(5353);
        inet_pton(AF_INET, "224.0.0.251", &mdnsAddr.sin_addr);

        auto query = buildMdnsQueryPacket("_googlecast._tcp.local");
        sendto(fd, query.data(), query.size(), 0,
               reinterpret_cast<struct sockaddr*>(&mdnsAddr), sizeof(mdnsAddr));

        uint64_t startMs = nowMs();
        bool sentSecond = false;
        uint8_t buf[4096];

        while (nowMs() - startMs < 1800) {
            if (!sentSecond && (nowMs() - startMs >= 350)) {
                sendto(fd, query.data(), query.size(), 0,
                       reinterpret_cast<struct sockaddr*>(&mdnsAddr), sizeof(mdnsAddr));
                sentSecond = true;
            }

            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(fd, &rfds);
            struct timeval tv {};
            tv.tv_sec = 0;
            tv.tv_usec = 150000;

            int ready = select(fd + 1, &rfds, nullptr, nullptr, &tv);
            if (ready > 0) {
                struct sockaddr_in srcAddr {};
                socklen_t srcLen = sizeof(srcAddr);
                ssize_t n = recvfrom(fd, buf, sizeof(buf), 0,
                                     reinterpret_cast<struct sockaddr*>(&srcAddr), &srcLen);
                if (n > 12) {
                    auto parsed = parseMdnsResponsePacket(buf, static_cast<size_t>(n));
                    for (auto& d : parsed) {
                        addOrMerge(d);
                    }
                }
            }
        }
        close(fd);
    }

    // Sort: groups & discovered speakers alphabetically
    std::sort(found.begin(), found.end(), [](const CastDevice& a, const CastDevice& b) {
        return toLowerStr(a.name) < toLowerStr(b.name);
    });

    {
        std::lock_guard<std::mutex> lock(m_devicesMutex);
        m_devices = std::move(found);
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_status.scanning = false;
    }
    m_scanning.store(false);
}

bool CastClient::connect(const CastDevice& device) {
    if (device.ip.empty()) return false;
    disconnect();

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_cmdQueue.clear();
        m_trackFinished = false;
        m_status.connected = false;
        m_status.connecting = true;
        m_status.app_ready = false;
        m_status.loaded = false;
        m_status.playing = false;
        m_status.paused = false;
        m_status.buffering = false;
        m_status.position_sec = 0.0;
        m_status.duration_sec = 0.0;
        m_status.device_name = device.name.empty() ? device.ip : device.name;
        m_status.device_ip = device.ip;
        m_status.device_port = device.port > 0 ? device.port : 8009;
        m_status.status_message = "Connecting to " + m_status.device_name + "...";
    }

    m_sessionRunning.store(true);
    m_sessionThread = std::thread(&CastClient::castThreadFunc, this, device);
    return true;
}

void CastClient::disconnect() {
    m_sessionRunning.store(false);
    if (m_sessionThread.joinable()) {
        m_sessionThread.join();
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    m_cmdQueue.clear();
    m_trackFinished = false;
    m_status.connected = false;
    m_status.connecting = false;
    m_status.app_ready = false;
    m_status.loaded = false;
    m_status.playing = false;
    m_status.paused = false;
    m_status.buffering = false;
    m_status.position_sec = 0.0;
    m_status.duration_sec = 0.0;
    m_status.device_name.clear();
    m_status.device_ip.clear();
    m_status.status_message = "Switch Speakers";
}

void CastClient::loadMedia(const CastMediaRequest& req) {
    std::lock_guard<std::mutex> lock(m_mutex);
    Command cmd;
    cmd.type = CmdType::LoadMedia;
    cmd.media = req;
    m_cmdQueue.push_back(std::move(cmd));
    m_trackFinished = false;
    m_status.buffering = true;
    m_status.position_sec = req.start_sec;
    m_lastReportedPosSec = req.start_sec;
    m_lastMediaPosUpdateMs = nowMs();
}

void CastClient::play() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_cmdQueue.push_back({CmdType::Play, {}, 0.0});
}

void CastClient::pause() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_cmdQueue.push_back({CmdType::Pause, {}, 0.0});
}

void CastClient::togglePlayPause() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_status.playing) {
        m_cmdQueue.push_back({CmdType::Pause, {}, 0.0});
    } else {
        m_cmdQueue.push_back({CmdType::Play, {}, 0.0});
    }
}

void CastClient::seekTo(double seconds) {
    std::lock_guard<std::mutex> lock(m_mutex);
    double clamped = std::max(0.0, seconds);
    if (m_status.duration_sec > 0.0) {
        clamped = std::min(clamped, std::max(0.0, m_status.duration_sec - 0.5));
    }
    m_cmdQueue.push_back({CmdType::Seek, {}, clamped});
    m_lastReportedPosSec = clamped;
    m_lastMediaPosUpdateMs = nowMs();
    m_status.position_sec = clamped;
}

void CastClient::seekRelative(double deltaSeconds) {
    double cur = getStatus().position_sec;
    seekTo(cur + deltaSeconds);
}

void CastClient::stopMedia() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_cmdQueue.push_back({CmdType::StopMedia, {}, 0.0});
}

void CastClient::setVolume(float level) {
    std::lock_guard<std::mutex> lock(m_mutex);
    float clamped = std::clamp(level, 0.0f, 1.0f);
    m_status.volume = clamped;
    m_cmdQueue.push_back({CmdType::SetVolume, {}, static_cast<double>(clamped)});
}

CastStatus CastClient::getStatus() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    CastStatus st = m_status;
    if (st.playing && m_lastMediaPosUpdateMs > 0) {
        double elapsed = static_cast<double>(nowMs() - m_lastMediaPosUpdateMs) / 1000.0;
        st.position_sec = m_lastReportedPosSec + std::max(0.0, elapsed);
        if (st.duration_sec > 0.0) {
            st.position_sec = std::min(st.position_sec, st.duration_sec);
        }
    }
    return st;
}

bool CastClient::isActive() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_status.connected || m_status.connecting;
}

bool CastClient::consumeTrackFinished() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_trackFinished) {
        m_trackFinished = false;
        return true;
    }
    return false;
}

void CastClient::castThreadFunc(CastDevice target) {
#ifndef __SWITCH__
    (void)target;
    std::lock_guard<std::mutex> lock(m_mutex);
    m_status.connecting = false;
    m_status.status_message = "Cast TLS disabled on host stub";
    m_sessionRunning.store(false);
#else
    uint16_t port = target.port > 0 ? target.port : 8009;
    int fd = connectTcpWithTimeout(target.ip, port, 4000);
    if (fd < 0) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_status.connecting = false;
        m_status.connected = false;
        m_status.status_message = "Could not reach " + target.ip + ":" + std::to_string(port);
        m_sessionRunning.store(false);
        return;
    }

    struct TlsState {
        mbedtls_ssl_context ssl;
        mbedtls_ssl_config conf;
        mbedtls_entropy_context entropy;
        mbedtls_ctr_drbg_context drbg;
        TlsState() {
            mbedtls_ssl_init(&ssl);
            mbedtls_ssl_config_init(&conf);
            mbedtls_entropy_init(&entropy);
            mbedtls_ctr_drbg_init(&drbg);
        }
        ~TlsState() {
            mbedtls_ssl_close_notify(&ssl);
            mbedtls_ssl_free(&ssl);
            mbedtls_ssl_config_free(&conf);
            mbedtls_ctr_drbg_free(&drbg);
            mbedtls_entropy_free(&entropy);
        }
    };

    auto tls = std::make_unique<TlsState>();
    auto& ssl = tls->ssl;
    auto& conf = tls->conf;
    auto& entropy = tls->entropy;
    auto& drbg = tls->drbg;

    auto cleanup = [&]() {
        tls.reset();
        if (fd >= 0) {
            close(fd);
            fd = -1;
        }
    };

    const char* pers = "YotoSwitchCast";
    if (mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy,
                              reinterpret_cast<const unsigned char*>(pers),
                              std::strlen(pers)) != 0 ||
        mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT,
                                    MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
        cleanup();
        std::lock_guard<std::mutex> lock(m_mutex);
        m_status.connecting = false;
        m_status.status_message = "TLS initialization failed";
        m_sessionRunning.store(false);
        return;
    }

    // Chromecast uses a self-signed device certificate on the LAN
    mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_NONE);
    mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &drbg);
    mbedtls_ssl_conf_read_timeout(&conf, 150);

    if (mbedtls_ssl_setup(&ssl, &conf) != 0) {
        cleanup();
        std::lock_guard<std::mutex> lock(m_mutex);
        m_status.connecting = false;
        m_status.status_message = "TLS setup failed";
        m_sessionRunning.store(false);
        return;
    }

    SocketBioCtx bioCtx{fd, 150};
    mbedtls_ssl_set_bio(&ssl, &bioCtx, bioSendCb, bioRecvCb, bioRecvTimeoutCb);

    int hs = 0;
    uint64_t hsStart = nowMs();
    while ((hs = mbedtls_ssl_handshake(&ssl)) != 0) {
        if (!m_sessionRunning.load() || (nowMs() - hsStart) > 5000) {
            hs = -1;
            break;
        }
        if (hs != MBEDTLS_ERR_SSL_WANT_READ && hs != MBEDTLS_ERR_SSL_WANT_WRITE &&
            hs != MBEDTLS_ERR_SSL_TIMEOUT) {
            break;
        }
    }

    if (hs != 0) {
        cleanup();
        std::lock_guard<std::mutex> lock(m_mutex);
        m_status.connecting = false;
        m_status.connected = false;
        m_status.status_message = "TLS handshake failed with speaker";
        m_sessionRunning.store(false);
        return;
    }

    auto sendJsonMsg = [&](const std::string& dest, const std::string& ns, const json& payload) -> bool {
        CastMessage msg;
        msg.source_id = "sender-0";
        msg.destination_id = dest;
        msg.ns = ns;
        msg.payload_utf8 = payload.dump();
        auto framed = encodeCastMessage(msg);
        return sslWriteAll(&ssl, framed.data(), framed.size());
    };

    // Initial Cast v2 handshake: CONNECT + GET_STATUS
    int reqId = 1;
    if (!sendJsonMsg("receiver-0", kNsConnection, {{"type", "CONNECT"}}) ||
        !sendJsonMsg("receiver-0", kNsReceiver, {{"type", "GET_STATUS"}, {"requestId", reqId++}})) {
        cleanup();
        std::lock_guard<std::mutex> lock(m_mutex);
        m_status.connecting = false;
        m_status.status_message = "Failed to initialize Cast session";
        m_sessionRunning.store(false);
        return;
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_status.connected = true;
        m_status.connecting = false;
        m_status.status_message = "Launching Cast receiver on " + m_status.device_name + "...";
    }

    std::string transportId;
    int64_t mediaSessionId = -1;
    bool launchRequested = false;
    bool hadActiveMedia = false;
    uint64_t lastPingSentMs = nowMs();
    uint64_t lastMediaPollMs = nowMs();
    std::optional<CastMediaRequest> pendingLoad;

    auto sendLoad = [&](const CastMediaRequest& req) -> bool {
        json metadata = {
            {"metadataType", 3}, // MusicTrackMediaMetadata
            {"title", req.title},
            {"artist", req.artist},
            {"albumName", req.album}
        };
        if (!req.cover_url.empty()) {
            metadata["images"] = json::array({{{"url", req.cover_url}}});
        }
        json loadPayload = {
            {"type", "LOAD"},
            {"requestId", reqId++},
            {"autoplay", req.autoplay},
            {"currentTime", req.start_sec},
            {"media", {
                {"contentId", req.url},
                {"streamType", "BUFFERED"},
                {"contentType", "audio/mpeg"},
                {"metadata", metadata}
            }}
        };
        hadActiveMedia = false;
        return sendJsonMsg(transportId, kNsMedia, loadPayload);
    };

    while (m_sessionRunning.load()) {
        uint64_t now = nowMs();

        // 1. Keep-alive PING every 5 seconds
        if (now - lastPingSentMs >= 5000) {
            if (!sendJsonMsg("receiver-0", kNsHeartbeat, {{"type", "PING"}})) {
                break;
            }
            lastPingSentMs = now;
        }

        // 2. If transport is ready and we have a queued LOAD, dispatch it now
        if (!transportId.empty() && pendingLoad.has_value()) {
            if (!sendLoad(*pendingLoad)) break;
            pendingLoad.reset();
        }

        // 3. Drain outgoing command queue
        std::deque<Command> cmds;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            cmds.swap(m_cmdQueue);
        }
        bool ioOk = true;
        for (const auto& cmd : cmds) {
            if (cmd.type == CmdType::SetVolume) {
                ioOk = sendJsonMsg("receiver-0", kNsReceiver, {
                    {"type", "SET_VOLUME"},
                    {"requestId", reqId++},
                    {"volume", {{"level", cmd.value}}}
                });
            } else if (cmd.type == CmdType::LoadMedia) {
                if (!transportId.empty()) {
                    ioOk = sendLoad(cmd.media);
                } else {
                    pendingLoad = cmd.media;
                    if (!launchRequested) {
                        launchRequested = true;
                        ioOk = sendJsonMsg("receiver-0", kNsReceiver, {
                            {"type", "LAUNCH"},
                            {"appId", kDefaultMediaReceiverAppId},
                            {"requestId", reqId++}
                        });
                    }
                }
            } else if (!transportId.empty() && mediaSessionId >= 0) {
                if (cmd.type == CmdType::Play) {
                    ioOk = sendJsonMsg(transportId, kNsMedia, {
                        {"type", "PLAY"},
                        {"requestId", reqId++},
                        {"mediaSessionId", mediaSessionId}
                    });
                } else if (cmd.type == CmdType::Pause) {
                    ioOk = sendJsonMsg(transportId, kNsMedia, {
                        {"type", "PAUSE"},
                        {"requestId", reqId++},
                        {"mediaSessionId", mediaSessionId}
                    });
                } else if (cmd.type == CmdType::Seek) {
                    ioOk = sendJsonMsg(transportId, kNsMedia, {
                        {"type", "SEEK"},
                        {"requestId", reqId++},
                        {"mediaSessionId", mediaSessionId},
                        {"currentTime", cmd.value}
                    });
                } else if (cmd.type == CmdType::StopMedia) {
                    ioOk = sendJsonMsg(transportId, kNsMedia, {
                        {"type", "STOP"},
                        {"requestId", reqId++},
                        {"mediaSessionId", mediaSessionId}
                    });
                    hadActiveMedia = false;
                }
            }
            if (!ioOk) break;
        }
        if (!ioOk) break;

        // 4. Periodically poll MEDIA_STATUS while playing so progress bar stays tight
        if (!transportId.empty() && (now - lastMediaPollMs >= 8000)) {
            if (!sendJsonMsg(transportId, kNsMedia, {{"type", "GET_STATUS"}, {"requestId", reqId++}})) {
                break;
            }
            lastMediaPollMs = now;
        }

        // 5. Read incoming Cast message (150ms timeout)
        CastMessage inMsg;
        int r = sslReadCastMessage(&ssl, inMsg);
        if (r < 0) break;
        if (r == 0) continue;

        try {
            auto j = json::parse(inMsg.payload_utf8);
            std::string type = j.value("type", std::string(""));

            if (inMsg.ns == kNsHeartbeat && type == "PING") {
                sendJsonMsg(inMsg.source_id, kNsHeartbeat, {{"type", "PONG"}});
            } else if (inMsg.ns == kNsReceiver && type == "RECEIVER_STATUS" && j.contains("status")) {
                const auto& st = j["status"];
                if (st.contains("volume") && st["volume"].is_object()) {
                    float lvl = st["volume"].value("level", -1.0f);
                    if (lvl >= 0.0f) {
                        std::lock_guard<std::mutex> lock(m_mutex);
                        m_status.volume = std::clamp(lvl, 0.0f, 1.0f);
                    }
                }

                std::string foundTransport;
                if (st.contains("applications") && st["applications"].is_array()) {
                    for (const auto& app : st["applications"]) {
                        if (app.value("appId", std::string("")) == kDefaultMediaReceiverAppId) {
                            foundTransport = app.value("transportId", std::string(""));
                            break;
                        }
                    }
                }

                if (!foundTransport.empty()) {
                    if (foundTransport != transportId) {
                        transportId = foundTransport;
                        launchRequested = false;
                        sendJsonMsg(transportId, kNsConnection, {{"type", "CONNECT"}});
                        sendJsonMsg(transportId, kNsMedia, {{"type", "GET_STATUS"}, {"requestId", reqId++}});
                        std::lock_guard<std::mutex> lock(m_mutex);
                        m_status.app_ready = true;
                        m_status.status_message = "Casting to " + m_status.device_name;
                    }
                } else {
                    transportId.clear();
                    mediaSessionId = -1;
                    if (!launchRequested) {
                        launchRequested = true;
                        sendJsonMsg("receiver-0", kNsReceiver, {
                            {"type", "LAUNCH"},
                            {"appId", kDefaultMediaReceiverAppId},
                            {"requestId", reqId++}
                        });
                    }
                }
            } else if (inMsg.ns == kNsMedia && type == "MEDIA_STATUS" &&
                       j.contains("status") && j["status"].is_array()) {
                if (j["status"].empty()) {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_status.playing = false;
                    m_status.paused = false;
                    m_status.buffering = false;
                } else {
                    const auto& ms = j["status"][0];
                    if (ms.contains("mediaSessionId")) {
                        mediaSessionId = ms["mediaSessionId"].get<int64_t>();
                    }
                    std::string pState = ms.value("playerState", std::string("IDLE"));
                    std::string idleReason = ms.value("idleReason", std::string(""));
                    double curTime = ms.value("currentTime", 0.0);
                    double dur = -1.0;
                    if (ms.contains("media") && ms["media"].is_object() && ms["media"].contains("duration") &&
                        ms["media"]["duration"].is_number()) {
                        dur = ms["media"]["duration"].get<double>();
                    }

                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_status.loaded = (pState != "IDLE");
                    m_status.playing = (pState == "PLAYING");
                    m_status.paused = (pState == "PAUSED");
                    m_status.buffering = (pState == "BUFFERING");
                    m_lastReportedPosSec = curTime;
                    m_lastMediaPosUpdateMs = nowMs();
                    m_status.position_sec = curTime;
                    if (dur > 0.0) m_status.duration_sec = dur;

                    if (pState == "PLAYING" || pState == "BUFFERING") {
                        hadActiveMedia = true;
                    } else if (pState == "IDLE" && idleReason == "FINISHED" && hadActiveMedia) {
                        hadActiveMedia = false;
                        m_trackFinished = true;
                    }
                }
            } else if (inMsg.ns == kNsConnection && type == "CLOSE") {
                if (inMsg.source_id == transportId) {
                    transportId.clear();
                    mediaSessionId = -1;
                    launchRequested = false;
                }
            }
        } catch (...) {
            // Ignore malformed JSON frames
        }
    }

    if (!transportId.empty()) {
        sendJsonMsg(transportId, kNsConnection, {{"type", "CLOSE"}});
    }
    sendJsonMsg("receiver-0", kNsConnection, {{"type", "CLOSE"}});
    cleanup();

    std::lock_guard<std::mutex> lock(m_mutex);
    m_status.connected = false;
    m_status.connecting = false;
    m_status.app_ready = false;
    m_status.playing = false;
    m_status.paused = false;
    m_status.buffering = false;
    if (m_sessionRunning.load()) {
        m_status.status_message = "Disconnected from " + m_status.device_name;
    }
    m_sessionRunning.store(false);
#endif
}
