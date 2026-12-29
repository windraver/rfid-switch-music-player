#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include "library.hpp"

struct WeatherStatus {
    bool valid = false;
    bool fetching = false;
    std::string zip_code;
    std::string location_name;
    double temp = 0.0;
    double temp_high = 0.0;
    double temp_low = 0.0;
    bool use_celsius = false;
    int weather_code = -1;
    bool is_day = true;
    std::string condition_text;
    std::string status_message; // e.g., "Updated", "Set zip code in Menu", "Offline"
    int64_t last_updated_epoch = 0;
};

class WeatherClient {
public:
    WeatherClient() = default;
    ~WeatherClient();

    void start(const WeatherConfig& initialCfg,
               std::function<void(const WeatherConfig&)> onLocationResolved = nullptr);
    void shutdown();

    void updateConfig(const WeatherConfig& cfg, bool forceRefresh = true);
    void refreshNow();

    WeatherStatus getStatus() const;

    // Pure helpers (unit-testable on host)
    static const char* weatherCodeDescription(int wmoCode, bool isDay = true);
    static std::string decodeChunkedBody(const std::string& raw);
    static bool parseGeocodeJson(const std::string& jsonBody, double& outLat, double& outLon, std::string& outName);
    static bool parseForecastJson(const std::string& jsonBody, bool useCelsius, WeatherStatus& outStatus);

private:
    void workerThreadFunc();
    void fetchWeather(WeatherConfig cfg);
    static bool httpsGet(const std::string& host, const std::string& path,
                         std::string& outBody, std::string& outErr);

    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::atomic<bool> m_running{false};
    bool m_refreshRequested = false;

    WeatherConfig m_config;
    WeatherStatus m_status;
    std::function<void(const WeatherConfig&)> m_onLocationResolved;
    std::thread m_worker;
};
