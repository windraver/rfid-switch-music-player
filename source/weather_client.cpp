#include "weather_client.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <netdb.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <memory>

#include "json.hpp"

#ifdef __SWITCH__
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>
#endif

using json = nlohmann::json;

namespace {

std::string urlEncodeParam(const std::string& s) {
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

#ifdef __SWITCH__
std::string toLowerCopy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

struct WeatherBioCtx {
    int fd = -1;
};

int weatherBioSend(void* ctx, const unsigned char* buf, size_t len) {
    auto* bio = static_cast<WeatherBioCtx*>(ctx);
    if (!bio || bio->fd < 0) return MBEDTLS_ERR_NET_INVALID_CONTEXT;
    ssize_t ret = send(bio->fd, buf, len, 0);
    if (ret < 0) {
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) return MBEDTLS_ERR_SSL_WANT_WRITE;
        return MBEDTLS_ERR_NET_SEND_FAILED;
    }
    return static_cast<int>(ret);
}

int weatherBioRecv(void* ctx, unsigned char* buf, size_t len) {
    auto* bio = static_cast<WeatherBioCtx*>(ctx);
    if (!bio || bio->fd < 0) return MBEDTLS_ERR_NET_INVALID_CONTEXT;
    ssize_t ret = recv(bio->fd, buf, len, 0);
    if (ret < 0) {
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) return MBEDTLS_ERR_SSL_WANT_READ;
        return MBEDTLS_ERR_NET_RECV_FAILED;
    }
    return static_cast<int>(ret);
}
#endif

} // namespace

WeatherClient::~WeatherClient() {
    shutdown();
}

void WeatherClient::start(const WeatherConfig& initialCfg,
                          std::function<void(const WeatherConfig&)> onLocationResolved) {
    shutdown();
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_config = initialCfg;
        m_onLocationResolved = std::move(onLocationResolved);
        m_status = WeatherStatus{};
        m_status.zip_code = initialCfg.zip_code;
        m_status.location_name = initialCfg.location_name;
        m_status.use_celsius = initialCfg.use_celsius;
        m_status.status_message = initialCfg.zip_code.empty()
            ? "No zip code set"
            : "Waiting for update...";
        m_refreshRequested = !initialCfg.zip_code.empty();
    }
    m_running.store(true);
    m_worker = std::thread(&WeatherClient::workerThreadFunc, this);
}

void WeatherClient::shutdown() {
    if (!m_running.load()) return;
    m_running.store(false);
    m_cv.notify_all();
    if (m_worker.joinable()) {
        m_worker.join();
    }
}

void WeatherClient::updateConfig(const WeatherConfig& cfg, bool forceRefresh) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        bool zipChanged = (cfg.zip_code != m_config.zip_code);
        m_config = cfg;
        if (zipChanged) {
            m_config.has_coords = false;
            m_config.location_name.clear();
            m_status.valid = false;
            m_status.location_name.clear();
        }
        m_status.zip_code = m_config.zip_code;
        m_status.use_celsius = m_config.use_celsius;
        if (m_config.zip_code.empty()) {
            m_status.valid = false;
            m_status.status_message = "No zip code set";
        } else if (forceRefresh || zipChanged) {
            m_refreshRequested = true;
        }
    }
    m_cv.notify_all();
}

void WeatherClient::refreshNow() {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_config.zip_code.empty()) {
            m_refreshRequested = true;
        }
    }
    m_cv.notify_all();
}

WeatherStatus WeatherClient::getStatus() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_status;
}

const char* WeatherClient::weatherCodeDescription(int wmoCode, bool isDay) {
    switch (wmoCode) {
        case 0:  return isDay ? "Clear & Sunny" : "Clear Sky";
        case 1:  return isDay ? "Mostly Sunny"  : "Mostly Clear";
        case 2:  return "Partly Cloudy";
        case 3:  return "Overcast";
        case 45:
        case 48: return "Foggy";
        case 51:
        case 53:
        case 55: return "Drizzle";
        case 56:
        case 57: return "Freezing Drizzle";
        case 61: return "Light Rain";
        case 63: return "Rain";
        case 65: return "Heavy Rain";
        case 66:
        case 67: return "Freezing Rain";
        case 71: return "Light Snow";
        case 73: return "Snow";
        case 75: return "Heavy Snow";
        case 77: return "Snow Grains";
        case 80:
        case 81:
        case 82: return "Rain Showers";
        case 85:
        case 86: return "Snow Showers";
        case 95: return "Thunderstorm";
        case 96:
        case 99: return "Storm & Hail";
        default: return "Unknown";
    }
}

std::string WeatherClient::decodeChunkedBody(const std::string& raw) {
    std::string out;
    size_t pos = 0;
    while (pos < raw.size()) {
        size_t lineEnd = raw.find("\r\n", pos);
        if (lineEnd == std::string::npos) break;
        std::string hexLen = raw.substr(pos, lineEnd - pos);
        size_t semi = hexLen.find(';');
        if (semi != std::string::npos) hexLen = hexLen.substr(0, semi);
        char* endPtr = nullptr;
        unsigned long chunkLen = std::strtoul(hexLen.c_str(), &endPtr, 16);
        if (endPtr == hexLen.c_str()) break;
        pos = lineEnd + 2;
        if (chunkLen == 0) break;
        if (pos + chunkLen > raw.size()) {
            out.append(raw.data() + pos, raw.size() - pos);
            break;
        }
        out.append(raw.data() + pos, chunkLen);
        pos += chunkLen;
        if (pos + 2 <= raw.size() && raw[pos] == '\r' && raw[pos + 1] == '\n') {
            pos += 2;
        }
    }
    return out;
}

bool WeatherClient::parseGeocodeJson(const std::string& jsonBody,
                                     double& outLat, double& outLon, std::string& outName) {
    try {
        json j = json::parse(jsonBody);
        if (j.contains("results") && j["results"].is_array() && !j["results"].empty()) {
            const auto& r = j["results"][0];
            if (!r.contains("latitude") || !r.contains("longitude")) return false;
            outLat = r.value("latitude", 0.0);
            outLon = r.value("longitude", 0.0);
            std::string city = r.value("name", std::string(""));
            std::string admin1 = r.value("admin1", std::string(""));
            std::string cc = r.value("country_code", std::string(""));
            if (!city.empty() && !admin1.empty() && admin1 != city) {
                outName = city + ", " + admin1;
            } else if (!city.empty() && !cc.empty()) {
                outName = city + ", " + cc;
            } else {
                outName = city;
            }
            return true;
        }
    } catch (...) {
    }
    return false;
}

bool WeatherClient::parseForecastJson(const std::string& jsonBody, bool useCelsius, WeatherStatus& outStatus) {
    try {
        json j = json::parse(jsonBody);
        if (!j.contains("current") || !j["current"].is_object()) return false;
        const auto& cur = j["current"];
        if (!cur.contains("temperature_2m")) return false;

        outStatus.temp = cur.value("temperature_2m", 0.0);
        outStatus.weather_code = cur.value("weather_code", 0);
        outStatus.is_day = (cur.value("is_day", 1) != 0);
        outStatus.use_celsius = useCelsius;
        outStatus.condition_text = weatherCodeDescription(outStatus.weather_code, outStatus.is_day);

        outStatus.temp_high = outStatus.temp;
        outStatus.temp_low = outStatus.temp;
        if (j.contains("daily") && j["daily"].is_object()) {
            const auto& d = j["daily"];
            if (d.contains("temperature_2m_max") && d["temperature_2m_max"].is_array() && !d["temperature_2m_max"].empty()) {
                outStatus.temp_high = d["temperature_2m_max"][0].get<double>();
            }
            if (d.contains("temperature_2m_min") && d["temperature_2m_min"].is_array() && !d["temperature_2m_min"].empty()) {
                outStatus.temp_low = d["temperature_2m_min"][0].get<double>();
            }
        }
        outStatus.valid = true;
        outStatus.last_updated_epoch = static_cast<int64_t>(time(nullptr));
        outStatus.status_message = "Updated via Open-Meteo";
        return true;
    } catch (...) {
    }
    return false;
}

bool WeatherClient::httpsGet(const std::string& host, const std::string& path,
                             std::string& outBody, std::string& outErr) {
    outBody.clear();
    outErr.clear();

#ifndef __SWITCH__
    (void)host;
    (void)path;
    outErr = "HTTPS fetch disabled in host unit test build";
    return false;
#else
    struct addrinfo hints {};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    struct addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), "443", &hints, &res) != 0 || !res) {
        outErr = "DNS lookup failed (check Wi-Fi)";
        return false;
    }

    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) {
        freeaddrinfo(res);
        outErr = "Socket creation failed";
        return false;
    }

    struct timeval tv {};
    tv.tv_sec = 7;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    if (connect(fd, res->ai_addr, res->ai_addrlen) < 0) {
        close(fd);
        freeaddrinfo(res);
        outErr = "Could not connect to Open-Meteo";
        return false;
    }
    freeaddrinfo(res);

    // Heap-allocate mbedtls state so we never stress Switch thread stack!
    struct TlsState {
        mbedtls_ssl_context ssl;
        mbedtls_ssl_config conf;
        mbedtls_entropy_context entropy;
        mbedtls_ctr_drbg_context ctr_drbg;
        WeatherBioCtx bio;
        TlsState() {
            mbedtls_ssl_init(&ssl);
            mbedtls_ssl_config_init(&conf);
            mbedtls_entropy_init(&entropy);
            mbedtls_ctr_drbg_init(&ctr_drbg);
        }
        ~TlsState() {
            mbedtls_ssl_free(&ssl);
            mbedtls_ssl_config_free(&conf);
            mbedtls_ctr_drbg_free(&ctr_drbg);
            mbedtls_entropy_free(&entropy);
        }
    };

    auto tls = std::make_unique<TlsState>();
    tls->bio.fd = fd;

    const char* pers = "yotoswitch_weather";
    if (mbedtls_ctr_drbg_seed(&tls->ctr_drbg, mbedtls_entropy_func, &tls->entropy,
                              reinterpret_cast<const unsigned char*>(pers), std::strlen(pers)) != 0 ||
        mbedtls_ssl_config_defaults(&tls->conf, MBEDTLS_SSL_IS_CLIENT,
                                    MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
        close(fd);
        outErr = "TLS init failed";
        return false;
    }

    mbedtls_ssl_conf_authmode(&tls->conf, MBEDTLS_SSL_VERIFY_NONE);
    mbedtls_ssl_conf_rng(&tls->conf, mbedtls_ctr_drbg_random, &tls->ctr_drbg);

    if (mbedtls_ssl_setup(&tls->ssl, &tls->conf) != 0 ||
        mbedtls_ssl_set_hostname(&tls->ssl, host.c_str()) != 0) {
        close(fd);
        outErr = "TLS setup failed";
        return false;
    }

    mbedtls_ssl_set_bio(&tls->ssl, &tls->bio, weatherBioSend, weatherBioRecv, nullptr);

    int ret = 0;
    while ((ret = mbedtls_ssl_handshake(&tls->ssl)) != 0) {
        if (ret != MBEDTLS_ERR_SSL_WANT_READ && ret != MBEDTLS_ERR_SSL_WANT_WRITE) {
            close(fd);
            outErr = "TLS handshake failed";
            return false;
        }
    }

    std::string req = "GET " + path + " HTTP/1.1\r\n"
                      "Host: " + host + "\r\n"
                      "User-Agent: YotoSwitch/1.2\r\n"
                      "Accept: application/json\r\n"
                      "Connection: close\r\n\r\n";

    size_t sent = 0;
    while (sent < req.size()) {
        ret = mbedtls_ssl_write(&tls->ssl,
                                reinterpret_cast<const unsigned char*>(req.data() + sent),
                                req.size() - sent);
        if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (ret <= 0) {
            close(fd);
            outErr = "HTTPS write failed";
            return false;
        }
        sent += static_cast<size_t>(ret);
    }

    std::string rawResp;
    rawResp.reserve(4096);
    unsigned char buf[2048];
    while (rawResp.size() < 65536) {
        ret = mbedtls_ssl_read(&tls->ssl, buf, sizeof(buf));
        if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || ret == 0) break;
        if (ret < 0) break;
        rawResp.append(reinterpret_cast<const char*>(buf), static_cast<size_t>(ret));
    }

    mbedtls_ssl_close_notify(&tls->ssl);
    close(fd);

    size_t hdrEnd = rawResp.find("\r\n\r\n");
    if (hdrEnd == std::string::npos) {
        outErr = "Invalid HTTP response";
        return false;
    }

    std::string headers = rawResp.substr(0, hdrEnd);
    std::string body = rawResp.substr(hdrEnd + 4);

    if (headers.find(" 200 ") == std::string::npos) {
        outErr = "HTTP error from Open-Meteo";
        return false;
    }

    if (toLowerCopy(headers).find("transfer-encoding: chunked") != std::string::npos) {
        body = decodeChunkedBody(body);
    }

    outBody = std::move(body);
    return !outBody.empty();
#endif
}

void WeatherClient::fetchWeather(WeatherConfig cfg) {
    if (cfg.zip_code.empty()) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_status.fetching = false;
        m_status.valid = false;
        m_status.status_message = "No zip code set";
        return;
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_status.fetching = true;
        m_status.zip_code = cfg.zip_code;
        m_status.status_message = "Updating weather...";
    }

    // Step 1: Geocode zip code / city if coordinates are not cached yet
    if (!cfg.has_coords) {
        std::string geoPath = "/v1/search?name=" + urlEncodeParam(cfg.zip_code) +
                              "&count=1&language=en&format=json";
        std::string geoBody, err;
        if (!httpsGet("geocoding-api.open-meteo.com", geoPath, geoBody, err)) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_status.fetching = false;
            m_status.status_message = err.empty() ? "Weather lookup failed" : err;
            return;
        }
        double lat = 0.0, lon = 0.0;
        std::string locName;
        if (!parseGeocodeJson(geoBody, lat, lon, locName)) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_status.fetching = false;
            m_status.valid = false;
            m_status.status_message = "Location not found: " + cfg.zip_code;
            return;
        }
        cfg.latitude = lat;
        cfg.longitude = lon;
        cfg.location_name = locName.empty() ? cfg.zip_code : locName;
        cfg.has_coords = true;

        std::function<void(const WeatherConfig&)> cb;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_config.zip_code == cfg.zip_code) {
                m_config.latitude = cfg.latitude;
                m_config.longitude = cfg.longitude;
                m_config.location_name = cfg.location_name;
                m_config.has_coords = true;
            }
            cb = m_onLocationResolved;
        }
        if (cb) cb(cfg);
    }

    // Step 2: Fetch current weather + today's high/low from Open-Meteo
    char forecastPath[320];
    std::snprintf(forecastPath, sizeof(forecastPath),
                  "/v1/forecast?latitude=%.4f&longitude=%.4f"
                  "&current=temperature_2m,weather_code,is_day"
                  "&daily=temperature_2m_max,temperature_2m_min"
                  "&temperature_unit=%s&timezone=auto&forecast_days=1",
                  cfg.latitude, cfg.longitude,
                  cfg.use_celsius ? "celsius" : "fahrenheit");

    std::string fcBody, fcErr;
    if (!httpsGet("api.open-meteo.com", forecastPath, fcBody, fcErr)) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_status.fetching = false;
        m_status.status_message = fcErr.empty() ? "Forecast fetch failed" : fcErr;
        return;
    }

    WeatherStatus parsed;
    parsed.zip_code = cfg.zip_code;
    parsed.location_name = cfg.location_name.empty() ? cfg.zip_code : cfg.location_name;
    if (parseForecastJson(fcBody, cfg.use_celsius, parsed)) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_status = std::move(parsed);
        m_status.fetching = false;
    } else {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_status.fetching = false;
        m_status.status_message = "Could not parse forecast";
    }
}

void WeatherClient::workerThreadFunc() {
    auto lastFetch = std::chrono::steady_clock::now() - std::chrono::hours(1);

    while (m_running.load()) {
        WeatherConfig cfgCopy;
        bool shouldFetch = false;

        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cv.wait_for(lock, std::chrono::seconds(30), [this]() {
                return !m_running.load() || m_refreshRequested;
            });
            if (!m_running.load()) break;

            auto now = std::chrono::steady_clock::now();
            bool periodicDue = !m_config.zip_code.empty() &&
                               (now - lastFetch >= std::chrono::minutes(30));

            if (m_refreshRequested || periodicDue) {
                m_refreshRequested = false;
                cfgCopy = m_config;
                shouldFetch = !cfgCopy.zip_code.empty();
            }
        }

        if (shouldFetch) {
            fetchWeather(cfgCopy);
            lastFetch = std::chrono::steady_clock::now();
        }
    }
}
