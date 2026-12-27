#pragma once
// Minimal host-side libnx shim for compiling and running YotoSwitch unit/integration tests on Linux/Docker.

#include <arpa/inet.h>
#include <cstdint>
#include <cstring>
#include <unistd.h>

using u8  = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using s32 = int32_t;
using Result = u32;

#ifndef BIT
#define BIT(n) (1U << (n))
#endif

static inline bool R_SUCCEEDED(Result res) { return res == 0; }
static inline bool R_FAILED(Result res)    { return res != 0; }

// Minimal NFC types & stubs
typedef enum {
    NfcServiceType_User   = 0,
    NfcServiceType_System = 1,
} NfcServiceType;

typedef enum {
    NfcDeviceState_Initialized     = 0,
    NfcDeviceState_SearchingForTag = 1,
    NfcDeviceState_TagFound        = 2,
    NfcDeviceState_TagRemoved      = 3,
    NfcDeviceState_TagMounted      = 4,
} NfcDeviceState;

typedef enum {
    NfcProtocol_None  = 0,
    NfcProtocol_TypeA = BIT(0),
    NfcProtocol_TypeB = BIT(1),
    NfcProtocol_TypeF = BIT(2),
    NfcProtocol_All   = 0xFFFFFFFF,
} NfcProtocol;

typedef enum {
    NfcTagType_None   = 0,
    NfcTagType_Type1  = BIT(0),
    NfcTagType_Type2  = BIT(1),
    NfcTagType_Type3  = BIT(2),
    NfcTagType_Type4A = BIT(3),
    NfcTagType_Type4B = BIT(4),
    NfcTagType_Type5  = BIT(5),
    NfcTagType_Mifare = BIT(6),
    NfcTagType_All    = 0xFFFFFFFF,
} NfcTagType;

typedef struct {
    u8 uid[10];
    u8 uid_length;
    u8 reserved[0x15];
} NfcTagUid;

typedef struct {
    NfcTagUid uid;
    u32 protocol;
    u32 tag_type;
    u8 reserved[0x30];
} NfcTagInfo;

typedef struct {
    u8 handle[0x8];
} NfcDeviceHandle;

static inline Result nfcInitialize(NfcServiceType) { return 0; }
static inline void nfcExit(void) {}
static inline Result nfcIsNfcEnabled(bool* out) { if (out) *out = true; return 0; }
static inline Result nfcListDevices(s32* total_out, NfcDeviceHandle*, s32) { if (total_out) *total_out = 0; return 0; }
static inline Result nfcGetDeviceState(const NfcDeviceHandle*, NfcDeviceState* out) { if (out) *out = NfcDeviceState_Initialized; return 0; }
static inline Result nfcStartDetection(const NfcDeviceHandle*, NfcProtocol) { return 0; }
static inline Result nfcStopDetection(const NfcDeviceHandle*) { return 0; }
static inline Result nfcGetTagInfo(const NfcDeviceHandle*, NfcTagInfo*) { return 1; }
static inline Result nfcKeepPassThroughSession(const NfcDeviceHandle*) { return 1; }
static inline Result nfcReleasePassThroughSession(const NfcDeviceHandle*) { return 0; }
static inline Result nfcSendCommandByPassThrough(const NfcDeviceHandle*, u64, const void*, size_t, void*, size_t, u64*) { return 1; }

static inline Result nifmGetCurrentIpAddress(u32* out) {
    if (out) *out = htonl(INADDR_LOOPBACK);
    return 0;
}

static inline void svcSleepThread(u64 ns) {
    usleep(static_cast<useconds_t>(ns / 1000ULL));
}
