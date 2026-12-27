#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

struct NfcTapEvent {
    std::string uid;        // e.g. "04:A1:B2:C3:D4:E5:F6"
    std::string ndef_text;  // Optional NDEF text record if readable (e.g. "yoto:bedtime")
    std::string tag_type;   // e.g. "NTAG / Type 2"
    uint64_t timestamp_ms = 0;
};

struct NfcReaderStatus {
    bool initialized = false;
    bool nfc_enabled = false;
    bool has_system_nfc = false;
    int device_count = 0;
    bool tag_present = false;
    std::string last_uid;
    std::string last_ndef;
    std::string last_tag_type;
    uint64_t last_seen_ms = 0;
    std::string status_message = "Initializing NFC...";
};

class NfcReader {
public:
    NfcReader() = default;
    ~NfcReader();

    bool init();
    void shutdown();

    bool pollTapEvent(NfcTapEvent& outEvent);
    NfcReaderStatus getStatus() const;

    // Allows testing/triggering a card UID from the Web UI
    void injectSimulatedTap(const std::string& uid, const std::string& ndefText = "");

    // Pure parsing helpers (public for unit testing)
    static std::string parseNdefTextFromType2Memory(const uint8_t* data, size_t len);
    static std::string formatUid(const uint8_t* bytes, uint8_t len);

private:
    void pollThreadFunc();
    std::string tryReadNtag215NdefText(const void* deviceHandlePtr);
    static std::string tagTypeToString(uint32_t tagType);
    static uint64_t nowMs();

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_initialized{false};
    bool m_hasSystemNfc = false;
    std::thread m_thread;

    mutable std::mutex m_mutex;
    NfcReaderStatus m_status;
    std::deque<NfcTapEvent> m_eventQueue;
};
