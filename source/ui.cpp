#include "ui.hpp"

#include <SDL2/SDL2_gfxPrimitives.h>
#include <SDL2/SDL_image.h>
#include <switch.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "qrcodegen.h"

namespace {

constexpr int kScreenW = 1280;
constexpr int kScreenH = 720;

// 10x10 Yoto-style pixel art icons ('.' = off, '#' = primary, '*' = highlight)
struct PixelIconDef {
    const char* name;
    const char* rows[10];
};

const PixelIconDef kPixelIcons[] = {
    {"music", {
        "....######",
        "....#....#",
        "....######",
        "....#....#",
        "....#....#",
        "....#...**",
        "..###..***",
        ".####..***",
        ".####...**",
        "..##......"
    }},
    {"star", {
        "....##....",
        "....##....",
        "...####...",
        "##########",
        ".########.",
        "..######..",
        "..######..",
        ".###..###.",
        "###....###",
        "#........#"
    }},
    {"rocket", {
        "....##....",
        "...####...",
        "...####...",
        "..##**##..",
        "..##**##..",
        "..######..",
        ".########.",
        "###.##.###",
        "....**....",
        "...*..*..."
    }},
    {"dino", {
        ".....####.",
        "....##*###",
        "....######",
        "....###...",
        ".#..#####.",
        ".#######..",
        "..######..",
        "..##..##..",
        "..##..##..",
        ".###.###.."
    }},
    {"book", {
        ".###..###.",
        "####..####",
        "##*####*##",
        "##*####*##",
        "##*####*##",
        "##*####*##",
        "##*####*##",
        "####..####",
        ".###..###.",
        ".........."
    }},
    {"moon", {
        "....####..",
        "..######..",
        ".#####....",
        "#####.....",
        "#####...*.",
        "#####.....",
        ".#####..*.",
        "..######..",
        "....####..",
        ".........."
    }},
    {"train", {
        "......##..",
        ".....###..",
        ".#######..",
        ".##**###..",
        ".########.",
        "##########",
        "##########",
        ".**....**.",
        ".**....**.",
        ".........."
    }},
    {"heart", {
        "..........",
        ".###..###.",
        "##########",
        "##########",
        "##########",
        ".########.",
        "..######..",
        "...####...",
        "....##....",
        ".........."
    }},
    {"sun", {
        "....*.....",
        ".*..*..*..",
        "...####...",
        "..######..",
        "**######**",
        "..######..",
        "...####...",
        ".*..*..*..",
        "....*.....",
        ".........."
    }},
    {"robot", {
        "....**....",
        "....##....",
        ".########.",
        ".##*##*##.",
        ".########.",
        "..##**##..",
        ".########.",
        "#.#.##.#.#",
        "..##..##..",
        "..##..##.."
    }},
    {"cat", {
        ".#......#.",
        ".##....##.",
        ".########.",
        "##########",
        "##*####*##",
        "##########",
        ".###**###.",
        "..######..",
        ".########.",
        ".##....##."
    }},
    {"castle", {
        "#.##..##.#",
        "####..####",
        ".########.",
        ".########.",
        ".###**###.",
        ".###**###.",
        ".########.",
        "####..####",
        "####..####",
        "##########"
    }}
};

const PixelIconDef* findPixelIcon(const std::string& name) {
    for (const auto& def : kPixelIcons) {
        if (name == def.name) return &def;
    }
    return &kPixelIcons[0];
}

void drawRoundedPanel(SDL_Renderer* r, int x, int y, int w, int h, int rad, SDL_Color fill) {
    roundedBoxRGBA(r, x, y, x + w, y + h, rad, fill.r, fill.g, fill.b, fill.a);
}

void drawRoundedOutline(SDL_Renderer* r, int x, int y, int w, int h, int rad, SDL_Color col) {
    roundedRectangleRGBA(r, x, y, x + w, y + h, rad, col.r, col.g, col.b, col.a);
}

bool pointInRect(int x, int y, const SDL_Rect& rc) {
    return x >= rc.x && x <= (rc.x + rc.w) && y >= rc.y && y <= (rc.y + rc.h);
}

} // namespace

UiRenderer::~UiRenderer() {
    shutdown();
}

bool UiRenderer::init(const std::string& baseDir) {
    m_baseDir = baseDir;
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
        return false;
    }
    IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG);
    if (TTF_Init() != 0) {
        return false;
    }

    m_window = SDL_CreateWindow("YotoSwitch",
                                SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                kScreenW, kScreenH, SDL_WINDOW_SHOWN);
    if (!m_window) return false;

    m_renderer = SDL_CreateRenderer(m_window, -1,
                                    SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!m_renderer) return false;
    SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND);

    // Load Nintendo Switch's built-in shared standard font directly from RAM (no external TTF required!)
    PlFontData fontData{};
    if (R_SUCCEEDED(plGetSharedFontByType(&fontData, PlSharedFontType_Standard))) {
        auto openShared = [&](int ptSize) -> TTF_Font* {
            SDL_RWops* rw = SDL_RWFromConstMem(fontData.address, static_cast<int>(fontData.size));
            if (!rw) return nullptr;
            return TTF_OpenFontRW(rw, 1, ptSize);
        };
        m_fontSmall   = openShared(18);
        m_fontBody    = openShared(22);
        m_fontHeading    = openShared(28);
        m_fontTitle      = openShared(36);
        m_fontHuge       = openShared(46);
        m_fontClockAmPm  = openShared(80);
        m_fontClockGiant = openShared(268);
    }

    return true;
}

void UiRenderer::shutdown() {
    invalidateCoverCache();
    clearTextCache();

    if (m_fontSmall)   { TTF_CloseFont(m_fontSmall);   m_fontSmall = nullptr; }
    if (m_fontBody)    { TTF_CloseFont(m_fontBody);    m_fontBody = nullptr; }
    if (m_fontHeading) { TTF_CloseFont(m_fontHeading); m_fontHeading = nullptr; }
    if (m_fontTitle)      { TTF_CloseFont(m_fontTitle);      m_fontTitle = nullptr; }
    if (m_fontHuge)       { TTF_CloseFont(m_fontHuge);       m_fontHuge = nullptr; }
    if (m_fontClockAmPm)  { TTF_CloseFont(m_fontClockAmPm);  m_fontClockAmPm = nullptr; }
    if (m_fontClockGiant) { TTF_CloseFont(m_fontClockGiant); m_fontClockGiant = nullptr; }

    if (m_renderer) { SDL_DestroyRenderer(m_renderer); m_renderer = nullptr; }
    if (m_window)   { SDL_DestroyWindow(m_window);     m_window = nullptr; }

    TTF_Quit();
    IMG_Quit();
    SDL_Quit();
}

void UiRenderer::invalidateCoverCache() {
    for (auto& kv : m_coverCache) {
        if (kv.second) SDL_DestroyTexture(kv.second);
    }
    m_coverCache.clear();
}

void UiRenderer::clearTextCache() {
    for (auto& kv : m_textCache) {
        if (kv.second.tex) SDL_DestroyTexture(kv.second.tex);
    }
    m_textCache.clear();
}

SDL_Texture* UiRenderer::getCoverTexture(const Playlist& pl) {
    if (pl.cover_file.empty() || !m_renderer) return nullptr;
    std::string key = pl.id + "/" + pl.cover_file;
    auto it = m_coverCache.find(key);
    if (it != m_coverCache.end()) return it->second;

    std::string fullPath = m_baseDir + "/playlists/" + pl.id + "/" + pl.cover_file;
    SDL_Surface* surf = IMG_Load(fullPath.c_str());
    if (!surf) {
        m_coverCache[key] = nullptr;
        return nullptr;
    }
    SDL_Texture* tex = SDL_CreateTextureFromSurface(m_renderer, surf);
    SDL_FreeSurface(surf);
    m_coverCache[key] = tex;
    return tex;
}

SDL_Color UiRenderer::parseHexColor(const std::string& hex, SDL_Color fallback) {
    if (hex.size() == 7 && hex[0] == '#') {
        unsigned int r = 0, g = 0, b = 0;
        if (std::sscanf(hex.c_str() + 1, "%02x%02x%02x", &r, &g, &b) == 3) {
            return SDL_Color{static_cast<Uint8>(r), static_cast<Uint8>(g), static_cast<Uint8>(b), 255};
        }
    }
    return fallback;
}

std::string UiRenderer::formatTime(double seconds) {
    if (seconds < 0.0) seconds = 0.0;
    int total = static_cast<int>(seconds);
    int h = total / 3600;
    int m = (total % 3600) / 60;
    int s = total % 60;
    char buf[32];
    if (h > 0) {
        std::snprintf(buf, sizeof(buf), "%d:%02d:%02d", h, m, s);
    } else {
        std::snprintf(buf, sizeof(buf), "%02d:%02d", m, s);
    }
    return std::string(buf);
}

void UiRenderer::getClock12HourParts(std::string& outTime, std::string& outAmPm) {
    time_t now = time(nullptr);
    struct tm* lt = localtime(&now);
    if (!lt) {
        outTime = "--:--";
        outAmPm = "";
        return;
    }
    int hour24 = lt->tm_hour;
    outAmPm = (hour24 >= 12) ? "PM" : "AM";
    int hour12 = hour24 % 12;
    if (hour12 == 0) hour12 = 12;
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%d:%02d", hour12, lt->tm_min);
    outTime = buf;
}

std::string UiRenderer::formatClock12Hour() {
    std::string t, ampm;
    getClock12HourParts(t, ampm);
    return ampm.empty() ? t : (t + " " + ampm);
}

std::string UiRenderer::formatDateLong() {
    time_t now = time(nullptr);
    struct tm lt {};
    localtime_r(&now, &lt);
    char buf[64] = "";
    if (std::strftime(buf, sizeof(buf), "%A, %B %d", &lt) == 0) {
        return "";
    }
    // Strip leading zero from day of month (e.g. "December 05" -> "December 5")
    std::string out(buf);
    size_t sp = out.rfind(' ');
    if (sp != std::string::npos && sp + 2 < out.size() && out[sp + 1] == '0') {
        out.erase(sp + 1, 1);
    }
    return out;
}

void UiRenderer::drawText(TTF_Font* font, const std::string& text, int x, int y,
                          SDL_Color color, int maxWidth, bool centerX) {
    if (!font || text.empty() || !m_renderer) return;

    std::string display = text;
    if (maxWidth > 20) {
        int tw = 0, th = 0;
        TTF_SizeUTF8(font, display.c_str(), &tw, &th);
        while (tw > maxWidth && display.size() > 4) {
            display.pop_back();
            // Avoid slicing UTF-8 continuation bytes
            while (!display.empty() && (static_cast<unsigned char>(display.back()) & 0xC0) == 0x80) {
                display.pop_back();
            }
            std::string candidate = display + "...";
            TTF_SizeUTF8(font, candidate.c_str(), &tw, &th);
            if (tw <= maxWidth) {
                display = candidate;
                break;
            }
        }
    }

    // Cache rendered text textures so 60 FPS UI doesn't re-rasterize ~35 TTF surfaces every frame
    char keyBuf[64];
    std::snprintf(keyBuf, sizeof(keyBuf), "%p|%02x%02x%02x%02x|",
                  static_cast<const void*>(font), color.r, color.g, color.b, color.a);
    std::string cacheKey = std::string(keyBuf) + display;

    auto it = m_textCache.find(cacheKey);
    if (it == m_textCache.end()) {
        if (m_textCache.size() >= 192) {
            clearTextCache();
        }
        SDL_Surface* surf = TTF_RenderUTF8_Blended(font, display.c_str(), color);
        if (!surf) return;
        SDL_Texture* tex = SDL_CreateTextureFromSurface(m_renderer, surf);
        CachedText entry{tex, surf->w, surf->h};
        SDL_FreeSurface(surf);
        if (!entry.tex) return;
        it = m_textCache.emplace(std::move(cacheKey), entry).first;
    }

    const CachedText& ct = it->second;
    SDL_Rect dst{centerX ? (x - ct.w / 2) : x, y, ct.w, ct.h};
    SDL_RenderCopy(m_renderer, ct.tex, nullptr, &dst);
}

void UiRenderer::drawYotoPixelArt(int x, int y, int size, const std::string& iconName,
                                  SDL_Color tint, const std::array<float, 16>& eqBars, bool isPlaying) {
    // Dark Yoto LED-matrix bezel
    drawRoundedPanel(m_renderer, x, y, size, size, 28, {20, 23, 32, 255});
    drawRoundedOutline(m_renderer, x, y, size, size, 28, {54, 62, 82, 255});

    const PixelIconDef* def = findPixelIcon(iconName);
    const int gridN = 10;
    const int artArea = static_cast<int>(size * 0.64f);
    const int cell = artArea / gridN;
    const int startX = x + (size - cell * gridN) / 2;
    const int startY = y + 36;

    // Gentle breathing pulse while playing
    float pulse = isPlaying ? (0.88f + 0.12f * std::sin(SDL_GetTicks() * 0.005f)) : 0.72f;

    for (int row = 0; row < gridN; ++row) {
        for (int col = 0; col < gridN; ++col) {
            char ch = def->rows[row][col];
            int cx = startX + col * cell + cell / 2;
            int cy = startY + row * cell + cell / 2;
            int rad = std::max(3, cell / 2 - 4);
            if (ch == '.') {
                // Subtle unlit LED dot
                filledCircleRGBA(m_renderer, cx, cy, rad / 2, 36, 40, 54, 150);
            } else if (ch == '#') {
                Uint8 r = static_cast<Uint8>(std::min(255.0f, tint.r * pulse));
                Uint8 g = static_cast<Uint8>(std::min(255.0f, tint.g * pulse));
                Uint8 b = static_cast<Uint8>(std::min(255.0f, tint.b * pulse));
                filledCircleRGBA(m_renderer, cx, cy, rad + 2, r, g, b, 55);
                filledCircleRGBA(m_renderer, cx, cy, rad, r, g, b, 255);
            } else if (ch == '*') {
                filledCircleRGBA(m_renderer, cx, cy, rad + 2, 255, 224, 102, 70);
                filledCircleRGBA(m_renderer, cx, cy, rad, 255, 224, 102, 255);
            }
        }
    }

    // Live 16-bar Yoto LED equalizer along the bottom of the pixel display
    const int eqW = size - 64;
    const int eqH = 56;
    const int eqX = x + 32;
    const int eqY = y + size - eqH - 22;
    const int barGap = 4;
    const int barW = (eqW - barGap * 15) / 16;

    for (int i = 0; i < 16; ++i) {
        float lvl = std::clamp(eqBars[i], 0.06f, 1.0f);
        int bh = std::max(6, static_cast<int>(lvl * eqH));
        int bx = eqX + i * (barW + barGap);
        int by = eqY + (eqH - bh);
        roundedBoxRGBA(m_renderer, bx, by, bx + barW, eqY + eqH, 3,
                       tint.r, tint.g, tint.b, isPlaying ? 235 : 95);
    }
}

void UiRenderer::drawTopBar(const UiState& state) {
    drawRoundedPanel(m_renderer, 0, 0, kScreenW, 66, 0, {22, 26, 36, 255});
    hlineRGBA(m_renderer, 0, kScreenW, 66, 48, 55, 72, 255);

    // Brand badge
    drawRoundedPanel(m_renderer, 24, 13, 40, 40, 10, {255, 112, 67, 255});
    drawText(m_fontHeading, "Y", 44, 15, {255, 255, 255, 255}, 0, true);
    drawText(m_fontHeading, "YotoSwitch", 74, 16, {250, 246, 240, 255});

    // NFC status pill
    SDL_Color nfcDot = {255, 193, 7, 255};
    std::string nfcLabel = "NFC: No Reader";
    if (state.nfc.tag_present) {
        nfcDot = {41, 182, 246, 255};
        nfcLabel = "NFC Card Active";
    } else if (state.nfc.device_count > 0 && state.nfc.nfc_enabled) {
        nfcDot = {102, 187, 106, 255};
        nfcLabel = "NFC Ready";
    }
    drawRoundedPanel(m_renderer, 252, 16, 185, 34, 17, {34, 40, 54, 255});
    filledCircleRGBA(m_renderer, 270, 33, 6, nfcDot.r, nfcDot.g, nfcDot.b, 255);
    drawText(m_fontSmall, nfcLabel, 286, 21, {225, 230, 240, 255});

    // Clock (center — 12-hour AM/PM, tappable to toggle Screen Dim / Night Mode!)
    std::string clockStr = formatClock12Hour();
    SDL_Rect clockHit{kScreenW / 2 - 74, 10, 148, 46};
    drawText(m_fontHeading, clockStr, kScreenW / 2, 16, {255, 248, 236, 255}, 0, true);
    m_hitBoxes.push_back({clockHit, TouchAction::ToggleScreenDim, 0});

    // Web server pill (tappable to open QR!)
    SDL_Rect serverBtn{724, 14, 258, 38};
    drawRoundedPanel(m_renderer, serverBtn.x, serverBtn.y, serverBtn.w, serverBtn.h, 19, {34, 44, 62, 255});
    drawRoundedOutline(m_renderer, serverBtn.x, serverBtn.y, serverBtn.w, serverBtn.h, 19, {41, 182, 246, 180});
    std::string urlShort = state.server_url.empty() ? "Server Starting..." : state.server_url;
    drawText(m_fontSmall, urlShort, serverBtn.x + serverBtn.w / 2, serverBtn.y + 8, {160, 224, 255, 255}, serverBtn.w - 20, true);
    m_hitBoxes.push_back({serverBtn, TouchAction::OpenServerQr, 0});

    // Volume pill
    int volPct = static_cast<int>(std::round(state.audio.volume * 100.0f));
    drawRoundedPanel(m_renderer, 994, 14, 112, 38, 19, {34, 40, 54, 255});
    drawText(m_fontSmall, "VOL " + std::to_string(volPct) + "%", 994 + 56, 22, {255, 213, 79, 255}, 0, true);

    // Battery pill (visual icon + percentage + charging indicator)
    const int batX = 1118;
    const int batW = 138;
    drawRoundedPanel(m_renderer, batX, 14, batW, 38, 19, {34, 40, 54, 255});

    int pct = std::clamp(state.battery_percent, 0, 100);
    SDL_Color batCol = {102, 187, 106, 255}; // Green
    if (state.battery_charging) {
        batCol = {79, 195, 247, 255};        // Bright cyan while charging
    } else if (pct <= 15) {
        batCol = {239, 83, 80, 255};         // Red when low
    } else if (pct <= 35) {
        batCol = {255, 183, 77, 255};        // Amber
    }

    // Battery outline + terminal nub
    const int icoX = batX + 14;
    const int icoY = 23;
    const int icoW = 36;
    const int icoH = 20;
    roundedRectangleRGBA(m_renderer, icoX, icoY, icoX + icoW, icoY + icoH, 4, 180, 190, 210, 255);
    boxRGBA(m_renderer, icoX + icoW + 1, icoY + 5, icoX + icoW + 4, icoY + icoH - 5, 180, 190, 210, 255);

    if (state.battery_percent >= 0) {
        int fillW = std::max(2, static_cast<int>(((icoW - 6) * pct) / 100));
        roundedBoxRGBA(m_renderer, icoX + 3, icoY + 3, icoX + 3 + fillW, icoY + icoH - 3, 2,
                       batCol.r, batCol.g, batCol.b, 255);
        std::string batLabel = std::to_string(pct) + "%" + (state.battery_charging ? "+" : "");
        drawText(m_fontSmall, batLabel, icoX + icoW + 12, 22,
                 state.battery_charging ? SDL_Color{129, 212, 250, 255}
                                        : (pct <= 15 ? SDL_Color{255, 138, 128, 255} : SDL_Color{225, 232, 246, 255}));
    } else {
        drawText(m_fontSmall, "--%", icoX + icoW + 14, 22, {160, 170, 190, 255});
    }
}

void UiRenderer::drawMainStage(const UiState& state) {
    // Locate active playlist & track
    const Playlist* activePl = nullptr;
    for (const auto& pl : state.playlists) {
        if (pl.id == state.active_playlist_id) {
            activePl = &pl;
            break;
        }
    }
    if (!activePl && !state.playlists.empty()) {
        activePl = &state.playlists[0];
    }

    SDL_Color theme = activePl ? parseHexColor(activePl->color) : SDL_Color{255, 112, 67, 255};

    // Left: Yoto Card Body Frame (warm tactile cream card chassis!)
    const int cardX = 48;
    const int cardY = 98;
    const int cardW = 452;
    const int cardH = 528;

    drawRoundedPanel(m_renderer, cardX, cardY, cardW, cardH, 34, {247, 242, 234, 255});
    // Top decorative card-slot bar
    drawRoundedPanel(m_renderer, cardX + 126, cardY + 14, 200, 10, 5, {60, 66, 80, 255});

    // Artwork / Yoto Pixel Display inside chassis
    const int artSize = 388;
    const int artX = cardX + (cardW - artSize) / 2;
    const int artY = cardY + 42;

    SDL_Texture* coverTex = activePl ? getCoverTexture(*activePl) : nullptr;
    if (coverTex) {
        drawRoundedPanel(m_renderer, artX - 4, artY - 4, artSize + 8, artSize + 8, 22, {24, 28, 38, 255});
        int cw = 0, ch = 0;
        SDL_QueryTexture(coverTex, nullptr, nullptr, &cw, &ch);
        int side = std::min(cw, ch);
        SDL_Rect src{(cw - side) / 2, (ch - side) / 2, side, side};
        SDL_Rect dst{artX, artY, artSize, artSize};
        SDL_RenderCopy(m_renderer, coverTex, (side > 0) ? &src : nullptr, &dst);
        // Subtle equalizer overlay along bottom of cover art
        if (state.audio.playing) {
            drawRoundedPanel(m_renderer, artX + 16, artY + artSize - 50, artSize - 32, 38, 12, {16, 20, 28, 185});
            for (int i = 0; i < 16; ++i) {
                int bh = std::max(4, static_cast<int>(state.audio.eq_bars[i] * 26));
                int bx = artX + 28 + i * 21;
                roundedBoxRGBA(m_renderer, bx, artY + artSize - 18 - bh, bx + 14, artY + artSize - 18, 3,
                               theme.r, theme.g, theme.b, 240);
            }
        }
    } else {
        std::string iconName = activePl ? activePl->icon : "music";
        drawYotoPixelArt(artX, artY, artSize, iconName, theme, state.audio.eq_bars, state.audio.playing);
    }

    // Two iconic Yoto physical dial graphics under the screen (tappable for Vol- / Vol+!)
    SDL_Rect dialL{cardX + 34, cardY + 448, 56, 56};
    SDL_Rect dialR{cardX + cardW - 90, cardY + 448, 56, 56};
    filledCircleRGBA(m_renderer, dialL.x + 28, dialL.y + 28, 26, 255, 112, 67, 255);
    filledCircleRGBA(m_renderer, dialL.x + 28, dialL.y + 28, 20, 255, 138, 101, 255);
    drawText(m_fontHeading, "-", dialL.x + 28, dialL.y + 10, {255, 255, 255, 255}, 0, true);
    m_hitBoxes.push_back({dialL, TouchAction::VolumeDown, 0});

    filledCircleRGBA(m_renderer, dialR.x + 28, dialR.y + 28, 26, 41, 182, 246, 255);
    filledCircleRGBA(m_renderer, dialR.x + 28, dialR.y + 28, 20, 79, 195, 247, 255);
    drawText(m_fontHeading, "+", dialR.x + 28, dialR.y + 10, {255, 255, 255, 255}, 0, true);
    m_hitBoxes.push_back({dialR, TouchAction::VolumeUp, 0});

    // Center badge between dials: NFC linked card count
    int linkedCards = 0;
    if (activePl) {
        for (const auto& c : state.cards) {
            if (c.playlist_id == activePl->id) ++linkedCards;
        }
    }
    std::string cardSub = linkedCards > 0
        ? (std::to_string(linkedCards) + (linkedCards == 1 ? " NFC Card Linked" : " NFC Cards Linked"))
        : "Press [+/-] Menu to Link Card";
    drawText(m_fontSmall, cardSub, cardX + cardW / 2, cardY + 464, {72, 78, 92, 255}, 240, true);

    // Right Stage: Track Info, Progress Bar, Transport Controls, Up Next
    const int rx = 536;
    const int rw = kScreenW - rx - 48;

    // Playlist Pill + Quick Touch Action Buttons (Playlists, Cast, Menu)
    drawRoundedPanel(m_renderer, rx, cardY, 260, 42, 21, theme);
    std::string plTitle = activePl ? activePl->name : "No Playlist";
    drawText(m_fontBody, plTitle, rx + 18, cardY + 8, {255, 255, 255, 255}, 224);

    SDL_Rect btnPl{rx + rw - 428, cardY, 134, 42};
    drawRoundedPanel(m_renderer, btnPl.x, btnPl.y, btnPl.w, btnPl.h, 14, {42, 48, 64, 255});
    drawText(m_fontSmall, "Playlists", btnPl.x + btnPl.w / 2, btnPl.y + 10, {235, 240, 250, 255}, 0, true);
    m_hitBoxes.push_back({btnPl, TouchAction::OpenPlaylists, 0});

    bool castOn = state.cast.connected || state.cast.connecting;
    SDL_Rect btnCast{rx + rw - 286, cardY, 142, 42};
    drawRoundedPanel(m_renderer, btnCast.x, btnCast.y, btnCast.w, btnCast.h, 14,
                     castOn ? SDL_Color{0, 151, 167, 255} : SDL_Color{42, 48, 64, 255});
    if (castOn) {
        drawRoundedOutline(m_renderer, btnCast.x, btnCast.y, btnCast.w, btnCast.h, 14, {128, 222, 234, 255});
    }
    std::string castBtnLbl = castOn ? state.cast.device_name : "Cast";
    drawText(m_fontSmall, castBtnLbl, btnCast.x + btnCast.w / 2, btnCast.y + 10,
             castOn ? SDL_Color{255, 255, 255, 255} : SDL_Color{160, 224, 255, 255}, btnCast.w - 14, true);
    m_hitBoxes.push_back({btnCast, TouchAction::OpenCastDevices, 0});

    SDL_Rect btnMenu{rx + rw - 136, cardY, 136, 42};
    drawRoundedPanel(m_renderer, btnMenu.x, btnMenu.y, btnMenu.w, btnMenu.h, 14, {30, 136, 229, 255});
    drawText(m_fontSmall, "[+/-] Menu", btnMenu.x + btnMenu.w / 2, btnMenu.y + 10, {255, 255, 255, 255}, 0, true);
    m_hitBoxes.push_back({btnMenu, TouchAction::OpenMainMenu, 0});

    // Track Title & Artist
    std::string trackTitle = "Ready for an NFC Card";
    std::string trackSub = "Tap an NTAG215 card on the Right Stick, or upload MP3s via the Web Manager";
    if (activePl && !activePl->tracks.empty()) {
        int idx = (state.active_track_index >= 0 && state.active_track_index < static_cast<int>(activePl->tracks.size()))
                  ? state.active_track_index : 0;
        const auto& tr = activePl->tracks[idx];
        trackTitle = tr.title;
        trackSub = tr.artist.empty()
            ? ("Track " + std::to_string(idx + 1) + " of " + std::to_string(activePl->tracks.size()))
            : (tr.artist + "  •  Track " + std::to_string(idx + 1) + " of " + std::to_string(activePl->tracks.size()));
    } else if (activePl) {
        trackTitle = "Empty Playlist";
        trackSub = "Open " + state.server_url + " on your phone or PC to upload MP3s";
    }

    drawText(m_fontTitle, trackTitle, rx, cardY + 60, {255, 252, 246, 255}, rw);
    drawText(m_fontBody, trackSub, rx, cardY + 112, {164, 174, 196, 255}, rw);

    // Scrubbable Progress Bar
    const int barY = cardY + 168;
    const int barH = 18;
    m_progressBarRect = {rx, barY - 10, rw, barH + 20};
    drawRoundedPanel(m_renderer, rx, barY, rw, barH, 9, {42, 48, 64, 255});

    double frac = (state.audio.duration_sec > 0.0)
        ? std::clamp(state.audio.position_sec / state.audio.duration_sec, 0.0, 1.0)
        : 0.0;
    int fillW = std::max(18, static_cast<int>(frac * rw));
    if (state.audio.loaded) {
        drawRoundedPanel(m_renderer, rx, barY, fillW, barH, 9, theme);
        int knobX = std::clamp(rx + static_cast<int>(frac * rw), rx + 10, rx + rw - 10);
        filledCircleRGBA(m_renderer, knobX, barY + barH / 2, 13, 255, 252, 246, 255);
        filledCircleRGBA(m_renderer, knobX, barY + barH / 2, 7, theme.r, theme.g, theme.b, 255);
    }

    // Time labels + Repeat/Shuffle badges
    std::string elapsedStr = formatTime(state.audio.position_sec);
    if (state.scrubbing_ff) elapsedStr += "  >> FF";
    else if (state.scrubbing_rw) elapsedStr += "  << RW";
    drawText(m_fontSmall, elapsedStr, rx, barY + 28, {220, 226, 240, 255});
    std::string totalStr = formatTime(state.audio.duration_sec);
    drawText(m_fontSmall, totalStr, rx + rw - 62, barY + 28, {160, 170, 190, 255});

    // Repeat & Shuffle toggle pills
    const char* repStr = (state.repeat_mode == RepeatMode::Off) ? "Repeat: Off"
                       : (state.repeat_mode == RepeatMode::Playlist) ? "Repeat: All" : "Repeat: 1";
    SDL_Rect repBtn{rx + rw / 2 - 140, barY + 24, 132, 30};
    drawRoundedPanel(m_renderer, repBtn.x, repBtn.y, repBtn.w, repBtn.h, 15,
                     state.repeat_mode != RepeatMode::Off ? SDL_Color{56, 70, 96, 255} : SDL_Color{34, 38, 52, 255});
    drawText(m_fontSmall, repStr, repBtn.x + repBtn.w / 2, repBtn.y + 4, {220, 228, 245, 255}, 0, true);
    m_hitBoxes.push_back({repBtn, TouchAction::ToggleRepeat, 0});

    SDL_Rect shufBtn{rx + rw / 2 + 8, barY + 24, 132, 30};
    drawRoundedPanel(m_renderer, shufBtn.x, shufBtn.y, shufBtn.w, shufBtn.h, 15,
                     state.shuffle ? SDL_Color{56, 70, 96, 255} : SDL_Color{34, 38, 52, 255});
    drawText(m_fontSmall, state.shuffle ? "Shuffle: On" : "Shuffle: Off",
             shufBtn.x + shufBtn.w / 2, shufBtn.y + 4, {220, 228, 245, 255}, 0, true);
    m_hitBoxes.push_back({shufBtn, TouchAction::ToggleShuffle, 0});

    // Big Tactile MP3 Transport Controls
    const int ctrlY = cardY + 244;
    const int centerX = rx + rw / 2;

    auto drawCtrlBtn = [&](int cx, int cy, int w, int h, const char* label, const char* hint,
                           SDL_Color bg, TouchAction act) {
        SDL_Rect rc{cx - w / 2, cy - h / 2, w, h};
        drawRoundedPanel(m_renderer, rc.x, rc.y, rc.w, rc.h, h / 2, bg);
        drawText(m_fontHeading, label, cx, cy - 22, {255, 255, 255, 255}, 0, true);
        drawText(m_fontSmall, hint, cx, cy + 10, {220, 226, 240, 220}, 0, true);
        m_hitBoxes.push_back({rc, act, 0});
    };

    auto hintFor = [&](ControlAction act) -> std::string {
        const auto& c = state.controls;
        if (c.triggers == act)   return "L / R";
        if (c.faceRight == act)  return "A / Rt";
        if (c.faceLeft == act)   return "Y / Lt";
        if (c.faceUp == act)     return "X / Up";
        if (c.faceDown == act)   return "B / Dn";
        if (c.railSL == act)     return "SL";
        if (c.railSR == act)     return "SR";
        if (c.stickClick == act) return "Click";
        if (act == ControlAction::PrevTrack && c.stickTilt == StickPlaybackMode::Tracks) return "Stick <";
        if (act == ControlAction::NextTrack && c.stickTilt == StickPlaybackMode::Tracks) return "Stick >";
        return "";
    };

    std::string hPrev = hintFor(ControlAction::PrevTrack);
    std::string hRw   = hintFor(ControlAction::Rewind);
    std::string hPlay = hintFor(ControlAction::PlayPause);
    std::string hFf   = hintFor(ControlAction::FastForward);
    std::string hNext = hintFor(ControlAction::NextTrack);

    drawCtrlBtn(centerX - 260, ctrlY + 38, 108, 76, "|<<", hPrev.c_str(), {40, 46, 62, 255}, TouchAction::PrevTrack);
    drawCtrlBtn(centerX - 138, ctrlY + 38, 108, 76, "<< 15", hRw.c_str(),
                state.scrubbing_rw ? theme : SDL_Color{40, 46, 62, 255}, TouchAction::Rewind15);

    // Giant Play / Pause circle
    SDL_Rect playRc{centerX - 54, ctrlY - 16, 108, 108};
    filledCircleRGBA(m_renderer, centerX, ctrlY + 38, 54, theme.r, theme.g, theme.b, 255);
    filledCircleRGBA(m_renderer, centerX, ctrlY + 38, 48,
                     static_cast<Uint8>(std::min(255, theme.r + 18)),
                     static_cast<Uint8>(std::min(255, theme.g + 18)),
                     static_cast<Uint8>(std::min(255, theme.b + 18)), 255);
    drawText(m_fontTitle, state.audio.playing ? "||" : ">", centerX, ctrlY + 12, {255, 255, 255, 255}, 0, true);
    drawText(m_fontSmall, hPlay, centerX, ctrlY + 56, {255, 245, 235, 220}, 0, true);
    m_hitBoxes.push_back({playRc, TouchAction::TogglePlayPause, 0});

    drawCtrlBtn(centerX + 138, ctrlY + 38, 108, 76, "15 >>", hFf.c_str(),
                state.scrubbing_ff ? theme : SDL_Color{40, 46, 62, 255}, TouchAction::FastForward15);
    drawCtrlBtn(centerX + 260, ctrlY + 38, 108, 76, ">>|", hNext.c_str(), {40, 46, 62, 255}, TouchAction::NextTrack);

    // Up Next Track Preview Box
    const int upY = cardY + 356;
    const int upH = 172;
    drawRoundedPanel(m_renderer, rx, upY, rw, upH, 20, {28, 33, 46, 255});
    drawText(m_fontSmall, "PLAYLIST TRACKS", rx + 18, upY + 12, {140, 152, 178, 255});

    if (activePl && !activePl->tracks.empty()) {
        int startIdx = std::max(0, state.active_track_index - 1);
        if (startIdx + 3 > static_cast<int>(activePl->tracks.size())) {
            startIdx = std::max(0, static_cast<int>(activePl->tracks.size()) - 3);
        }
        int shown = std::min(3, static_cast<int>(activePl->tracks.size()) - startIdx);
        for (int i = 0; i < shown; ++i) {
            int ti = startIdx + i;
            const auto& tr = activePl->tracks[ti];
            bool isCur = (ti == state.active_track_index);
            SDL_Rect rowRc{rx + 14, upY + 42 + i * 40, rw - 28, 34};
            drawRoundedPanel(m_renderer, rowRc.x, rowRc.y, rowRc.w, rowRc.h, 10,
                             isCur ? SDL_Color{48, 56, 78, 255} : SDL_Color{34, 40, 56, 180});
            std::string prefix = isCur ? "> " : (std::to_string(ti + 1) + ". ");
            drawText(m_fontSmall, prefix + tr.title, rowRc.x + 12, rowRc.y + 6,
                     isCur ? theme : SDL_Color{225, 232, 246, 255}, rowRc.w - 90);
            if (tr.duration_sec > 0.0) {
                drawText(m_fontSmall, formatTime(tr.duration_sec), rowRc.x + rowRc.w - 66, rowRc.y + 6,
                         {145, 156, 180, 255});
            }
            m_hitBoxes.push_back({rowRc, TouchAction::SelectTrackIndex, ti});
        }
    } else {
        drawText(m_fontBody, "No MP3 files in this playlist yet.", rx + 18, upY + 62, {150, 160, 182, 255});
        drawText(m_fontSmall, "Press [-] to scan the QR code and upload MP3s from your phone or PC!",
                 rx + 18, upY + 100, {120, 196, 240, 255});
    }
}

void UiRenderer::drawBottomBar(const UiState& state) {
    drawRoundedPanel(m_renderer, 0, kScreenH - 52, kScreenW, 52, 0, {22, 26, 36, 255});
    hlineRGBA(m_renderer, 0, kScreenW, kScreenH - 52, 48, 55, 72, 255);

    std::string legend;
    if (state.modal == UiModal::MainMenu) {
        legend = "[Stick] Navigate Groups   [A/Rt/Trigger] Select   [B/Dn/+/-] Close Menu";
    } else if (state.modal == UiModal::ControlSettings) {
        legend = "[Stick Up/Dn] Select Button   [A/Rt/Trigger or Stick Lt/Rt] Change Action   [B/Dn/+/-] Back";
    } else if (state.modal == UiModal::AlarmSettings) {
        legend = "[Stick Up/Dn] Field   [Stick Lt/Rt] Adjust / Pick Day   [A/Rt/Trigger] Toggle   [SL/SR] +/-5m   [B/Dn/+/-] Back";
    } else if (state.modal == UiModal::WeatherSettings) {
        legend = "[Stick Up/Dn] Select   [A/Rt/Trigger] Edit / Toggle   [B/Dn/+/-] Back";
    } else if (state.modal == UiModal::Playlists) {
        legend = "[Stick] Browse   [A/Rt/Trigger] Play   [Y/Lt] Pair NFC   [+/-] Rename   [B/Dn] Close";
    } else if (state.modal == UiModal::PairNfc) {
        legend = "Tap NTAG215 Card on Right Stick   [A/Rt/Trigger] Bind Last Card   [B/Dn/+/-] Cancel";
    } else if (state.modal == UiModal::ServerQr) {
        legend = "Scan QR Code or open URL in browser to upload MP3s & program cards   [B/Dn/+/-] Close";
    } else if (state.modal == UiModal::CastDevices) {
        legend = "[Stick] Pick Speaker   [A/Rt/Trigger] Connect   [Y/Lt] Rescan   [X/Up] Clock Mode   [B/Dn/+/-] Close";
    } else if (state.modal == UiModal::SyncSwitch) {
        legend = "[Stick] Pick Switch   [A/Rt/Trigger] Start Sync   [X/Up] Merge/Mirror   [Y/Lt] Rescan   [+/-] Type IP   [B/Dn] Back";
    } else {
        legend = "[Triggers] Play   [Stick Click] Clock/Dim   [Face Up/Dn] Vol   [Face Lt/Rt] Track   [SL/SR] Scrub   [+/-] Menu";
    }
    drawText(m_fontSmall, legend, kScreenW / 2, kScreenH - 37, {188, 198, 220, 255}, kScreenW - 40, true);
}

void UiRenderer::drawMainMenuModal(const UiState& state) {
    boxRGBA(m_renderer, 0, 0, kScreenW, kScreenH, 8, 10, 16, 215);
    const int mw = 1040, mh = 576;
    const int mx = (kScreenW - mw) / 2, my = 44;

    drawRoundedPanel(m_renderer, mx, my, mw, mh, 26, {28, 33, 46, 255});
    drawRoundedOutline(m_renderer, mx, my, mw, mh, 26, {255, 112, 67, 255});

    drawText(m_fontHeading, "YotoSwitch Menu", mx + 28, my + 14, {255, 252, 246, 255});

    SDL_Rect closeBtn{mx + mw - 122, my + 12, 96, 36};
    drawRoundedPanel(m_renderer, closeBtn.x, closeBtn.y, closeBtn.w, closeBtn.h, 12, {56, 64, 84, 255});
    drawText(m_fontSmall, "Close", closeBtn.x + closeBtn.w / 2, closeBtn.y + 7, {240, 244, 252, 255}, 0, true);
    m_hitBoxes.push_back({closeBtn, TouchAction::CloseModal, 0});

    const char* repName = (state.repeat_mode == RepeatMode::Off) ? "Off"
                        : (state.repeat_mode == RepeatMode::Playlist) ? "Playlist" : "Single";
    std::string castSub = state.cast.connected
        ? state.cast.device_name
        : (state.cast.connecting ? "Connecting..." : "Switch");

    std::string alarmSub = state.alarm.enabled
        ? ("ON " + formatAlarmTime12h(state.alarm.hour24, state.alarm.minute))
        : "Off";

    std::string weatherSub = "Set Zip";
    if (state.weather.valid) {
        char wbuf[48];
        std::snprintf(wbuf, sizeof(wbuf), "%.0f°%s • %s",
                      state.weather.temp, state.weather.use_celsius ? "C" : "F",
                      state.weather_config.zip_code.c_str());
        weatherSub = wbuf;
    } else if (!state.weather_config.zip_code.empty()) {
        weatherSub = state.weather_config.zip_code;
    }

    const int colW = 484;
    const int leftX = mx + 24;
    const int rightX = leftX + colW + 24;

    drawText(m_fontSmall, "MUSIC & AUDIO", leftX + 6, my + 66, {255, 171, 145, 255});
    drawText(m_fontSmall, "NFC & SHARING", leftX + 6, my + 322, {165, 214, 167, 255});
    drawText(m_fontSmall, "CLOCK & BEDSIDE", rightX + 6, my + 66, {129, 212, 250, 255});
    drawText(m_fontSmall, "SYSTEM", rightX + 6, my + 322, {244, 143, 177, 255});

    struct GroupedItem {
        int index;
        int x;
        int y;
        std::string title;
        std::string badge;
        SDL_Color accent;
    };

    const int rowStep = 52;
    const int g1Y = my + 94;
    const int g2Y = my + 350;

    std::vector<GroupedItem> items = {
        {0,  leftX,  g1Y + 0 * rowStep, "Playlists & Tracks",     std::to_string(state.playlists.size()) + " lists", {255, 112, 67, 255}},
        {1,  leftX,  g1Y + 1 * rowStep, "Cast to Google Home",    castSub,                                           {41, 182, 246, 255}},
        {2,  leftX,  g1Y + 2 * rowStep, "Repeat Mode",            repName,                                           {92, 107, 192, 255}},
        {3,  leftX,  g1Y + 3 * rowStep, "Shuffle Playback",       state.shuffle ? "On" : "Off",                      {38, 166, 154, 255}},
        {4,  leftX,  g2Y + 0 * rowStep, "Pair NFC Card",          std::to_string(state.cards.size()) + " linked",    {102, 187, 106, 255}},
        {5,  leftX,  g2Y + 1 * rowStep, "Sync From Switch",       state.sync.syncing ? "Syncing..." : "Wi-Fi Share", {76, 175, 80, 255}},
        {6,  leftX,  g2Y + 2 * rowStep, "Web Upload & QR",        state.server_ip.empty() ? "Offline" : state.server_ip, {255, 183, 77, 255}},
        {7,  rightX, g1Y + 0 * rowStep, "Standby Clock / Dim",    "Stick Click",                                     {171, 71, 188, 255}},
        {8,  rightX, g1Y + 1 * rowStep, "Alarm Clock",            alarmSub,                                          {255, 167, 38, 255}},
        {9,  rightX, g1Y + 2 * rowStep, "Weather & Zip Code",     weatherSub,                                        {38, 198, 218, 255}},
        {10, rightX, g2Y + 0 * rowStep, "Joy-Con Controls",       "Customize",                                       {236, 64, 122, 255}},
        {11, rightX, g2Y + 1 * rowStep, "Exit YotoSwitch",        "Save & Quit",                                     {229, 57, 53, 255}}
    };

    for (const auto& item : items) {
        bool sel = (item.index == state.main_menu_cursor);
        SDL_Rect rc{item.x, item.y, colW, 44};
        drawRoundedPanel(m_renderer, rc.x, rc.y, rc.w, rc.h, 12,
                         sel ? SDL_Color{52, 62, 86, 255} : SDL_Color{34, 40, 54, 255});
        if (sel) {
            drawRoundedOutline(m_renderer, rc.x, rc.y, rc.w, rc.h, 12, item.accent);
        }
        drawRoundedPanel(m_renderer, rc.x + 8, rc.y + 8, 8, rc.h - 16, 4, item.accent);
        drawText(m_fontBody, item.title, rc.x + 24, rc.y + 9, {252, 250, 246, 255}, 270);
        drawText(m_fontSmall, item.badge, rc.x + rc.w - 178, rc.y + 11, {168, 180, 204, 255}, 168);
        m_hitBoxes.push_back({rc, TouchAction::SelectMainMenuIndex, item.index});
    }
}

void UiRenderer::drawAlarmModal(const UiState& state) {
    boxRGBA(m_renderer, 0, 0, kScreenW, kScreenH, 8, 10, 16, 215);
    const int mw = 860, mh = 590;
    const int mx = (kScreenW - mw) / 2, my = 38;

    drawRoundedPanel(m_renderer, mx, my, mw, mh, 26, {28, 33, 46, 255});
    drawRoundedOutline(m_renderer, mx, my, mw, mh, 26, {255, 167, 38, 255});

    drawText(m_fontHeading, "Wake-Up Alarm Clock", mx + 28, my + 16, {255, 252, 246, 255});

    std::string summary = state.alarm.enabled
        ? ("Armed: " + formatAlarmTime12h(state.alarm.hour24, state.alarm.minute) +
           "  •  " + formatAlarmSchedule(state.alarm) +
           "  •  " + std::to_string(static_cast<int>(std::round(state.alarm.volume * 100.0f))) + "% Vol")
        : "Alarm is currently OFF";
    drawText(m_fontSmall, summary, mx + 28, my + 52,
             state.alarm.enabled ? SDL_Color{255, 213, 79, 255} : SDL_Color{160, 172, 196, 255}, mw - 160);

    SDL_Rect closeBtn{mx + mw - 118, my + 16, 92, 38};
    drawRoundedPanel(m_renderer, closeBtn.x, closeBtn.y, closeBtn.w, closeBtn.h, 12, {56, 64, 84, 255});
    drawText(m_fontSmall, "Back", closeBtn.x + closeBtn.w / 2, closeBtn.y + 8, {240, 244, 252, 255}, 0, true);
    m_hitBoxes.push_back({closeBtn, TouchAction::CloseModal, 0});

    int h12 = state.alarm.hour24 % 12;
    if (h12 == 0) h12 = 12;
    std::string hourStr = std::to_string(h12) + (state.alarm.hour24 >= 12 ? " PM" : " AM");
    char minBuf[16];
    std::snprintf(minBuf, sizeof(minBuf), ":%02d", state.alarm.minute);

    std::string plName = "(Current / First Playlist)";
    for (const auto& pl : state.playlists) {
        if (pl.id == state.alarm.playlist_id) {
            plName = pl.name;
            break;
        }
    }
    std::string volStr = std::to_string(static_cast<int>(std::round(state.alarm.volume * 100.0f))) + "%";

    struct AlarmRow {
        const char* label;
        std::string value;
        bool isDays = false;
        bool isAction = false;
    };
    std::vector<AlarmRow> rows = {
        {"Alarm Enabled",    state.alarm.enabled ? "ON" : "OFF", false, false},
        {"Wake-Up Hour",     hourStr, false, false},
        {"Wake-Up Minute",   minBuf, false, false},
        {"Repeat Schedule",  formatAlarmSchedule(state.alarm), false, false},
        {"Repeat Days",      "", true, false},
        {"Wake-Up Playlist", plName, false, false},
        {"Alarm Volume",     volStr, false, false},
        {"Test Alarm Now",   "Play wake-up playlist at alarm volume", false, true}
    };

    static const char* kDayLabels[7] = {"Su", "Mo", "Tu", "We", "Th", "Fr", "Sa"};

    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        bool sel = (i == state.alarm_cursor);
        SDL_Rect rc{mx + 24, my + 86 + i * 60, mw - 48, 52};
        drawRoundedPanel(m_renderer, rc.x, rc.y, rc.w, rc.h, 13,
                         sel ? SDL_Color{52, 62, 86, 255} : SDL_Color{34, 40, 54, 255});
        if (sel) {
            drawRoundedOutline(m_renderer, rc.x, rc.y, rc.w, rc.h, 13, {255, 167, 38, 255});
        }

        drawText(m_fontBody, rows[i].label, rc.x + 18, rc.y + 13,
                 rows[i].isAction ? SDL_Color{129, 212, 250, 255} : SDL_Color{250, 248, 244, 255}, 320);

        if (rows[i].isDays) {
            const int pillW = 54, pillGap = 8;
            const int totalW = 7 * pillW + 6 * pillGap;
            const int startX = rc.x + rc.w - totalW - 14;
            for (int d = 0; d < 7; ++d) {
                bool dayOn = state.alarm.repeat && ((state.alarm.days_mask & (1u << d)) != 0);
                bool dayFocused = sel && (state.alarm_day_cursor == d);
                SDL_Rect drc{startX + d * (pillW + pillGap), rc.y + 8, pillW, 36};
                SDL_Color bg = dayOn ? SDL_Color{255, 152, 0, 255} : SDL_Color{26, 30, 42, 255};
                drawRoundedPanel(m_renderer, drc.x, drc.y, drc.w, drc.h, 10, bg);
                if (dayFocused) {
                    drawRoundedOutline(m_renderer, drc.x, drc.y, drc.w, drc.h, 10, {255, 255, 255, 255});
                }
                drawText(m_fontSmall, kDayLabels[d], drc.x + drc.w / 2, drc.y + 7,
                         dayOn ? SDL_Color{18, 22, 30, 255} : SDL_Color{160, 172, 196, 255}, 0, true);
                m_hitBoxes.push_back({drc, TouchAction::AlarmToggleDay, d});
            }
        } else {
            std::string valStr = rows[i].isAction ? rows[i].value : ("<  " + rows[i].value + "  >");
            SDL_Color pillBg = (i == 0 && state.alarm.enabled)
                ? SDL_Color{46, 125, 76, 255}
                : (sel ? SDL_Color{68, 52, 36, 255} : SDL_Color{26, 30, 42, 255});
            SDL_Color valCol = (i == 0 && state.alarm.enabled)
                ? SDL_Color{255, 255, 255, 255}
                : (rows[i].isAction ? SDL_Color{255, 213, 79, 255} : SDL_Color{129, 212, 250, 255});
            drawRoundedPanel(m_renderer, rc.x + rc.w - 384, rc.y + 8, 370, 36, 10, pillBg);
            drawText(m_fontSmall, valStr, rc.x + rc.w - 199, rc.y + 14, valCol, 350, true);
            m_hitBoxes.push_back({rc, TouchAction::AlarmRowAction, i});
        }
    }
}

void UiRenderer::drawWeatherModal(const UiState& state) {
    boxRGBA(m_renderer, 0, 0, kScreenW, kScreenH, 8, 10, 16, 215);
    const int mw = 780, mh = 490;
    const int mx = (kScreenW - mw) / 2, my = 86;

    drawRoundedPanel(m_renderer, mx, my, mw, mh, 26, {28, 33, 46, 255});
    drawRoundedOutline(m_renderer, mx, my, mw, mh, 26, {38, 198, 218, 255});

    drawText(m_fontHeading, "Weather Settings (Open-Meteo)", mx + 28, my + 18, {255, 252, 246, 255});

    SDL_Rect closeBtn{mx + mw - 118, my + 16, 92, 38};
    drawRoundedPanel(m_renderer, closeBtn.x, closeBtn.y, closeBtn.w, closeBtn.h, 12, {56, 64, 84, 255});
    drawText(m_fontSmall, "Back", closeBtn.x + closeBtn.w / 2, closeBtn.y + 8, {240, 244, 252, 255}, 0, true);
    m_hitBoxes.push_back({closeBtn, TouchAction::CloseModal, 0});

    drawRoundedPanel(m_renderer, mx + 24, my + 72, mw - 48, 114, 16, {22, 26, 36, 255});
    if (state.weather.valid) {
        std::string loc = state.weather.location_name.empty() ? state.weather_config.zip_code : state.weather.location_name;
        drawText(m_fontSmall, loc, mx + 44, my + 84, {129, 212, 250, 255}, mw - 96);
        char bigBuf[96];
        std::snprintf(bigBuf, sizeof(bigBuf), "%.0f°%s  •  %s",
                      state.weather.temp, state.weather.use_celsius ? "C" : "F",
                      state.weather.condition_text.c_str());
        drawText(m_fontTitle, bigBuf, mx + 44, my + 108, {255, 248, 236, 255}, mw - 96);
        char hlBuf[96];
        std::snprintf(hlBuf, sizeof(hlBuf), "High %.0f°   •   Low %.0f°   •   %s",
                      state.weather.temp_high, state.weather.temp_low, state.weather.status_message.c_str());
        drawText(m_fontSmall, hlBuf, mx + 44, my + 154, {168, 180, 204, 255}, mw - 96);
    } else {
        drawText(m_fontBody, state.weather_config.zip_code.empty()
                 ? "Enter a Zip Code (or city) to show live weather on the Clock screen"
                 : ("Location: " + state.weather_config.zip_code),
                 mx + 44, my + 98, {230, 236, 248, 255}, mw - 96);
        drawText(m_fontSmall, state.weather.status_message.empty() ? "Powered by Open-Meteo (free, no API key needed)" : state.weather.status_message,
                 mx + 44, my + 136, {148, 162, 188, 255}, mw - 96);
    }

    struct WRow {
        const char* label;
        std::string value;
    };
    std::vector<WRow> rows = {
        {"Zip Code or City",     state.weather_config.zip_code.empty() ? "Not set (Press to enter)" : state.weather_config.zip_code},
        {"Temperature Units",    state.weather_config.use_celsius ? "Celsius (°C)" : "Fahrenheit (°F)"},
        {"Refresh Weather Now",  state.weather.fetching ? "Updating..." : "Fetch latest from Open-Meteo"},
        {"Clear Weather Zip",    "Hide weather on Standby Clock"}
    };

    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        bool sel = (i == state.weather_cursor);
        SDL_Rect rc{mx + 24, my + 208 + i * 64, mw - 48, 54};
        drawRoundedPanel(m_renderer, rc.x, rc.y, rc.w, rc.h, 13,
                         sel ? SDL_Color{52, 62, 86, 255} : SDL_Color{34, 40, 54, 255});
        if (sel) {
            drawRoundedOutline(m_renderer, rc.x, rc.y, rc.w, rc.h, 13, {38, 198, 218, 255});
        }
        drawText(m_fontBody, rows[i].label, rc.x + 18, rc.y + 14, {250, 248, 244, 255}, 300);
        drawRoundedPanel(m_renderer, rc.x + rc.w - 354, rc.y + 9, 340, 36, 10,
                         sel ? SDL_Color{32, 66, 80, 255} : SDL_Color{26, 30, 42, 255});
        drawText(m_fontSmall, rows[i].value, rc.x + rc.w - 184, rc.y + 15, {129, 212, 250, 255}, 320, true);
        m_hitBoxes.push_back({rc, TouchAction::WeatherRowAction, i});
    }
}

void UiRenderer::drawControlSettingsModal(const UiState& state) {
    boxRGBA(m_renderer, 0, 0, kScreenW, kScreenH, 8, 10, 16, 215);
    const int mw = 820, mh = 576;
    const int mx = (kScreenW - mw) / 2, my = 50;

    drawRoundedPanel(m_renderer, mx, my, mw, mh, 26, {28, 33, 46, 255});
    drawRoundedOutline(m_renderer, mx, my, mw, mh, 26, {236, 64, 122, 255});

    drawText(m_fontHeading, "Customize Joy-Con Controls", mx + 28, my + 18, {255, 252, 246, 255});
    drawText(m_fontSmall, "Applies identically to Left & Right Joy-Con on the playback screen (saved automatically)",
             mx + 28, my + 54, {168, 180, 204, 255}, mw - 170);

    SDL_Rect closeBtn{mx + mw - 118, my + 18, 92, 38};
    drawRoundedPanel(m_renderer, closeBtn.x, closeBtn.y, closeBtn.w, closeBtn.h, 12, {56, 64, 84, 255});
    drawText(m_fontSmall, "Done", closeBtn.x + closeBtn.w / 2, closeBtn.y + 8, {240, 244, 252, 255}, 0, true);
    m_hitBoxes.push_back({closeBtn, TouchAction::CloseModal, 0});

    struct CtrlRow {
        const char* buttonLabel;
        std::string actionLabel;
        bool isReset;
    };
    const auto& c = state.controls;
    std::vector<CtrlRow> rows = {
        {"Top Triggers (L / ZL / R / ZR)", controlActionName(c.triggers), false},
        {"Stick Click (L3 / R3)",          controlActionName(c.stickClick), false},
        {"Face Up (D-Pad Up / X)",         controlActionName(c.faceUp), false},
        {"Face Down (D-Pad Down / B)",     controlActionName(c.faceDown), false},
        {"Face Right (D-Pad Right / A)",   controlActionName(c.faceRight), false},
        {"Face Left (D-Pad Left / Y)",     controlActionName(c.faceLeft), false},
        {"Rail SL (Side Bumper)",          controlActionName(c.railSL), false},
        {"Rail SR (Side Bumper)",          controlActionName(c.railSR), false},
        {"Analog Stick Tilt",              stickPlaybackModeName(c.stickTilt), false},
        {"Reset All Controls to Defaults", "Restore kid-friendly defaults", true}
    };

    const int totalRows = static_cast<int>(rows.size());
    const int maxVisible = 8;
    int offset = std::max(0, state.control_settings_cursor - (maxVisible - 2));
    if (offset + maxVisible > totalRows) offset = std::max(0, totalRows - maxVisible);

    for (int i = 0; i < maxVisible && (offset + i) < totalRows; ++i) {
        int idx = offset + i;
        bool sel = (idx == state.control_settings_cursor);
        SDL_Rect rc{mx + 24, my + 88 + i * 58, mw - 48, 50};
        drawRoundedPanel(m_renderer, rc.x, rc.y, rc.w, rc.h, 13,
                         sel ? SDL_Color{52, 62, 86, 255} : SDL_Color{34, 40, 54, 255});
        if (sel) {
            drawRoundedOutline(m_renderer, rc.x, rc.y, rc.w, rc.h, 13,
                               rows[idx].isReset ? SDL_Color{255, 112, 67, 255} : SDL_Color{236, 64, 122, 255});
        }

        drawText(m_fontBody, rows[idx].buttonLabel, rc.x + 18, rc.y + 12,
                 rows[idx].isReset ? SDL_Color{255, 171, 145, 255} : SDL_Color{250, 248, 244, 255}, 410);

        std::string valStr = rows[idx].isReset ? rows[idx].actionLabel : ("<  " + rows[idx].actionLabel + "  >");
        drawRoundedPanel(m_renderer, rc.x + rc.w - 308, rc.y + 7, 294, 36, 10,
                         sel ? SDL_Color{72, 46, 70, 255} : SDL_Color{26, 30, 42, 255});
        drawText(m_fontSmall, valStr, rc.x + rc.w - 161, rc.y + 13,
                 rows[idx].isReset ? SDL_Color{255, 183, 77, 255} : SDL_Color{129, 212, 250, 255}, 276, true);
        m_hitBoxes.push_back({rc, TouchAction::CycleControlSettingIndex, idx});
    }
}

void UiRenderer::drawSyncModal(const UiState& state) {
    boxRGBA(m_renderer, 0, 0, kScreenW, kScreenH, 8, 10, 16, 215);
    const int mw = 840, mh = 550;
    const int mx = (kScreenW - mw) / 2, my = 56;

    drawRoundedPanel(m_renderer, mx, my, mw, mh, 26, {28, 33, 46, 255});
    drawRoundedOutline(m_renderer, mx, my, mw, mh, 26, {102, 187, 106, 255});

    drawText(m_fontHeading, "Sync From Another Switch", mx + 28, my + 20, {255, 252, 246, 255});
    drawText(m_fontSmall, "Copies playlists, MP3s, covers & NFC card mappings over Wi-Fi (this Switch: " + state.server_ip + ")",
             mx + 28, my + 56, {168, 180, 204, 255}, mw - 56);

    // Top control buttons: Mode toggle, Rescan, Type IP, Back
    SDL_Rect modeBtn{mx + 28, my + 90, 244, 38};
    bool isMirror = (state.sync_selected_mode == SyncMode::Mirror);
    drawRoundedPanel(m_renderer, modeBtn.x, modeBtn.y, modeBtn.w, modeBtn.h, 12,
                     isMirror ? SDL_Color{180, 82, 48, 255} : SDL_Color{46, 125, 76, 255});
    drawText(m_fontSmall, isMirror ? "Mode: Exact Mirror [X]" : "Mode: Smart Merge [X]",
             modeBtn.x + modeBtn.w / 2, modeBtn.y + 8, {255, 255, 255, 255}, 0, true);
    m_hitBoxes.push_back({modeBtn, TouchAction::ToggleSyncMode, 0});

    SDL_Rect scanBtn{mx + 284, my + 90, 146, 38};
    drawRoundedPanel(m_renderer, scanBtn.x, scanBtn.y, scanBtn.w, scanBtn.h, 12, {30, 136, 229, 255});
    drawText(m_fontSmall, state.sync.scanning ? "Scanning..." : "Rescan [Y]",
             scanBtn.x + scanBtn.w / 2, scanBtn.y + 8, {255, 255, 255, 255}, 0, true);
    m_hitBoxes.push_back({scanBtn, TouchAction::RescanSyncPeers, 0});

    SDL_Rect ipBtn{mx + 442, my + 90, 152, 38};
    drawRoundedPanel(m_renderer, ipBtn.x, ipBtn.y, ipBtn.w, ipBtn.h, 12, {68, 76, 98, 255});
    drawText(m_fontSmall, "Type IP [+/-]", ipBtn.x + ipBtn.w / 2, ipBtn.y + 8, {240, 244, 252, 255}, 0, true);
    m_hitBoxes.push_back({ipBtn, TouchAction::EnterSyncIpKeyboard, 0});

    SDL_Rect backBtn{mx + mw - 118, my + 90, 90, 38};
    drawRoundedPanel(m_renderer, backBtn.x, backBtn.y, backBtn.w, backBtn.h, 12, {56, 64, 84, 255});
    drawText(m_fontSmall, "Back", backBtn.x + backBtn.w / 2, backBtn.y + 8, {240, 244, 252, 255}, 0, true);
    m_hitBoxes.push_back({backBtn, TouchAction::CloseModal, 0});

    // Live sync progress panel (when active or finished)
    if (state.sync.syncing || state.sync.succeeded || state.sync.failed) {
        const int py = my + 144;
        drawRoundedPanel(m_renderer, mx + 28, py, mw - 56, 114, 16, {22, 26, 36, 255});
        SDL_Color stCol = state.sync.failed ? SDL_Color{239, 83, 80, 255}
                        : (state.sync.succeeded ? SDL_Color{102, 187, 106, 255} : SDL_Color{129, 212, 250, 255});
        drawText(m_fontBody, state.sync.status_message, mx + 44, py + 12, stCol, mw - 180);

        int pct = (state.sync.total_items > 0)
            ? std::clamp((state.sync.completed_items * 100) / state.sync.total_items, 0, 100)
            : 0;
        drawRoundedPanel(m_renderer, mx + 44, py + 52, mw - 88, 16, 8, {42, 48, 64, 255});
        int fillW = std::max(14, ((mw - 88) * pct) / 100);
        drawRoundedPanel(m_renderer, mx + 44, py + 52, fillW, 16, 8, stCol);

        std::string sub = "Playlists: " + std::to_string(state.sync.playlists_synced) +
                          "   New MP3s: " + std::to_string(state.sync.tracks_downloaded) +
                          "   Skipped: " + std::to_string(state.sync.tracks_skipped) +
                          "   NFC Cards: " + std::to_string(state.sync.cards_synced);
        drawText(m_fontSmall, sub, mx + 44, py + 78, {180, 192, 214, 255}, mw - 180);

        if (state.sync.syncing) {
            SDL_Rect cancelBtn{mx + mw - 144, py + 12, 100, 34};
            drawRoundedPanel(m_renderer, cancelBtn.x, cancelBtn.y, cancelBtn.w, cancelBtn.h, 10, {211, 47, 47, 255});
            drawText(m_fontSmall, "Cancel", cancelBtn.x + cancelBtn.w / 2, cancelBtn.y + 6, {255, 255, 255, 255}, 0, true);
            m_hitBoxes.push_back({cancelBtn, TouchAction::CancelSync, 0});
        }
    }

    // Discovered / Saved Peer Switch List
    const int listY = (state.sync.syncing || state.sync.succeeded || state.sync.failed) ? (my + 274) : (my + 148);
    const int maxRows = (state.sync.syncing || state.sync.succeeded || state.sync.failed) ? 4 : 6;
    if (state.sync_peers.empty()) {
        drawText(m_fontBody,
                 state.sync.scanning
                     ? "Searching Wi-Fi for another Switch running YotoSwitch..."
                     : "No other Switches found yet.",
                 kScreenW / 2, listY + 46, {190, 200, 222, 255}, mw - 80, true);
        drawText(m_fontSmall,
                 "Open YotoSwitch on the other Switch, then press [Y] Rescan or [+/-] Type IP.",
                 kScreenW / 2, listY + 86, {140, 152, 178, 255}, mw - 80, true);
    } else {
        for (int i = 0; i < maxRows && i < static_cast<int>(state.sync_peers.size()); ++i) {
            const auto& p = state.sync_peers[i];
            bool sel = (i == state.sync_cursor);
            SDL_Rect rc{mx + 28, listY + i * 64, mw - 56, 56};
            drawRoundedPanel(m_renderer, rc.x, rc.y, rc.w, rc.h, 14,
                             sel ? SDL_Color{50, 62, 86, 255} : SDL_Color{34, 40, 54, 255});
            if (sel) drawRoundedOutline(m_renderer, rc.x, rc.y, rc.w, rc.h, 14, {102, 187, 106, 255});
            drawText(m_fontBody, "YotoSwitch @ " + p.ip + ":" + std::to_string(p.port),
                     rc.x + 18, rc.y + 6, {252, 250, 246, 255}, rc.w - 170);
            std::string det = (p.saved && p.playlist_count == 0)
                ? "Last synced Switch (press A to sync)"
                : (std::to_string(p.playlist_count) + " playlists  •  " + std::to_string(p.card_count) + " NFC cards");
            drawText(m_fontSmall, det, rc.x + 18, rc.y + 32, {162, 174, 198, 255}, rc.w - 170);
            drawRoundedPanel(m_renderer, rc.x + rc.w - 126, rc.y + 11, 110, 34, 12, {56, 179, 108, 255});
            drawText(m_fontSmall, "Sync Now", rc.x + rc.w - 71, rc.y + 17, {255, 255, 255, 255}, 0, true);
            m_hitBoxes.push_back({rc, TouchAction::SelectSyncPeerIndex, i});
        }
    }
}

void UiRenderer::drawPlaylistsModal(const UiState& state) {
    boxRGBA(m_renderer, 0, 0, kScreenW, kScreenH, 8, 10, 16, 200);
    const int mx = 90, my = 76, mw = kScreenW - 180, mh = kScreenH - 148;
    drawRoundedPanel(m_renderer, mx, my, mw, mh, 24, {28, 33, 46, 255});
    drawRoundedOutline(m_renderer, mx, my, mw, mh, 24, {76, 86, 110, 255});

    drawText(m_fontHeading, "Playlists & Tracks", mx + 28, my + 20, {255, 250, 242, 255});

    SDL_Rect renameBtn{mx + mw - 270, my + 16, 138, 38};
    drawRoundedPanel(m_renderer, renameBtn.x, renameBtn.y, renameBtn.w, renameBtn.h, 12, {41, 134, 204, 255});
    drawText(m_fontSmall, "Rename [+/-]", renameBtn.x + renameBtn.w / 2, renameBtn.y + 8, {255, 255, 255, 255}, 0, true);
    m_hitBoxes.push_back({renameBtn, TouchAction::RenameSelectedPlaylist, 0});

    SDL_Rect closeBtn{mx + mw - 120, my + 16, 94, 38};
    drawRoundedPanel(m_renderer, closeBtn.x, closeBtn.y, closeBtn.w, closeBtn.h, 12, {56, 64, 84, 255});
    drawText(m_fontSmall, "Close [B]", closeBtn.x + closeBtn.w / 2, closeBtn.y + 8, {240, 244, 252, 255}, 0, true);
    m_hitBoxes.push_back({closeBtn, TouchAction::CloseModal, 0});

    // Left column: playlists
    const int lx = mx + 24, ly = my + 74, lw = 430, lh = mh - 96;
    drawRoundedPanel(m_renderer, lx, ly, lw, lh, 16, {22, 26, 36, 255});

    int plCount = static_cast<int>(state.playlists.size());
    int plOffset = std::max(0, state.browser_playlist_cursor - 5);
    int maxShow = 7;
    for (int i = 0; i < maxShow && (plOffset + i) < plCount; ++i) {
        int idx = plOffset + i;
        const auto& pl = state.playlists[idx];
        bool sel = (idx == state.browser_playlist_cursor);
        SDL_Color col = parseHexColor(pl.color);
        SDL_Rect rc{lx + 12, ly + 12 + i * 62, lw - 24, 54};
        drawRoundedPanel(m_renderer, rc.x, rc.y, rc.w, rc.h, 12,
                         sel ? SDL_Color{52, 62, 86, 255} : SDL_Color{32, 38, 52, 255});
        if (sel && !state.browser_focus_tracks) {
            drawRoundedOutline(m_renderer, rc.x, rc.y, rc.w, rc.h, 12, col);
        }
        drawRoundedPanel(m_renderer, rc.x + 8, rc.y + 8, 12, rc.h - 16, 6, col);
        drawText(m_fontBody, pl.name, rc.x + 30, rc.y + 6, {250, 248, 244, 255}, rc.w - 46);
        drawText(m_fontSmall, std::to_string(pl.tracks.size()) + " tracks", rc.x + 30, rc.y + 30, {150, 162, 186, 255});
        m_hitBoxes.push_back({rc, TouchAction::SelectPlaylistIndex, idx});
    }

    // Right column: tracks of selected playlist
    const int tx = lx + lw + 20, ty = ly, tw = mw - lw - 68, th = lh;
    drawRoundedPanel(m_renderer, tx, ty, tw, th, 16, {22, 26, 36, 255});

    if (state.browser_playlist_cursor >= 0 && state.browser_playlist_cursor < plCount) {
        const auto& pl = state.playlists[state.browser_playlist_cursor];
        drawText(m_fontBody, pl.name + " (" + std::to_string(pl.tracks.size()) + ")",
                 tx + 16, ty + 14, parseHexColor(pl.color), tw - 32);

        if (pl.tracks.empty()) {
            drawText(m_fontBody, "No MP3 tracks in this playlist.", tx + 16, ty + 68, {150, 160, 182, 255});
        } else {
            int tOffset = std::max(0, state.browser_track_cursor - 5);
            for (int i = 0; i < 7 && (tOffset + i) < static_cast<int>(pl.tracks.size()); ++i) {
                int ti = tOffset + i;
                const auto& tr = pl.tracks[ti];
                bool sel = state.browser_focus_tracks && (ti == state.browser_track_cursor);
                SDL_Rect rc{tx + 12, ty + 52 + i * 54, tw - 24, 46};
                drawRoundedPanel(m_renderer, rc.x, rc.y, rc.w, rc.h, 10,
                                 sel ? SDL_Color{52, 62, 86, 255} : SDL_Color{32, 38, 52, 255});
                if (sel) drawRoundedOutline(m_renderer, rc.x, rc.y, rc.w, rc.h, 10, {255, 112, 67, 255});
                drawText(m_fontSmall, std::to_string(ti + 1) + ". " + tr.title,
                         rc.x + 14, rc.y + 12, {240, 244, 252, 255}, rc.w - 30);
                m_hitBoxes.push_back({rc, TouchAction::SelectTrackIndex, ti});
            }
        }
    }
}

void UiRenderer::drawPairModal(const UiState& state) {
    boxRGBA(m_renderer, 0, 0, kScreenW, kScreenH, 8, 10, 16, 210);
    const int mw = 740, mh = 430;
    const int mx = (kScreenW - mw) / 2, my = (kScreenH - mh) / 2 - 16;

    drawRoundedPanel(m_renderer, mx, my, mw, mh, 28, {28, 33, 46, 255});
    drawRoundedOutline(m_renderer, mx, my, mw, mh, 28, {41, 182, 246, 255});

    drawText(m_fontTitle, "Program NFC Card (NTAG215)", kScreenW / 2, my + 28, {255, 252, 246, 255}, 0, true);
    drawText(m_fontHeading, "Target Playlist: " + state.pairing_playlist_name,
             kScreenW / 2, my + 82, {255, 183, 77, 255}, mw - 60, true);

    // Animated pulsing NFC wave rings
    int cx = kScreenW / 2;
    int cy = my + 195;
    float t = std::fmod(SDL_GetTicks() * 0.0012f, 1.0f);
    for (int k = 0; k < 3; ++k) {
        float phase = std::fmod(t + k * 0.33f, 1.0f);
        int rad = 28 + static_cast<int>(phase * 64);
        Uint8 alpha = static_cast<Uint8>((1.0f - phase) * 200);
        circleRGBA(m_renderer, cx, cy, rad, 41, 182, 246, alpha);
    }
    filledCircleRGBA(m_renderer, cx, cy, 32, 41, 182, 246, 255);
    drawText(m_fontBody, "NFC", cx, cy - 13, {255, 255, 255, 255}, 0, true);

    drawText(m_fontBody, "Hold any blank NTAG215 card on your Right Joy-Con Stick",
             cx, my + 276, {225, 232, 246, 255}, 0, true);

    if (!state.nfc.last_uid.empty()) {
        drawText(m_fontSmall, "Last Scanned UID: " + state.nfc.last_uid,
                 cx, my + 314, {255, 213, 79, 255}, 0, true);

        SDL_Rect useLastBtn{cx - 210, my + 354, 240, 46};
        drawRoundedPanel(m_renderer, useLastBtn.x, useLastBtn.y, useLastBtn.w, useLastBtn.h, 14, {56, 179, 108, 255});
        drawText(m_fontSmall, "[A] Bind Last Card", useLastBtn.x + useLastBtn.w / 2, useLastBtn.y + 12,
                 {255, 255, 255, 255}, 0, true);
        m_hitBoxes.push_back({useLastBtn, TouchAction::BindLastUidNow, 0});

        SDL_Rect cancelBtn{cx + 50, my + 354, 160, 46};
        drawRoundedPanel(m_renderer, cancelBtn.x, cancelBtn.y, cancelBtn.w, cancelBtn.h, 14, {66, 74, 94, 255});
        drawText(m_fontSmall, "[B] Cancel", cancelBtn.x + cancelBtn.w / 2, cancelBtn.y + 12,
                 {240, 244, 252, 255}, 0, true);
        m_hitBoxes.push_back({cancelBtn, TouchAction::CloseModal, 0});
    } else {
        SDL_Rect cancelBtn{cx - 90, my + 354, 180, 46};
        drawRoundedPanel(m_renderer, cancelBtn.x, cancelBtn.y, cancelBtn.w, cancelBtn.h, 14, {66, 74, 94, 255});
        drawText(m_fontSmall, "[B] Cancel", cancelBtn.x + cancelBtn.w / 2, cancelBtn.y + 12,
                 {240, 244, 252, 255}, 0, true);
        m_hitBoxes.push_back({cancelBtn, TouchAction::CloseModal, 0});
    }
}

void UiRenderer::drawServerQrModal(const UiState& state) {
    boxRGBA(m_renderer, 0, 0, kScreenW, kScreenH, 8, 10, 16, 210);
    const int mw = 780, mh = 510;
    const int mx = (kScreenW - mw) / 2, my = (kScreenH - mh) / 2 - 14;

    drawRoundedPanel(m_renderer, mx, my, mw, mh, 28, {28, 33, 46, 255});
    drawRoundedOutline(m_renderer, mx, my, mw, mh, 28, {255, 112, 67, 255});

    drawText(m_fontTitle, "Web File Server & Card Programmer", kScreenW / 2, my + 24, {255, 252, 246, 255}, 0, true);
    drawText(m_fontBody, "Open on your phone or computer (same Wi-Fi network):",
             kScreenW / 2, my + 74, {178, 188, 210, 255}, 0, true);
    drawText(m_fontHeading, state.server_url, kScreenW / 2, my + 108, {128, 216, 255, 255}, 0, true);

    // Render live QR code using qrcodegen
    if (state.server_url.rfind("http://", 0) == 0) {
        uint8_t qrcode[qrcodegen_BUFFER_LEN_MAX];
        uint8_t tempBuf[qrcodegen_BUFFER_LEN_MAX];
        if (qrcodegen_encodeText(state.server_url.c_str(), tempBuf, qrcode,
                                 qrcodegen_Ecc_MEDIUM, qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX,
                                 qrcodegen_Mask_AUTO, true)) {
            int qrSize = qrcodegen_getSize(qrcode);
            int boxSize = 248;
            int quiet = 2;
            int totalModules = qrSize + quiet * 2;
            int modPx = std::max(4, boxSize / totalModules);
            int realBox = modPx * totalModules;
            int qx = (kScreenW - realBox) / 2;
            int qy = my + 158;

            drawRoundedPanel(m_renderer, qx - 10, qy - 10, realBox + 20, realBox + 20, 16, {255, 255, 255, 255});
            SDL_SetRenderDrawColor(m_renderer, 18, 22, 32, 255);
            for (int y = 0; y < qrSize; ++y) {
                for (int x = 0; x < qrSize; ++x) {
                    if (qrcodegen_getModule(qrcode, x, y)) {
                        SDL_Rect mod{qx + (x + quiet) * modPx, qy + (y + quiet) * modPx, modPx, modPx};
                        SDL_RenderFillRect(m_renderer, &mod);
                    }
                }
            }
        }
    } else {
        drawText(m_fontBody, "Connect your Switch to Wi-Fi to enable uploads.",
                 kScreenW / 2, my + 240, {255, 183, 77, 255}, 0, true);
    }

    SDL_Rect closeBtn{(kScreenW - 180) / 2, my + mh - 66, 180, 44};
    drawRoundedPanel(m_renderer, closeBtn.x, closeBtn.y, closeBtn.w, closeBtn.h, 14, {255, 112, 67, 255});
    drawText(m_fontBody, "Done [B]", closeBtn.x + closeBtn.w / 2, closeBtn.y + 9, {255, 255, 255, 255}, 0, true);
    m_hitBoxes.push_back({closeBtn, TouchAction::CloseModal, 0});
}

void UiRenderer::drawCastModal(const UiState& state) {
    boxRGBA(m_renderer, 0, 0, kScreenW, kScreenH, 8, 10, 16, 210);
    const int mw = 820, mh = 540;
    const int mx = (kScreenW - mw) / 2, my = (kScreenH - mh) / 2 - 14;

    drawRoundedPanel(m_renderer, mx, my, mw, mh, 26, {28, 33, 46, 255});
    drawRoundedOutline(m_renderer, mx, my, mw, mh, 26, {41, 182, 246, 255});

    drawText(m_fontHeading, "Audio Output & Google Home Cast", mx + 28, my + 22, {255, 252, 246, 255});

    SDL_Rect rescanBtn{mx + mw - 386, my + 18, 126, 38};
    drawRoundedPanel(m_renderer, rescanBtn.x, rescanBtn.y, rescanBtn.w, rescanBtn.h, 12, {30, 136, 229, 255});
    drawText(m_fontSmall, state.cast.scanning ? "Scanning..." : "Rescan [Y]",
             rescanBtn.x + rescanBtn.w / 2, rescanBtn.y + 8, {255, 255, 255, 255}, 0, true);
    m_hitBoxes.push_back({rescanBtn, TouchAction::RescanCastDevices, 0});

    SDL_Rect dimBtn{mx + mw - 250, my + 18, 136, 38};
    drawRoundedPanel(m_renderer, dimBtn.x, dimBtn.y, dimBtn.w, dimBtn.h, 12, {68, 56, 98, 255});
    drawText(m_fontSmall, "Clock Mode [X]", dimBtn.x + dimBtn.w / 2, dimBtn.y + 8, {240, 232, 255, 255}, 0, true);
    m_hitBoxes.push_back({dimBtn, TouchAction::ToggleScreenDim, 0});

    SDL_Rect closeBtn{mx + mw - 104, my + 18, 80, 38};
    drawRoundedPanel(m_renderer, closeBtn.x, closeBtn.y, closeBtn.w, closeBtn.h, 12, {56, 64, 84, 255});
    drawText(m_fontSmall, "[B]", closeBtn.x + closeBtn.w / 2, closeBtn.y + 8, {240, 244, 252, 255}, 0, true);
    m_hitBoxes.push_back({closeBtn, TouchAction::CloseModal, 0});

    std::string subStatus = state.cast.connected
        ? ("Active: " + state.cast.device_name + " (" + state.cast.device_ip + ")")
        : (state.cast.connecting ? state.cast.status_message
                                 : (!state.cast.status_message.empty() && state.cast.status_message != "Not connected" &&
                                    state.cast.status_message != "Switch Speakers"
                                        ? state.cast.status_message
                                        : "Active: Switch Speakers (Local)"));
    if (!state.cast_devices.empty()) {
        subStatus += "  •  " + std::to_string(state.cast_devices.size()) + " found";
        if (state.cast_devices.size() >= 6) {
            subStatus += " (" + std::to_string(state.cast_cursor + 1) + "/" +
                         std::to_string(1 + state.cast_devices.size()) + " — Stick to scroll)";
        }
    }
    drawText(m_fontSmall, subStatus, mx + 28, my + 62, {128, 216, 255, 255}, mw - 56);

    // Row 0: Switch Speakers (Local) + Rows 1..N: Discovered/Saved Cast Speakers
    const int listX = mx + 24;
    const int listY = my + 98;
    const int listW = mw - 48;
    int totalRows = 1 + static_cast<int>(state.cast_devices.size());
    int offset = std::max(0, state.cast_cursor - 5);
    int maxVisible = 6;

    for (int i = 0; i < maxVisible && (offset + i) < totalRows; ++i) {
        int rowIdx = offset + i;
        bool selected = (rowIdx == state.cast_cursor);
        SDL_Rect rowRc{listX, listY + i * 66, listW, 56};

        bool isActiveRow = false;
        std::string title;
        std::string detail;
        if (rowIdx == 0) {
            isActiveRow = (!state.cast.connected && !state.cast.connecting);
            title = "Switch Speakers (Local Audio)";
            detail = "Built-in speakers / headphones / HDMI TV audio";
        } else {
            const auto& dev = state.cast_devices[rowIdx - 1];
            isActiveRow = (state.cast.connected || state.cast.connecting) &&
                          state.cast.device_ip == dev.ip &&
                          state.cast.device_port == dev.port;
            title = (dev.is_group ? "[Group] " : "[Speaker] ") + dev.name;
            detail = dev.model + "  •  " + dev.ip + ":" + std::to_string(dev.port);
        }

        drawRoundedPanel(m_renderer, rowRc.x, rowRc.y, rowRc.w, rowRc.h, 14,
                         isActiveRow ? SDL_Color{24, 68, 86, 255}
                                     : (selected ? SDL_Color{50, 58, 80, 255} : SDL_Color{34, 40, 54, 255}));
        if (selected) {
            drawRoundedOutline(m_renderer, rowRc.x, rowRc.y, rowRc.w, rowRc.h, 14, {79, 195, 247, 255});
        }
        drawText(m_fontBody, title, rowRc.x + 18, rowRc.y + 6, {252, 250, 246, 255}, rowRc.w - 140);
        drawText(m_fontSmall, detail, rowRc.x + 18, rowRc.y + 32, {162, 174, 198, 255}, rowRc.w - 140);

        if (isActiveRow) {
            drawRoundedPanel(m_renderer, rowRc.x + rowRc.w - 106, rowRc.y + 13, 90, 30, 15, {56, 179, 108, 255});
            drawText(m_fontSmall, "ACTIVE", rowRc.x + rowRc.w - 61, rowRc.y + 16, {255, 255, 255, 255}, 0, true);
        }

        m_hitBoxes.push_back({rowRc, TouchAction::SelectCastDeviceIndex, rowIdx});
    }

    if (state.cast_devices.empty()) {
        drawText(m_fontSmall,
                 state.cast.scanning
                     ? "Searching local Wi-Fi for Google Home / Nest speakers..."
                     : "No speakers discovered via mDNS yet. Press [Y] to Rescan or add speaker IP in Web Manager.",
                 mx + mw / 2, my + mh - 42, {180, 192, 214, 255}, mw - 60, true);
    }
}

void UiRenderer::drawClockScreen(const UiState& state, bool dimmed) {
    // Full-screen Yoto-style standby clock:
    //   Clock mode (1st click): bright warm near-screen-size clock + small Now Playing text + subtle battery
    //   Dimmed mode (2nd click): same huge near-screen-size clock in ultra-dim night colors on pure black
    if (dimmed) {
        SDL_SetRenderDrawColor(m_renderer, 0, 0, 0, 255);
        SDL_RenderClear(m_renderer);
    } else {
        SDL_SetRenderDrawColor(m_renderer, 16, 19, 28, 255);
        SDL_RenderClear(m_renderer);
    }

    std::string timeDigits, ampm;
    getClock12HourParts(timeDigits, ampm);

    TTF_Font* bigFont = m_fontClockGiant ? m_fontClockGiant : m_fontHuge;
    TTF_Font* apFont  = m_fontClockAmPm  ? m_fontClockAmPm  : m_fontTitle;

    int digW = 0, digH = 0, apW = 0, apH = 0;
    if (bigFont) TTF_SizeUTF8(bigFont, timeDigits.c_str(), &digW, &digH);
    if (apFont && !ampm.empty()) TTF_SizeUTF8(apFont, ampm.c_str(), &apW, &apH);

    const int gap = ampm.empty() ? 0 : 22;
    const int totalW = digW + gap + apW;
    const int startX = (kScreenW - totalW) / 2;
    const int digitsY = 74;
    const int apY = digitsY + digH - apH - 40;

    SDL_Color digitCol   = dimmed ? SDL_Color{52, 58, 72, 255}  : SDL_Color{255, 248, 236, 255};
    SDL_Color ampmCol    = dimmed ? SDL_Color{40, 46, 58, 255}  : SDL_Color{255, 183, 77, 255};
    SDL_Color dateCol    = dimmed ? SDL_Color{44, 50, 62, 255}  : SDL_Color{220, 228, 244, 255};
    SDL_Color weatherCol = dimmed ? SDL_Color{38, 44, 56, 255}  : SDL_Color{129, 212, 250, 255};

    drawText(bigFont, timeDigits, startX, digitsY, digitCol);
    if (!ampm.empty()) {
        drawText(apFont, ampm, startX + digW + gap, apY, ampmCol);
    }

    // Date line right below the giant clock
    std::string dateStr = formatDateLong();
    int infoY = digitsY + digH + 6;
    if (infoY < 410) infoY = 418;
    if (infoY > 440) infoY = 440;
    if (!dateStr.empty()) {
        drawText(m_fontTitle, dateStr, kScreenW / 2, infoY, dateCol, kScreenW - 80, true);
    }

    // Weather line (Open-Meteo) right beneath the date
    if (state.weather.valid) {
        char wbuf[160];
        const char* u = state.weather.use_celsius ? "C" : "F";
        std::snprintf(wbuf, sizeof(wbuf), "%.0f°%s  •  %s   (H: %.0f°  L: %.0f°)",
                      state.weather.temp, u,
                      state.weather.condition_text.c_str(),
                      state.weather.temp_high, state.weather.temp_low);
        drawText(m_fontHeading, wbuf, kScreenW / 2, infoY + 52, weatherCol, kScreenW - 80, true);
    }

    // Build small "Now Playing" status line beneath date & weather
    std::string nowPlaying;
    const Playlist* activePl = nullptr;
    for (const auto& pl : state.playlists) {
        if (pl.id == state.active_playlist_id) {
            activePl = &pl;
            break;
        }
    }
    if (activePl && state.active_track_index >= 0 &&
        state.active_track_index < static_cast<int>(activePl->tracks.size()) &&
        (state.audio.playing || state.audio.paused)) {
        const auto& tr = activePl->tracks[state.active_track_index];
        std::string prefix = state.audio.playing
            ? (state.cast.connected ? ("Casting to " + state.cast.device_name + "  •  ") : "Now Playing: ")
            : "Paused: ";
        nowPlaying = prefix + tr.title;
        if (!activePl->name.empty()) {
            nowPlaying += "  (" + activePl->name + ")";
        }
    } else if (state.cast.connected) {
        nowPlaying = "Connected to " + state.cast.device_name;
    } else {
        nowPlaying = "Standby  •  Tap an NTAG215 card to play";
    }

    SDL_Color songCol = dimmed ? SDL_Color{34, 38, 48, 255} : SDL_Color{180, 192, 214, 255};
    SDL_Color hintCol = dimmed ? SDL_Color{24, 28, 36, 255} : SDL_Color{110, 122, 146, 255};

    drawText(m_fontBody, nowPlaying, kScreenW / 2, kScreenH - 122, songCol, kScreenW - 120, true);

    std::string hint = dimmed
        ? "Night Dim Mode  •  Click stick, press any button, or tap to wake"
        : "Click stick again for Night Dim  •  Press any other button to return";
    drawText(m_fontSmall, hint, kScreenW / 2, kScreenH - 64, hintCol, kScreenW - 80, true);

    // Top-right subtle badges: Armed Alarm + Battery
    int badgeRight = kScreenW - 26;
    if (!dimmed && state.battery_percent >= 0) {
        std::string batStr = "BAT " + std::to_string(state.battery_percent) + "%" +
                             (state.battery_charging ? "+" : "");
        drawText(m_fontSmall, batStr, badgeRight - 96, 22, {120, 132, 156, 255});
        badgeRight -= 114;
    }
    if (state.alarm.enabled) {
        std::string almStr = "ALM " + formatAlarmTime12h(state.alarm.hour24, state.alarm.minute);
        SDL_Color almCol = dimmed ? SDL_Color{38, 42, 54, 255} : SDL_Color{255, 193, 77, 255};
        drawText(m_fontSmall, almStr, badgeRight - 140, 22, almCol);
    }
}

void UiRenderer::drawToast(const UiState& state) {
    if (state.toast_text.empty() || SDL_GetTicks() >= state.toast_expire_ticks) return;
    int w = std::min(840, static_cast<int>(state.toast_text.size()) * 13 + 64);
    int x = (kScreenW - w) / 2;
    int y = 78;
    drawRoundedPanel(m_renderer, x, y, w, 46, 23, {20, 24, 34, 245});
    drawRoundedOutline(m_renderer, x, y, w, 46, 23, {255, 213, 79, 255});
    drawText(m_fontBody, state.toast_text, kScreenW / 2, y + 10, {255, 248, 224, 255}, w - 32, true);
}

void UiRenderer::render(const UiState& state) {
    if (!m_renderer) return;

    m_hitBoxes.clear();
    m_progressBarRect = {0, 0, 0, 0};

    // Warm dark charcoal background
    SDL_SetRenderDrawColor(m_renderer, 20, 24, 34, 255);
    SDL_RenderClear(m_renderer);

    if (state.screen_mode != ScreenMode::Normal) {
        m_hitBoxes.clear();
        drawClockScreen(state, state.screen_mode == ScreenMode::Dimmed);
        SDL_RenderPresent(m_renderer);
        return;
    }

    drawTopBar(state);
    drawMainStage(state);
    drawBottomBar(state);

    if (state.modal == UiModal::MainMenu) {
        m_hitBoxes.clear();
        drawMainMenuModal(state);
    } else if (state.modal == UiModal::ControlSettings) {
        m_hitBoxes.clear();
        drawControlSettingsModal(state);
    } else if (state.modal == UiModal::SyncSwitch) {
        m_hitBoxes.clear();
        drawSyncModal(state);
    } else if (state.modal == UiModal::AlarmSettings) {
        m_hitBoxes.clear();
        drawAlarmModal(state);
    } else if (state.modal == UiModal::WeatherSettings) {
        m_hitBoxes.clear();
        drawWeatherModal(state);
    } else if (state.modal == UiModal::Playlists) {
        m_hitBoxes.clear();
        drawPlaylistsModal(state);
    } else if (state.modal == UiModal::PairNfc) {
        m_hitBoxes.clear();
        drawPairModal(state);
    } else if (state.modal == UiModal::ServerQr) {
        m_hitBoxes.clear();
        drawServerQrModal(state);
    } else if (state.modal == UiModal::CastDevices) {
        m_hitBoxes.clear();
        drawCastModal(state);
    }

    drawToast(state);
    SDL_RenderPresent(m_renderer);
}

TouchEventResult UiRenderer::handleTouchTap(int x, int y, const UiState& state) {
    if (state.modal == UiModal::None && pointInRect(x, y, m_progressBarRect)) {
        double frac = static_cast<double>(x - m_progressBarRect.x) /
                      static_cast<double>(std::max(1, m_progressBarRect.w));
        TouchEventResult res;
        res.action = TouchAction::SeekFraction;
        res.fraction = std::clamp(frac, 0.0, 1.0);
        return res;
    }

    for (auto it = m_hitBoxes.rbegin(); it != m_hitBoxes.rend(); ++it) {
        if (pointInRect(x, y, it->rect)) {
            TouchEventResult res;
            res.action = it->action;
            res.index = it->index;
            return res;
        }
    }
    return {};
}
