#pragma once
// Pure logic of the LED panel display (no Arduino, no cJSON): the current limit, the state word
// of OD 0x2A01, text clean-up, marquee timing, workflow layout. C++11, tested on the host by
// test/native/test_ledpanel_logic.cpp.
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace PanelLogic
{
    static constexpr size_t JSON_MAX = 1000; // longest display object over CAN (OD 0x2A00), bytes

    enum Mode : uint8_t { MODE_OFF = 0, MODE_ADVERT = 1, MODE_STATUS = 2, MODE_WORKFLOW = 3, MODE_TEST = 4, MODE_COUNT };
    enum Level : uint8_t { LEVEL_INFO = 0, LEVEL_RUN, LEVEL_OK, LEVEL_WARN, LEVEL_ERROR, LEVEL_COUNT };

    static const char *const MODE_NAMES[MODE_COUNT]   = {"off", "advert", "status", "workflow", "test"};
    static const char *const LEVEL_NAMES[LEVEL_COUNT] = {"info", "run", "ok", "warn", "error"};
    static const char *const LEVEL_TAGS[LEVEL_COUNT]  = {"INFO", "RUN", "OK", "WARN", "ERR"};

    // Index of name in names[0..n), -1 if absent (exact, lower case).
    inline int indexOf(const char *name, const char *const *names, int n)
    {
        if (!name) return -1;
        for (int i = 0; i < n; i++)
            if (strcmp(name, names[i]) == 0) return i;
        return -1;
    }
    inline int modeFromName(const char *s) { return indexOf(s, MODE_NAMES, MODE_COUNT); }
    inline int levelFromName(const char *s) { return indexOf(s, LEVEL_NAMES, LEVEL_COUNT); }

    // ---- RGB565 ----
    inline void unpack565(uint16_t c, uint8_t &r, uint8_t &g, uint8_t &b)
    {
        uint8_t r5 = (c >> 11) & 0x1F, g6 = (c >> 5) & 0x3F, b5 = c & 0x1F;
        r = (uint8_t)((r5 * 527 + 23) >> 6);
        g = (uint8_t)((g6 * 259 + 33) >> 6);
        b = (uint8_t)((b5 * 527 + 23) >> 6);
    }
    constexpr uint16_t pack565(uint8_t r, uint8_t g, uint8_t b)
    {
        return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
    }
    // c scaled by gain/256 (gain 0..256).
    inline uint16_t scale565(uint16_t c, uint16_t gain)
    {
        if (gain >= 256) return c;
        uint8_t r, g, b;
        unpack565(c, r, g, b);
        return pack565((uint8_t)((r * gain) >> 8), (uint8_t)((g * gain) >> 8), (uint8_t)((b * gain) >> 8));
    }
    // Sum of r + g + b (8 bit each) over a frame.
    inline uint32_t frameSum(const uint16_t *px, size_t n)
    {
        uint32_t s = 0;
        for (size_t i = 0; i < n; i++)
        {
            uint8_t r, g, b;
            unpack565(px[i], r, g, b);
            s += (uint32_t)r + g + b;
        }
        return s;
    }

    // ---- Current limit ----
    // gain: factor /256 the frame is drawn with; ma: estimated panel current at that gain.
    struct Drive
    {
        uint16_t gain;
        uint32_t ma;
        bool limited;
    };
    // Panel current of a frame drawn at gain/256: fullWhiteMa x mean((r+g+b)/765) x gain/256.
    inline uint32_t estimateMa(uint32_t sum, size_t pixels, uint16_t gain, uint32_t fullWhiteMa)
    {
        if (pixels == 0) return 0;
        uint64_t num = (uint64_t)fullWhiteMa * sum * gain;
        uint64_t den = (uint64_t)pixels * 765u * 256u;
        return (uint32_t)(num / den);
    }
    // Gain for brightness (0..255) that keeps the frame at or below maxMa (0 = no limit).
    inline Drive drive(uint32_t sum, size_t pixels, uint8_t brightness, uint32_t fullWhiteMa, uint32_t maxMa)
    {
        Drive d;
        d.gain = brightness >= 255 ? 256 : (uint16_t)(brightness + (brightness > 0 ? 1 : 0)); // 0..256
        d.limited = false;
        d.ma = estimateMa(sum, pixels, d.gain, fullWhiteMa);
        if (maxMa > 0 && d.ma > maxMa)
        {
            d.gain = (uint16_t)((uint64_t)d.gain * maxMa / d.ma);
            d.limited = true;
            d.ma = estimateMa(sum, pixels, d.gain, fullWhiteMa);
        }
        return d;
    }

    // ---- State word, OD 0x2A01 ----
    struct State
    {
        uint8_t mode;
        uint8_t brightness;
        bool panelOk;
        bool limited;
        bool idleFallback;
        bool rejected;
        uint8_t updates;
    };
    inline uint32_t packState(const State &s)
    {
        return (uint32_t)s.mode | ((uint32_t)s.brightness << 8) | ((uint32_t)(s.panelOk ? 1 : 0) << 16) |
               ((uint32_t)(s.limited ? 1 : 0) << 17) | ((uint32_t)(s.idleFallback ? 1 : 0) << 18) |
               ((uint32_t)(s.rejected ? 1 : 0) << 19) | ((uint32_t)s.updates << 24);
    }
    inline State unpackState(uint32_t w)
    {
        State s;
        s.mode = (uint8_t)(w & 0xFF);
        s.brightness = (uint8_t)((w >> 8) & 0xFF);
        s.panelOk = (w >> 16) & 1;
        s.limited = (w >> 17) & 1;
        s.idleFallback = (w >> 18) & 1;
        s.rejected = (w >> 19) & 1;
        s.updates = (uint8_t)(w >> 24);
        return s;
    }

    // ---- Text ----
    // Copies UTF-8 src into dst (capacity cap incl. NUL) as printable ASCII: micro and degree signs
    // become 'u' and 'o', other characters outside 0x20..0x7E '?' (one per character, not per byte).
    // Returns the length written.
    inline size_t sanitize(const char *src, char *dst, size_t cap)
    {
        if (cap == 0) return 0;
        size_t n = 0;
        const unsigned char *p = (const unsigned char *)(src ? src : "");
        while (*p && n + 1 < cap)
        {
            unsigned char c = *p;
            char out;
            size_t len = 1;
            if (c < 0x80)
                out = (c >= 0x20 && c <= 0x7E) ? (char)c : (c == '\t' ? ' ' : '?');
            else
            {
                len = (c >= 0xF0) ? 4 : (c >= 0xE0) ? 3 : (c >= 0xC0) ? 2 : 1;
                if (c == 0xC2 && p[1] == 0xB5) out = 'u';      // micro sign
                else if (c == 0xCE && p[1] == 0xBC) out = 'u'; // Greek mu
                else if (c == 0xC2 && p[1] == 0xB0) out = 'o'; // degree sign
                else out = '?';
                for (size_t k = 1; k < len; k++)
                    if ((p[k] & 0xC0) != 0x80) { len = k; break; } // broken sequence: stop at the bad byte
            }
            if (!(c < 0x80) && (c & 0xC0) == 0x80) len = 1; // stray continuation byte
            dst[n++] = out;
            p += len;
        }
        dst[n] = 0;
        return n;
    }

    // ---- Marquee ----
    // Horizontal offset (px, >= 0) of a text of width textW in a box of width boxW at time ms
    // (since the text was set): 0 while it fits; otherwise a pause, then the text runs left at
    // pxPerS and enters again after a gap (the caller draws it at -off and at -off + textW + gap).
    inline int marqueeOffset(int textW, int boxW, uint32_t ms, uint32_t pauseMs, uint32_t pxPerS, int gap)
    {
        if (textW <= boxW || pxPerS == 0) return 0;
        uint32_t period = (uint32_t)(textW + gap);
        uint32_t runMs = period * 1000u / pxPerS;
        uint32_t t = ms % (pauseMs + runMs);
        if (t < pauseMs) return 0;
        return (int)(((t - pauseMs) * pxPerS / 1000u) % period);
    }

    // ---- Workflow ----
    // Left x of step box i of n (size px each) spread over width px with margin px on each side.
    inline int stepX(int i, int n, int width, int size, int margin)
    {
        if (n <= 1) return (width - size) / 2;
        int span = width - 2 * margin - size;
        return margin + (i * span + (n - 1) / 2) / (n - 1);
    }
    // Box size for n steps across 64 px: 5 px up to 8 steps, 3 px up to 15, 2 px for 16 (the boxes
    // keep at least 1 px between them).
    inline int stepSize(int n) { return n <= 8 ? 5 : (n <= 15 ? 3 : 2); }

    // Seconds since the last update past which status and workflow fall back to the advert.
    inline bool idleExpired(uint32_t nowMs, uint32_t lastUpdateMs, uint16_t idleS)
    {
        return idleS > 0 && (uint32_t)(nowMs - lastUpdateMs) >= (uint32_t)idleS * 1000u;
    }
    // Interleave: true while the advert half of the cycle is on.
    inline bool interleaveAdvert(uint32_t nowMs, uint32_t sinceMs, uint16_t halfS)
    {
        if (halfS == 0) return false;
        uint32_t half = (uint32_t)halfS * 1000u;
        return ((uint32_t)(nowMs - sinceMs) / half) % 2u == 1u;
    }
    inline int clampProgress(int p) { return p < 0 ? -1 : (p > 100 ? 100 : p); }
}
