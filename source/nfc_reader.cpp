#include "nfc_reader.hpp"
#include "library.hpp"

#include <switch.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

constexpr int kMaxDevices = 4;
constexpr uint64_t kSameTagCooldownMs = 1500;

} // namespace

NfcReader::~NfcReader() {
    shutdown();
}

uint64_t NfcReader::nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

std::string NfcReader::formatUid(const uint8_t* bytes, uint8_t len) {
    if (!bytes || len == 0) return "";
    if (len > 10) len = 10;
    char buf[48] = {};
    size_t pos = 0;
    for (uint8_t i = 0; i < len; ++i) {
        if (i > 0) buf[pos++] = ':';
        pos += std::snprintf(buf + pos, sizeof(buf) - pos, "%02X", bytes[i]);
    }
    return std::string(buf);
}

std::string NfcReader::tagTypeToString(uint32_t tagType) {
    if (tagType & NfcTagType_Type2)  return "NTAG215 / Type 2";
    if (tagType & NfcTagType_Type1)  return "Type 1 (Topaz)";
    if (tagType & NfcTagType_Type3)  return "Type 3 (FeliCa)";
    if (tagType & NfcTagType_Type4A) return "Type 4A";
    if (tagType & NfcTagType_Type4B) return "Type 4B";
    if (tagType & NfcTagType_Type5)  return "Type 5";
    if (tagType & NfcTagType_Mifare) return "MIFARE Classic";
    return "ISO14443A Tag";
}

bool NfcReader::init() {
    if (m_initialized.load()) return true;

    // Prefer nfc:sys when running as an NSP with nfc:sys permissions (unlocks optional NDEF passthrough read),
    // and fall back seamlessly to nfc:user for standard NRO/hbmenu execution.
    Result rc = nfcInitialize(NfcServiceType_System);
    if (R_SUCCEEDED(rc)) {
        m_hasSystemNfc = true;
    } else {
        rc = nfcInitialize(NfcServiceType_User);
        m_hasSystemNfc = false;
    }

    if (R_FAILED(rc)) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_status.initialized = false;
        m_status.status_message = "NFC service unavailable (0x" +
            ([](Result r) {
                char b[16];
                std::snprintf(b, sizeof(b), "%X", r);
                return std::string(b);
            })(rc) + ")";
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_status.initialized = true;
        m_status.has_system_nfc = m_hasSystemNfc;
        m_status.status_message = "Searching for NFC reader (Right Joy-Con / Pro)...";
    }

    m_running.store(true);
    m_initialized.store(true);
    m_thread = std::thread(&NfcReader::pollThreadFunc, this);
    return true;
}

void NfcReader::shutdown() {
    if (!m_initialized.load()) return;

    m_running.store(false);
    if (m_thread.joinable()) {
        m_thread.join();
    }

    nfcExit();
    m_initialized.store(false);
    m_hasSystemNfc = false;
}

bool NfcReader::pollTapEvent(NfcTapEvent& outEvent) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_eventQueue.empty()) return false;
    outEvent = m_eventQueue.front();
    m_eventQueue.pop_front();
    return true;
}

NfcReaderStatus NfcReader::getStatus() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_status;
}

void NfcReader::injectSimulatedTap(const std::string& uid, const std::string& ndefText) {
    std::string norm = Library::normalizeUid(uid);
    if (norm.empty()) return;
    uint64_t ts = nowMs();

    std::lock_guard<std::mutex> lock(m_mutex);
    NfcTapEvent ev;
    ev.uid = norm;
    ev.ndef_text = ndefText;
    ev.tag_type = "Simulated Tap";
    ev.timestamp_ms = ts;

    m_status.last_uid = norm;
    m_status.last_ndef = ndefText;
    m_status.last_tag_type = ev.tag_type;
    m_status.last_seen_ms = ts;
    m_eventQueue.push_back(std::move(ev));
}

std::string NfcReader::parseNdefTextFromType2Memory(const uint8_t* data, size_t len) {
    // Parse Type 2 TLV blocks starting at user memory page 4
    size_t i = 0;
    while (i < len) {
        uint8_t tlvType = data[i++];
        if (tlvType == 0x00) {
            continue; // NULL TLV
        }
        if (tlvType == 0xFE) {
            break; // Terminator TLV
        }
        if (i >= len) break;

        size_t tlvLen = data[i++];
        if (tlvLen == 0xFF) {
            if (i + 2 > len) break;
            tlvLen = (static_cast<size_t>(data[i]) << 8) | data[i + 1];
            i += 2;
        }
        if (i + tlvLen > len) break;

        if (tlvType == 0x03 && tlvLen >= 5) {
            // NDEF Message TLV - parse first record
            const uint8_t* rec = data + i;
            size_t pos = 0;
            uint8_t header = rec[pos++];
            uint8_t tnf = header & 0x07;
            bool sr = (header & 0x10) != 0;
            bool il = (header & 0x08) != 0;

            if (pos >= tlvLen) break;
            uint8_t typeLen = rec[pos++];

            uint32_t payloadLen = 0;
            if (sr) {
                if (pos >= tlvLen) break;
                payloadLen = rec[pos++];
            } else {
                if (pos + 4 > tlvLen) break;
                payloadLen = (static_cast<uint32_t>(rec[pos]) << 24) |
                             (static_cast<uint32_t>(rec[pos + 1]) << 16) |
                             (static_cast<uint32_t>(rec[pos + 2]) << 8) |
                             static_cast<uint32_t>(rec[pos + 3]);
                pos += 4;
            }

            uint8_t idLen = 0;
            if (il) {
                if (pos >= tlvLen) break;
                idLen = rec[pos++];
            }

            if (pos + typeLen + idLen + payloadLen > tlvLen) break;
            const uint8_t* typePtr = rec + pos;
            pos += typeLen + idLen;
            const uint8_t* payloadPtr = rec + pos;

            // Well-known Text Record (TNF = 0x01, Type = "T")
            if (tnf == 0x01 && typeLen == 1 && typePtr[0] == 'T' && payloadLen >= 1) {
                uint8_t statusByte = payloadPtr[0];
                uint8_t langLen = statusByte & 0x3F;
                if (1u + langLen < payloadLen) {
                    return std::string(reinterpret_cast<const char*>(payloadPtr + 1 + langLen),
                                       payloadLen - 1 - langLen);
                }
            }
            // Well-known URI Record (TNF = 0x01, Type = "U")
            if (tnf == 0x01 && typeLen == 1 && typePtr[0] == 'U' && payloadLen >= 2) {
                return std::string(reinterpret_cast<const char*>(payloadPtr + 1), payloadLen - 1);
            }
        }
        i += tlvLen;
    }
    return "";
}

std::string NfcReader::tryReadNtag215NdefText(const void* deviceHandlePtr) {
    if (!m_hasSystemNfc || !deviceHandlePtr) return "";

    const auto* handle = static_cast<const NfcDeviceHandle*>(deviceHandlePtr);
    if (R_FAILED(nfcKeepPassThroughSession(handle))) {
        return "";
    }

    // Read NTAG215 user memory pages 4..19 (64 bytes via 4x ISO14443A Type 2 READ commands)
    std::vector<uint8_t> userMem;
    userMem.reserve(64);
    for (uint8_t page = 4; page < 20; page += 4) {
        uint8_t cmd[2] = {0x30, page}; // NTAG READ 4 pages (16 bytes)
        uint8_t reply[32] = {};
        u64 outSize = 0;
        Result rc = nfcSendCommandByPassThrough(handle, 200'000'000ULL,
                                                cmd, sizeof(cmd),
                                                reply, sizeof(reply),
                                                &outSize);
        if (R_FAILED(rc) || outSize < 16) {
            break;
        }
        userMem.insert(userMem.end(), reply, reply + 16);
    }

    nfcReleasePassThroughSession(handle);

    if (userMem.empty()) return "";
    return parseNdefTextFromType2Memory(userMem.data(), userMem.size());
}

void NfcReader::pollThreadFunc() {
    NfcDeviceHandle handles[kMaxDevices] = {};
    s32 deviceCount = 0;
    bool tagPresentOnDevice[kMaxDevices] = {};
    std::string lastUidOnDevice[kMaxDevices];
    uint64_t lastTriggerMsOnDevice[kMaxDevices] = {};

    uint64_t lastDeviceScanMs = 0;

    while (m_running.load()) {
        uint64_t now = nowMs();

        bool nfcEnabled = false;
        Result rcEnabled = nfcIsNfcEnabled(&nfcEnabled);
        if (R_FAILED(rcEnabled) || !nfcEnabled) {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_status.nfc_enabled = false;
                m_status.device_count = 0;
                m_status.tag_present = false;
                m_status.status_message = "NFC disabled (check Airplane Mode settings)";
            }
            svcSleepThread(500'000'000ULL);
            continue;
        }

        // Periodically refresh available NFC devices (Right Joy-Con / Pro Controller)
        if (deviceCount == 0 || (now - lastDeviceScanMs) >= 1500) {
            s32 newCount = 0;
            NfcDeviceHandle newHandles[kMaxDevices] = {};
            if (R_SUCCEEDED(nfcListDevices(&newCount, newHandles, kMaxDevices))) {
                bool changed = (newCount != deviceCount);
                if (!changed) {
                    for (s32 i = 0; i < newCount; ++i) {
                        if (std::memcmp(&handles[i], &newHandles[i], sizeof(NfcDeviceHandle)) != 0) {
                            changed = true;
                            break;
                        }
                    }
                }
                if (changed) {
                    deviceCount = newCount;
                    std::memcpy(handles, newHandles, sizeof(handles));
                    for (int i = 0; i < kMaxDevices; ++i) {
                        tagPresentOnDevice[i] = false;
                    }
                }
            }
            lastDeviceScanMs = now;
        }

        bool anyTagPresent = false;
        for (s32 i = 0; i < deviceCount; ++i) {
            NfcDeviceState state = NfcDeviceState_Initialized;
            Result rc = nfcGetDeviceState(&handles[i], &state);
            if (R_FAILED(rc)) {
                tagPresentOnDevice[i] = false;
                continue;
            }

            if (state == NfcDeviceState_Initialized) {
                tagPresentOnDevice[i] = false;
                nfcStartDetection(&handles[i], NfcProtocol_TypeA);
            } else if (state == NfcDeviceState_TagRemoved) {
                tagPresentOnDevice[i] = false;
                nfcStopDetection(&handles[i]);
                nfcStartDetection(&handles[i], NfcProtocol_TypeA);
            } else if (state == NfcDeviceState_TagFound || state == NfcDeviceState_TagMounted) {
                anyTagPresent = true;
                if (!tagPresentOnDevice[i]) {
                    NfcTagInfo tagInfo = {};
                    if (R_SUCCEEDED(nfcGetTagInfo(&handles[i], &tagInfo))) {
                        std::string uid = formatUid(tagInfo.uid.uid, tagInfo.uid.uid_length);
                        std::string tagTypeStr = tagTypeToString(tagInfo.tag_type);
                        std::string ndefText;
                        if (m_hasSystemNfc && (tagInfo.tag_type & NfcTagType_Type2)) {
                            ndefText = tryReadNtag215NdefText(&handles[i]);
                        }

                        tagPresentOnDevice[i] = true;

                        bool isDuplicateRecent = (uid == lastUidOnDevice[i]) &&
                                                 ((now - lastTriggerMsOnDevice[i]) < kSameTagCooldownMs);
                        if (!uid.empty() && !isDuplicateRecent) {
                            lastUidOnDevice[i] = uid;
                            lastTriggerMsOnDevice[i] = now;

                            NfcTapEvent ev;
                            ev.uid = uid;
                            ev.ndef_text = ndefText;
                            ev.tag_type = tagTypeStr;
                            ev.timestamp_ms = now;

                            std::lock_guard<std::mutex> lock(m_mutex);
                            m_status.last_uid = uid;
                            m_status.last_ndef = ndefText;
                            m_status.last_tag_type = tagTypeStr;
                            m_status.last_seen_ms = now;
                            m_eventQueue.push_back(std::move(ev));
                        }
                    }
                }
            } else if (state == NfcDeviceState_SearchingForTag) {
                tagPresentOnDevice[i] = false;
            }
        }

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_status.nfc_enabled = true;
            m_status.device_count = deviceCount;
            m_status.tag_present = anyTagPresent;
            if (deviceCount == 0) {
                m_status.status_message = "Attach Right Joy-Con or Pro Controller for NFC";
            } else if (anyTagPresent) {
                m_status.status_message = "Card detected on NFC reader";
            } else {
                m_status.status_message = "Ready — tap NTAG215 card on Right Stick";
            }
        }

        svcSleepThread(80'000'000ULL); // Poll at ~12.5 Hz
    }

    // Stop detection cleanly on exit
    for (s32 i = 0; i < deviceCount; ++i) {
        nfcStopDetection(&handles[i]);
    }
}
