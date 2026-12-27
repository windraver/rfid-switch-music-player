#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "cast_client.hpp"
#include "json.hpp"
#include "library.hpp"
#include "nfc_reader.hpp"
#include "qrcodegen.h"
#include "web_server.hpp"

using json = nlohmann::json;

namespace {

int g_passed = 0;
int g_failed = 0;

#define EXPECT(cond, msg)                                                      \
    do {                                                                       \
        if (cond) {                                                            \
            ++g_passed;                                                        \
        } else {                                                               \
            ++g_failed;                                                        \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " - "     \
                      << (msg) << "\n";                                        \
        }                                                                      \
    } while (0)

struct HttpResp {
    int status = 0;
    std::string headers;
    std::string body;
};

HttpResp httpRequest(uint16_t port, const std::string& method, const std::string& path,
                     const std::string& body = "", const std::string& contentType = "application/json",
                     const std::string& extraHeaders = "") {
    HttpResp res;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return res;

    struct sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

    if (connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0) {
        close(fd);
        return res;
    }

    std::ostringstream req;
    req << method << " " << path << " HTTP/1.1\r\n"
        << "Host: 127.0.0.1:" << port << "\r\n"
        << "Content-Length: " << body.size() << "\r\n";
    if (!body.empty()) {
        req << "Content-Type: " << contentType << "\r\n";
    }
    if (!extraHeaders.empty()) {
        req << extraHeaders;
    }
    req << "Connection: close\r\n\r\n";
    std::string hdr = req.str();
    send(fd, hdr.data(), hdr.size(), 0);
    if (!body.empty()) {
        send(fd, body.data(), body.size(), 0);
    }

    std::string raw;
    char buf[4096];
    ssize_t n;
    while ((n = recv(fd, buf, sizeof(buf), 0)) > 0) {
        raw.append(buf, static_cast<size_t>(n));
    }
    close(fd);

    size_t split = raw.find("\r\n\r\n");
    if (split != std::string::npos) {
        res.headers = raw.substr(0, split);
        res.body = raw.substr(split + 4);
        std::istringstream ss(res.headers);
        std::string ver;
        ss >> ver >> res.status;
    }
    return res;
}

void writeFileBytes(const std::string& path, const std::vector<uint8_t>& bytes) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

void testId3TagParsing(const std::string& tmpDir) {
    // 1. ID3v2.3 UTF-8 / ISO-8859-1 TIT2 & TPE1
    {
        std::vector<uint8_t> mp3;
        std::string title = "Twinkle Star";
        std::string artist = "Lullaby Band";
        std::vector<uint8_t> frames;

        auto appendFrame = [&](const char id[4], const std::string& text) {
            frames.insert(frames.end(), id, id + 4);
            uint32_t sz = static_cast<uint32_t>(text.size() + 1);
            frames.push_back((sz >> 24) & 0xFF);
            frames.push_back((sz >> 16) & 0xFF);
            frames.push_back((sz >> 8) & 0xFF);
            frames.push_back(sz & 0xFF);
            frames.push_back(0);
            frames.push_back(0);
            frames.push_back(3); // UTF-8
            frames.insert(frames.end(), text.begin(), text.end());
        };
        appendFrame("TIT2", title);
        appendFrame("TPE1", artist);

        uint32_t tagSz = static_cast<uint32_t>(frames.size());
        mp3.push_back('I'); mp3.push_back('D'); mp3.push_back('3');
        mp3.push_back(3); mp3.push_back(0); mp3.push_back(0);
        mp3.push_back((tagSz >> 21) & 0x7F);
        mp3.push_back((tagSz >> 14) & 0x7F);
        mp3.push_back((tagSz >> 7) & 0x7F);
        mp3.push_back(tagSz & 0x7F);
        mp3.insert(mp3.end(), frames.begin(), frames.end());

        std::string path = tmpDir + "/id3v23.mp3";
        writeFileBytes(path, mp3);
        std::string outT, outA;
        Library::readMp3Tags(path, outT, outA);
        EXPECT(outT == "Twinkle Star", "ID3v2.3 TIT2 parsed");
        EXPECT(outA == "Lullaby Band", "ID3v2.3 TPE1 parsed");
    }

    // 2. ID3v2.3 UTF-16LE with BOM
    {
        std::vector<uint8_t> payload = {1, 0xFF, 0xFE, 'H', 0, 'i', 0, '!', 0};
        std::vector<uint8_t> frames = {'T', 'I', 'T', '2', 0, 0, 0, static_cast<uint8_t>(payload.size()), 0, 0};
        frames.insert(frames.end(), payload.begin(), payload.end());
        std::vector<uint8_t> mp3 = {'I', 'D', '3', 3, 0, 0, 0, 0, 0, static_cast<uint8_t>(frames.size())};
        mp3.insert(mp3.end(), frames.begin(), frames.end());

        std::string path = tmpDir + "/id3utf16.mp3";
        writeFileBytes(path, mp3);
        std::string outT, outA;
        Library::readMp3Tags(path, outT, outA);
        EXPECT(outT == "Hi!", "ID3v2.3 UTF-16LE BOM parsed");
    }

    // 3. ID3v1 fallback at EOF
    {
        std::vector<uint8_t> mp3(256, 0);
        mp3[128] = 'T'; mp3[129] = 'A'; mp3[130] = 'G';
        std::memcpy(&mp3[131], "Bedtime Tale", 12);
        std::memcpy(&mp3[161], "Storyteller", 11);
        std::string path = tmpDir + "/id3v1.mp3";
        writeFileBytes(path, mp3);
        std::string outT, outA;
        Library::readMp3Tags(path, outT, outA);
        EXPECT(outT == "Bedtime Tale", "ID3v1 title parsed");
        EXPECT(outA == "Storyteller", "ID3v1 artist parsed");
    }
}

void testLibraryAndPersistence(const std::string& baseDir) {
    EXPECT(Library::normalizeUid("04a1b2c3d4e5f6") == "04:A1:B2:C3:D4:E5:F6", "UID normalize hex");
    EXPECT(Library::normalizeUid("04-A1-B2-C3-D4-E5-F6") == "04:A1:B2:C3:D4:E5:F6", "UID normalize dashes");
    EXPECT(Library::normalizeUid("bad") == "", "UID reject short invalid");
    EXPECT(Library::sanitizeFilename("../../etc/passwd") == "passwd", "sanitizeFilename strips traversal");
    EXPECT(Library::sanitizeFilename("...hidden.mp3") == "hidden.mp3", "sanitizeFilename strips leading dots");
    EXPECT(Library::slugify("Bedtime Stories #1!") == "bedtime-stories-1", "slugify works");

    {
        Library lib(baseDir);
        EXPECT(lib.init(), "Library init succeeds");
        EXPECT(!lib.getPlaylists().empty(), "Starter playlist auto-created");

        std::string id1 = lib.createPlaylist("Dino Adventures", "#66BB6A", "dino");
        std::string id2 = lib.createPlaylist("Dino Adventures", "#29B6F6", "rocket");
        EXPECT(id1 == "dino-adventures", "First slug clean");
        EXPECT(id2 == "dino-adventures-2", "Duplicate slug deduplicated");

        // Drop two dummy MP3s into playlist folder and rescan
        writeFileBytes(lib.getPlaylistDir(id1) + "/01_trex.mp3", {'I', 'D', '3'});
        writeFileBytes(lib.getPlaylistDir(id1) + "/02_stego.mp3", {'I', 'D', '3'});
        lib.rescanDisk();

        auto pl = lib.getPlaylistById(id1);
        EXPECT(pl.has_value() && pl->tracks.size() == 2, "Rescan discovers 2 MP3s");
        EXPECT(lib.reorderTracks(id1, {"02_stego.mp3", "01_trex.mp3"}), "Reorder tracks succeeds");
        pl = lib.getPlaylistById(id1);
        EXPECT(pl->tracks[0].filename == "02_stego.mp3", "Track order persisted");

        lib.updateResumeState(id1, 1, 42.5);
        lib.setVolume(0.65f);
        lib.setRepeatMode(RepeatMode::Single);
        lib.setShuffle(true);
        EXPECT(lib.bindCard("04a1b2c3d4e5f6", id1, "Green Dino Card"), "Bind NFC card");
    }

    // Reload from config.json and verify full persistence
    {
        Library lib2(baseDir);
        EXPECT(lib2.init(), "Library reload succeeds");
        auto pl = lib2.getPlaylistById("dino-adventures");
        EXPECT(pl.has_value(), "Playlist persisted across restart");
        EXPECT(pl->resume_track_index == 1 && pl->resume_position_sec == 42.5, "Resume track & timestamp persisted");
        EXPECT(pl->tracks.size() == 2 && pl->tracks[0].filename == "02_stego.mp3", "Track order persisted across restart");

        auto card = lib2.findCardByUid("04:A1:B2:C3:D4:E5:F6");
        EXPECT(card.has_value() && card->playlist_id == "dino-adventures" && card->label == "Green Dino Card",
               "NFC card mapping persisted across restart");

        auto settings = lib2.getSettings();
        EXPECT(settings.volume > 0.64f && settings.volume < 0.66f, "Volume persisted");
        EXPECT(settings.repeat_mode == RepeatMode::Single && settings.shuffle, "Repeat & shuffle persisted");

        // Deleting playlist cascades and unlinks cards pointing to it
        EXPECT(lib2.deletePlaylist("dino-adventures"), "Delete playlist succeeds");
        EXPECT(!lib2.findCardByUid("04:A1:B2:C3:D4:E5:F6").has_value(), "Card unlinked on playlist delete");
    }
}

void testNfcParsingAndEvents() {
    uint8_t uidBytes[7] = {0x04, 0xA1, 0xB2, 0xC3, 0xD4, 0xE5, 0xF6};
    EXPECT(NfcReader::formatUid(uidBytes, 7) == "04:A1:B2:C3:D4:E5:F6", "formatUid 7-byte NTAG215");
    EXPECT(NfcReader::formatUid(uidBytes, 0) == "", "formatUid handles zero length");

    // Valid NTAG215 Type 2 NDEF Text Record: "yoto:bedtime-stories"
    std::string text = "yoto:bedtime-stories";
    std::vector<uint8_t> ndefPayload;
    ndefPayload.push_back(0x02); // UTF-8, lang len = 2
    ndefPayload.push_back('e');
    ndefPayload.push_back('n');
    ndefPayload.insert(ndefPayload.end(), text.begin(), text.end());

    std::vector<uint8_t> ndefRec = {
        0xD1, // MB|ME|SR|TNF=1
        0x01, // Type length = 1
        static_cast<uint8_t>(ndefPayload.size()),
        'T'
    };
    ndefRec.insert(ndefRec.end(), ndefPayload.begin(), ndefPayload.end());

    std::vector<uint8_t> tagMem = {
        0x00, // NULL TLV padding
        0x03, // NDEF Message TLV
        static_cast<uint8_t>(ndefRec.size())
    };
    tagMem.insert(tagMem.end(), ndefRec.begin(), ndefRec.end());
    tagMem.push_back(0xFE); // Terminator TLV

    EXPECT(NfcReader::parseNdefTextFromType2Memory(tagMem.data(), tagMem.size()) == "yoto:bedtime-stories",
           "NTAG215 NDEF Text Record decoded accurately");

    // Blank NTAG215 memory (all zeros)
    std::vector<uint8_t> blank(64, 0);
    EXPECT(NfcReader::parseNdefTextFromType2Memory(blank.data(), blank.size()) == "",
           "Blank NTAG215 returns empty NDEF");

    // Malformed / truncated TLV length attack (must not crash or read out of bounds)
    std::vector<uint8_t> malformed1 = {0x03, 0xFF, 0xFF, 0xFF, 0xD1};
    EXPECT(NfcReader::parseNdefTextFromType2Memory(malformed1.data(), malformed1.size()) == "",
           "Malformed extended TLV rejected safely");

    std::vector<uint8_t> malformed2 = {0x03, 0x06, 0xD1, 0x01, 0xFE, 'T', 0x02, 'e'};
    EXPECT(NfcReader::parseNdefTextFromType2Memory(malformed2.data(), malformed2.size()) == "",
           "Truncated NDEF payload rejected safely");

    // Simulated NFC tap queue
    NfcReader reader;
    reader.injectSimulatedTap("04:11:22:33:44:55:66", "yoto:rockets");
    NfcTapEvent ev;
    EXPECT(reader.pollTapEvent(ev), "pollTapEvent returns simulated tap");
    EXPECT(ev.uid == "04:11:22:33:44:55:66" && ev.ndef_text == "yoto:rockets", "Simulated tap fields match");
    EXPECT(!reader.pollTapEvent(ev), "Queue empty after consuming event");
}

void testQrGeneration() {
    uint8_t qr[qrcodegen_BUFFER_LEN_MAX];
    uint8_t tmp[qrcodegen_BUFFER_LEN_MAX];
    bool ok = qrcodegen_encodeText("http://192.168.1.42:8080", tmp, qr,
                                   qrcodegen_Ecc_MEDIUM, qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX,
                                   qrcodegen_Mask_AUTO, true);
    EXPECT(ok && qrcodegen_getSize(qr) >= 21, "QR code generated cleanly for Switch URL");
}

void testCastProtocolAndMdns() {
    // 1. Cast v2 Protobuf wire framing round-trip
    CastMessage tx;
    tx.source_id = "sender-0";
    tx.destination_id = "web-42";
    tx.ns = "urn:x-cast:com.google.cast.media";
    tx.payload_utf8 = R"({"type":"LOAD","requestId":7,"media":{"contentId":"http://192.168.1.10:8080/a.mp3"}})";

    auto framed = CastClient::encodeCastMessage(tx);
    EXPECT(framed.size() > 4, "CastMessage encoded with 4-byte header");
    uint32_t bodyLen = (static_cast<uint32_t>(framed[0]) << 24) |
                       (static_cast<uint32_t>(framed[1]) << 16) |
                       (static_cast<uint32_t>(framed[2]) << 8) |
                       static_cast<uint32_t>(framed[3]);
    EXPECT(bodyLen == framed.size() - 4, "CastMessage 4-byte BE length matches payload");

    CastMessage rx;
    EXPECT(CastClient::decodeCastMessage(framed.data() + 4, bodyLen, rx), "CastMessage decodes cleanly");
    EXPECT(rx.source_id == tx.source_id && rx.destination_id == tx.destination_id &&
           rx.ns == tx.ns && rx.payload_utf8 == tx.payload_utf8,
           "CastMessage fields match byte-for-byte");

    // 2. Truncated / malformed protobuf rejected safely
    uint8_t badProto[] = {0x12, 0xFF, 0x01, 'A'};
    CastMessage badRx;
    EXPECT(!CastClient::decodeCastMessage(badProto, sizeof(badProto), badRx),
           "Truncated CastMessage rejected safely");

    // 3. mDNS query packet format check
    auto query = CastClient::buildMdnsQueryPacket("_googlecast._tcp.local");
    EXPECT(query.size() > 20 && query[5] == 1 &&
           query[query.size() - 2] == 0x80 && query[query.size() - 1] == 0x01,
           "mDNS query sets QDCOUNT=1 and QU unicast-response bit");

    // 4. Synthetic Google Cast Group mDNS response with DNS compression pointers, SRV (port 32091), TXT, A
    auto appendLabels = [](std::vector<uint8_t>& pkt, const std::vector<std::string>& labels) {
        for (const auto& l : labels) {
            pkt.push_back(static_cast<uint8_t>(l.size()));
            pkt.insert(pkt.end(), l.begin(), l.end());
        }
        pkt.push_back(0x00);
    };
    auto appendU16 = [](std::vector<uint8_t>& pkt, uint16_t v) {
        pkt.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
        pkt.push_back(static_cast<uint8_t>(v & 0xFF));
    };
    auto appendU32 = [](std::vector<uint8_t>& pkt, uint32_t v) {
        pkt.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
        pkt.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
        pkt.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
        pkt.push_back(static_cast<uint8_t>(v & 0xFF));
    };

    std::vector<uint8_t> resp = {
        0x00, 0x00, 0x84, 0x00, // Standard authoritative response
        0x00, 0x00,             // QDCOUNT = 0
        0x00, 0x04,             // ANCOUNT = 4 (PTR, SRV, TXT, A)
        0x00, 0x00, 0x00, 0x00
    };

    // RR 1: PTR _googlecast._tcp.local -> HomeGroup._googlecast._tcp.local
    uint16_t svcOff = static_cast<uint16_t>(resp.size());
    appendLabels(resp, {"_googlecast", "_tcp", "local"});
    appendU16(resp, 12); appendU16(resp, 1); appendU32(resp, 120);
    uint16_t ptrLenPos = static_cast<uint16_t>(resp.size());
    appendU16(resp, 0);
    uint16_t instOff = static_cast<uint16_t>(resp.size());
    std::string instLbl = "HomeGroup";
    resp.push_back(static_cast<uint8_t>(instLbl.size()));
    resp.insert(resp.end(), instLbl.begin(), instLbl.end());
    resp.push_back(static_cast<uint8_t>(0xC0 | (svcOff >> 8)));
    resp.push_back(static_cast<uint8_t>(svcOff & 0xFF));
    uint16_t ptrRdLen = static_cast<uint16_t>(resp.size() - (ptrLenPos + 2));
    resp[ptrLenPos] = static_cast<uint8_t>(ptrRdLen >> 8);
    resp[ptrLenPos + 1] = static_cast<uint8_t>(ptrRdLen & 0xFF);

    // RR 2: SRV HomeGroup._googlecast._tcp.local -> port 32091, target speaker1.local
    resp.push_back(static_cast<uint8_t>(0xC0 | (instOff >> 8)));
    resp.push_back(static_cast<uint8_t>(instOff & 0xFF));
    appendU16(resp, 33); appendU16(resp, 1); appendU32(resp, 120);
    uint16_t srvLenPos = static_cast<uint16_t>(resp.size());
    appendU16(resp, 0);
    appendU16(resp, 0); appendU16(resp, 0); appendU16(resp, 32091);
    uint16_t hostOff = static_cast<uint16_t>(resp.size());
    appendLabels(resp, {"speaker1", "local"});
    uint16_t srvRdLen = static_cast<uint16_t>(resp.size() - (srvLenPos + 2));
    resp[srvLenPos] = static_cast<uint8_t>(srvRdLen >> 8);
    resp[srvLenPos + 1] = static_cast<uint8_t>(srvRdLen & 0xFF);

    // RR 3: TXT HomeGroup._googlecast._tcp.local -> fn=Living Room Group, md=Google Cast Group, id=deadbeef
    resp.push_back(static_cast<uint8_t>(0xC0 | (instOff >> 8)));
    resp.push_back(static_cast<uint8_t>(instOff & 0xFF));
    appendU16(resp, 16); appendU16(resp, 1); appendU32(resp, 120);
    std::vector<std::string> txts = {"id=deadbeef", "md=Google Cast Group", "fn=Living Room Group"};
    uint16_t txtTotal = 0;
    for (const auto& t : txts) txtTotal += static_cast<uint16_t>(1 + t.size());
    appendU16(resp, txtTotal);
    for (const auto& t : txts) {
        resp.push_back(static_cast<uint8_t>(t.size()));
        resp.insert(resp.end(), t.begin(), t.end());
    }

    // RR 4: A speaker1.local -> 192.168.1.77
    resp.push_back(static_cast<uint8_t>(0xC0 | (hostOff >> 8)));
    resp.push_back(static_cast<uint8_t>(hostOff & 0xFF));
    appendU16(resp, 1); appendU16(resp, 1); appendU32(resp, 120);
    appendU16(resp, 4);
    resp.push_back(192); resp.push_back(168); resp.push_back(1); resp.push_back(77);

    auto devs = CastClient::parseMdnsResponsePacket(resp.data(), resp.size());
    EXPECT(devs.size() == 1, "mDNS parser extracts 1 Cast device");
    if (!devs.empty()) {
        EXPECT(devs[0].name == "Living Room Group", "mDNS TXT fn parsed");
        EXPECT(devs[0].model == "Google Cast Group" && devs[0].is_group, "mDNS TXT md & group flag parsed");
        EXPECT(devs[0].ip == "192.168.1.77" && devs[0].port == 32091, "mDNS SRV dynamic port & A record parsed");
    }

    // 5. Malformed circular DNS pointer must not infinite loop
    std::vector<uint8_t> loopPkt = {
        0, 0, 0x84, 0, 0, 1, 0, 0, 0, 0, 0, 0,
        0xC0, 0x0C, 0, 12, 0, 1
    };
    auto loopDevs = CastClient::parseMdnsResponsePacket(loopPkt.data(), loopPkt.size());
    EXPECT(loopDevs.empty(), "Circular DNS compression pointer safely rejected");
}

void testWebServerEndToEnd(const std::string& baseDir) {
    Library lib(baseDir);
    lib.init();
    NfcReader nfc;
    CastClient cast;

    bool pairCalled = false;
    std::string deletedHookPath;
    bool playCalled = false;

    WebServerCallbacks cb;
    cb.getPlayerSnapshot = []() {
        PlayerSnapshot s;
        s.playlist_id = "my-first-playlist";
        s.playlist_name = "My First Playlist";
        s.track_title = "Sample Song";
        s.playing = true;
        s.volume = 0.8f;
        return s;
    };
    cb.play = [&]() { playCalled = true; };
    cb.setPairingMode = [&](bool active, const std::string& plId, const std::string&) {
        if (active && !plId.empty()) pairCalled = true;
    };
    cb.beforeDeletePath = [&](const std::string& p) { deletedHookPath = p; };

    const uint16_t port = 18089;
    WebServer srv(lib, nfc, cast, std::move(cb));
    EXPECT(srv.start(port), "Embedded WebServer starts on localhost:18089");
    std::this_thread::sleep_for(std::chrono::milliseconds(80));

    // 1. GET /
    auto rHome = httpRequest(port, "GET", "/");
    EXPECT(rHome.status == 200 && rHome.body.find("YotoSwitch Manager") != std::string::npos,
           "GET / serves embedded Web UI");

    // 2. GET /api/status
    auto rStatus = httpRequest(port, "GET", "/api/status");
    EXPECT(rStatus.status == 200, "GET /api/status returns 200");
    auto jStatus = json::parse(rStatus.body);
    EXPECT(jStatus["ok"] == true && jStatus["playing"] == true && jStatus["track_title"] == "Sample Song",
           "GET /api/status JSON payload accurate");

    // 3. POST /api/playlists & PUT /api/playlists/<id> (rename + style update)
    auto rCreate = httpRequest(port, "POST", "/api/playlists",
                               R"({"name":"Space Stories","color":"#29B6F6","icon":"rocket"})");
    EXPECT(rCreate.status == 201, "POST /api/playlists returns 201");
    std::string plId = json::parse(rCreate.body)["id"];
    EXPECT(plId == "space-stories", "Created playlist slug is space-stories");

    auto rRename = httpRequest(port, "PUT", "/api/playlists/" + plId,
                               R"({"name":"Galaxy Tales","color":"#AB47BC","icon":"star"})");
    EXPECT(rRename.status == 200, "PUT /api/playlists/<id> renames playlist");
    auto plRenamed = lib.getPlaylistById(plId);
    EXPECT(plRenamed.has_value() && plRenamed->name == "Galaxy Tales" &&
           plRenamed->color == "#AB47BC" && plRenamed->icon == "star",
           "Renamed playlist name, color, and icon persisted");

    // 4. Stream MP3 upload with spaces & apostrophe in filename
    std::string fakeMp3(65536, 'A');
    fakeMp3[0] = 'I'; fakeMp3[1] = 'D'; fakeMp3[2] = '3';
    for (size_t k = 100; k < 200; ++k) fakeMp3[k] = static_cast<char>('0' + (k % 10));
    auto rUp = httpRequest(port, "POST",
                           "/api/playlists/" + plId + "/upload?filename=Winnie%27s%20Rocket.mp3",
                           fakeMp3, "audio/mpeg");
    EXPECT(rUp.status == 200, "POST upload returns 200");
    std::string uploadedFn = json::parse(rUp.body)["filename"];
    // Verify file on disk matches byte-for-byte
    std::ifstream uploadedFile(lib.getPlaylistDir(plId) + "/" + uploadedFn, std::ios::binary);
    std::ostringstream uploadedSs;
    uploadedSs << uploadedFile.rdbuf();
    EXPECT(uploadedSs.str() == fakeMp3, "Streamed 64KB upload matches byte-for-byte");

    // 4b. Stream MP3 back over HTTP (full GET, HEAD, Range 206 Partial Content, Range 416) for Google Home Cast
    std::string encodedTrackFn;
    for (char c : uploadedFn) {
        if (c == ' ') encodedTrackFn += "%20";
        else encodedTrackFn.push_back(c);
    }
    auto rStreamFull = httpRequest(port, "GET", "/api/playlists/" + plId + "/tracks/" + encodedTrackFn);
    EXPECT(rStreamFull.status == 200 && rStreamFull.body == fakeMp3 &&
           rStreamFull.headers.find("Accept-Ranges: bytes") != std::string::npos,
           "GET track streams full 64KB MP3 with Accept-Ranges");

    auto rStreamHead = httpRequest(port, "HEAD", "/api/playlists/" + plId + "/tracks/" + encodedTrackFn);
    EXPECT(rStreamHead.status == 200 && rStreamHead.body.empty() &&
           rStreamHead.headers.find("Content-Length: 65536") != std::string::npos,
           "HEAD track returns exact Content-Length without body");

    auto rStreamRange = httpRequest(port, "GET", "/api/playlists/" + plId + "/tracks/" + encodedTrackFn,
                                    "", "application/octet-stream", "Range: bytes=100-199\r\n");
    EXPECT(rStreamRange.status == 206 && rStreamRange.body == fakeMp3.substr(100, 100) &&
           rStreamRange.headers.find("Content-Range: bytes 100-199/65536") != std::string::npos,
           "GET Range returns 206 Partial Content with exact 100-byte slice");

    auto rStreamOob = httpRequest(port, "GET", "/api/playlists/" + plId + "/tracks/" + encodedTrackFn,
                                  "", "application/octet-stream", "Range: bytes=999999-\r\n");
    EXPECT(rStreamOob.status == 416, "Out-of-bounds Range returns 416");

    // 4c. Cast saved speakers REST API
    auto rCastSave = httpRequest(port, "POST", "/api/cast/save",
                                 R"({"name":"Kitchen Mini","ip":"192.168.1.90","port":8009})");
    EXPECT(rCastSave.status == 200, "POST /api/cast/save succeeds");
    auto rCastList = httpRequest(port, "GET", "/api/cast/devices");
    EXPECT(rCastList.status == 200 && rCastList.body.find("Kitchen Mini") != std::string::npos,
           "GET /api/cast/devices includes saved speaker");
    auto rCastDel = httpRequest(port, "DELETE", "/api/cast/saved/192.168.1.90");
    EXPECT(rCastDel.status == 200, "DELETE /api/cast/saved/<ip> removes saved speaker");

    // 5. Upload and fetch cover image
    std::string fakeJpg = "\xFF\xD8\xFF\xE0" "FAKEJPEGDATA\xFF\xD9";
    auto rCovUp = httpRequest(port, "POST", "/api/playlists/" + plId + "/cover?ext=jpg", fakeJpg, "image/jpeg");
    EXPECT(rCovUp.status == 200, "Cover upload returns 200");
    auto rCovGet = httpRequest(port, "GET", "/api/playlists/" + plId + "/cover");
    EXPECT(rCovGet.status == 200 && rCovGet.body == fakeJpg, "GET cover returns exact uploaded bytes");

    // 6. Program NFC card & simulate tap
    auto rCard = httpRequest(port, "POST", "/api/cards",
                             R"({"uid":"04:AA:BB:CC:DD:EE:FF","playlist_id":"space-stories","label":"Rocket Card"})");
    EXPECT(rCard.status == 200, "POST /api/cards binds card");
    auto rPair = httpRequest(port, "POST", "/api/nfc/pair",
                             R"({"active":true,"playlist_id":"space-stories","label":"Rocket"})");
    EXPECT(rPair.status == 200 && pairCalled, "POST /api/nfc/pair activates pairing callback");
    auto rSim = httpRequest(port, "POST", "/api/nfc/simulate", R"({"uid":"04:AA:BB:CC:DD:EE:FF"})");
    EXPECT(rSim.status == 200, "POST /api/nfc/simulate returns 200");
    NfcTapEvent tapEv;
    EXPECT(nfc.pollTapEvent(tapEv) && tapEv.uid == "04:AA:BB:CC:DD:EE:FF", "Simulated HTTP tap received by NfcReader");

    // 7. Remote player control
    auto rCtrl = httpRequest(port, "POST", "/api/player/control", R"({"action":"play"})");
    EXPECT(rCtrl.status == 200 && playCalled, "POST /api/player/control invokes play callback");

    // 8. Security: Path traversal rejection
    auto rTrav1 = httpRequest(port, "DELETE", "/api/playlists/..");
    EXPECT(rTrav1.status == 400, "Path traversal playlist ID rejected with 400");
    auto rTrav2 = httpRequest(port, "DELETE", "/api/playlists/" + plId + "/tracks/..%2Fconfig.json");
    EXPECT(rTrav2.status == 400, "Path traversal track filename rejected with 400");

    // 9. Track delete invokes beforeDeletePath hook (prevents FAT32/exFAT open-file delete failure on Switch!)
    std::string encodedFn;
    for (char c : uploadedFn) {
        if (c == ' ') encodedFn += "%20";
        else encodedFn.push_back(c);
    }
    auto rDel = httpRequest(port, "DELETE", "/api/playlists/" + plId + "/tracks/" + encodedFn);
    EXPECT(rDel.status == 200 && !deletedHookPath.empty(), "DELETE track calls beforeDeletePath & removes file");
    EXPECT(lib.getPlaylistById(plId)->tracks.empty(), "Deleted track removed from playlist");

    srv.stop();
}

} // namespace

int main() {
    std::string root = "/tmp/yotoswitch_test_run";
    std::system(("rm -rf " + root).c_str());
    Library::ensureDirectory(root + "/id3");

    testId3TagParsing(root + "/id3");
    testLibraryAndPersistence(root + "/lib");
    testNfcParsingAndEvents();
    testQrGeneration();
    testCastProtocolAndMdns();
    testWebServerEndToEnd(root + "/web");

    std::system(("rm -rf " + root).c_str());

    std::cout << "\n========================================\n"
              << "YotoSwitch Test Results: " << g_passed << " passed, " << g_failed << " failed.\n"
              << "========================================\n";
    return g_failed == 0 ? 0 : 1;
}
