#include "LedPanel.h"
#include "PanelLogic.h"
#include <Arduino.h>
#include <Preferences.h>
#include <Adafruit_GFX.h>
#include <Adafruit_Protomatter.h>
#include <Fonts/TomThumb.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "cJsonTool.h"
#include "uc2_fw_version.h"

namespace LedPanel
{
    using namespace PanelLogic;

    static constexpr int W = 64, H = 32, NPIX = W * H; // the layouts below are drawn for 64 x 32
    static constexpr uint32_t FRAME_MS = 20;            // 50 frames/s
    static constexpr uint32_t SPLASH_MS = 3000;
    static constexpr uint32_t SAVE_DELAY_MS = 1000;     // settings go to NVS at most once a second
    static constexpr int QUEUE_LEN = 4;
    static constexpr uint32_t TICKER_PX_S = 24;

    // Brand colours (openUC2 brand guidelines) and functional colours
    static constexpr uint16_t C_TURQ = pack565(31, 156, 124);
    static constexpr uint16_t C_GREEN = pack565(133, 185, 24);
    static constexpr uint16_t C_BLUE = pack565(26, 89, 217);
    static constexpr uint16_t C_NAVY = pack565(2, 55, 115);    // logo: cube tops, wordmark
    static constexpr uint16_t C_OLIVE = pack565(112, 151, 64); // logo: lower left faces
    static constexpr uint16_t C_DTEAL = pack565(39, 117, 107); // logo: lower right faces
    static constexpr uint16_t C_WHITE = 0xFFFF;
    static constexpr uint16_t C_LIGHT = pack565(170, 170, 170);
    static constexpr uint16_t C_GREY = pack565(90, 90, 90);
    static constexpr uint16_t C_DIM = pack565(26, 26, 26);
    static constexpr uint16_t C_AMBER = pack565(255, 150, 0);
    static constexpr uint16_t C_RED = pack565(230, 25, 25);
    static const uint16_t LEVEL_COLOURS[LEVEL_COUNT] = {C_BLUE, C_TURQ, C_GREEN, C_AMBER, C_RED};

    // ---- Content (not persisted) ----
    static constexpr int MAX_STEPS = 16, STEP_LEN = 16;
    static char title[32], status[64], detail[64];
    static char steps[MAX_STEPS][STEP_LEN];
    static uint8_t nSteps = 0;
    static int step = -1;
    static int progress = -1;
    static uint8_t level = LEVEL_INFO;
    static uint32_t titleSince, statusSince, detailSince, stepSince; // marquee restarts
    static uint32_t lastUpdate;                                      // for idle

    // ---- Settings (NVS namespace "ledpanel") ----
    static uint8_t mode = MODE_ADVERT;
    static uint8_t brightness = 255;
    static bool flip = false;
    static bool powerOn = true;
    static uint16_t idleS = 300;
    static uint16_t interleaveS = 0;
    static bool settingsDirty = false, advertDirty = false;
    static uint32_t dirtySince = 0;

    // ---- Advert ----
    enum Scene : uint8_t { SC_LOGO = 0, SC_CUBES, SC_SCOPE, SC_TICKER, SC_COUNT };
    static const char *const SCENE_NAMES[SC_COUNT] = {"logo", "cubes", "scope", "ticker"};
    static constexpr int ADV_LINES = 4, ADV_LEN = 48, URL_LEN = 32, SCENES_MAX = 8;
    struct Advert
    {
        char text[ADV_LINES][ADV_LEN];
        uint8_t nText;
        char url[URL_LEN];
        uint8_t scenes[SCENES_MAX];
        uint8_t nScenes;
    };
    static Advert adv;
    static char ticker[ADV_LINES * (ADV_LEN + 5)];
    // The machine's name (the status OLED's title line, e.g. the Wi-Fi hotspot's name), shown
    // under the logo; empty: none. Sent by the host like the OLED's "name", kept in NVS.
    static constexpr int NAME_LEN = 32;
    static char devName[NAME_LEN];

    // ---- Run state ----
    enum Screen : uint8_t { SCR_BLANK = 0, SCR_SPLASH, SCR_ADVERT, SCR_STATUS, SCR_WORKFLOW, SCR_TEST };
    static Screen lastScreen = SCR_BLANK;
    static uint32_t splashUntil = 0, modeSince = 0, advertSince = 0, lastFrame = 0;
    static bool panelOk = false, idleFallback = false, rejected = false;
    static uint8_t updates = 0;
    static uint32_t rejectedTotal = 0;
    static Drive lastDrive = {256, 0, false};

    // ---- CAN text queue ----
    struct JsonMsg
    {
        uint16_t len;
        char txt[JSON_MAX + 1];
    };
    static QueueHandle_t jsonQueue = nullptr;
    static JsonMsg txMsg, rxMsg; // txMsg: only the CANopen task; rxMsg: only loop()
    static SemaphoreHandle_t lock = nullptr;
    static Preferences prefs;

    // ---- Drawing ----
    class ClipCanvas : public GFXcanvas16
    {
    public:
        ClipCanvas() : GFXcanvas16(W, H) {}
        int16_t clipX0 = 0, clipX1 = W;
        void drawPixel(int16_t x, int16_t y, uint16_t color) override
        {
            if (x < clipX0 || x >= clipX1)
                return;
            GFXcanvas16::drawPixel(x, y, color);
        }
    };
    static ClipCanvas *cv = nullptr;
    static Adafruit_Protomatter *matrix = nullptr;
    static uint8_t rgbPins[6], addrPins[5];

    enum Font : uint8_t { F_MID = 0, F_TINY = 1 }; // 5x7 (6 px a character), TomThumb 3x5 (4 px)

    static void useFont(Font f) { cv->setFont(f == F_TINY ? &TomThumb : nullptr); }
    static int textW(const char *s, Font f)
    {
        if (!s || !*s)
            return 0;
        useFont(f);
        int16_t x1, y1;
        uint16_t w, h;
        cv->getTextBounds(s, 0, f == F_TINY ? 5 : 0, &x1, &y1, &w, &h);
        return (int)w;
    }
    // Text with its top row at `top`.
    static void text(const char *s, int x, int top, uint16_t c, Font f)
    {
        useFont(f);
        cv->setTextColor(c);
        cv->setCursor(x, f == F_TINY ? top + 5 : top);
        cv->print(s);
    }
    // One line in the box x0..x1: left or centred when it fits, else a marquee.
    static void line(const char *s, int x0, int x1, int top, uint16_t c, Font f, uint32_t since, bool centre = false)
    {
        int tw = textW(s, f), bw = x1 - x0;
        if (tw == 0)
            return;
        cv->clipX0 = x0;
        cv->clipX1 = x1;
        if (tw <= bw)
            text(s, centre ? x0 + (bw - tw) / 2 : x0, top, c, f);
        else
        {
            int off = marqueeOffset(tw, bw, millis() - since, 1500, 18, 16);
            text(s, x0 - off, top, c, f);
            text(s, x0 - off + tw + 16, top, c, f);
        }
        cv->clipX0 = 0;
        cv->clipX1 = W;
    }
    // Gain (/256) swinging between lo and 256 with the given period.
    static uint16_t pulse(uint32_t now, uint32_t periodMs, uint16_t lo)
    {
        float s = 0.5f + 0.5f * sinf(6.2831853f * (float)(now % periodMs) / (float)periodMs);
        return (uint16_t)(lo + (256 - lo) * s);
    }
    static void bar(int x, int y, int w, int h, int p)
    {
        cv->fillRect(x, y, w, h, C_DIM);
        int f = (w * p + 50) / 100;
        if (f > 0)
            cv->fillRect(x, y, f, h, C_GREEN);
    }
    // One cube of the openUC2 logo (brand guidelines), half width s, top corner at (cx, y0),
    // 2s+1 px wide, 2s px high: a navy top; each side face split along the line from its inner
    // top corner to its outer bottom corner, bright above (lime left, teal right), dark below
    // (olive, dark teal).
    static void logoCube(int cx, int y0, int s, uint16_t gain)
    {
        uint16_t top = scale565(C_NAVY, gain);
        uint16_t lHi = scale565(C_GREEN, gain), lLo = scale565(C_OLIVE, gain);
        uint16_t rHi = scale565(C_TURQ, gain), rLo = scale565(C_DTEAL, gain);
        for (int dx = -s; dx <= s; dx++)
        {
            int ax = dx < 0 ? -dx : dx;
            int t0 = y0 + ax / 2;     // upper edge of the top face (2:1 isometric)
            int t1 = y0 + s - ax / 2; // first row of the side faces
            for (int y = t0; y < t1; y++)
                cv->drawPixel(cx + dx, y, top);
            int split = y0 + s + ax / 2;
            for (int y = t1; y < t1 + s; y++)
                cv->drawPixel(cx + dx, y, dx <= 0 ? (y < split ? lHi : lLo) : (y < split ? rHi : rLo));
        }
    }
    // The seven cubes of the logo as a hexagon, top corners in units of s from the top cube,
    // back to front. 6s+1 px wide, 6s px high, (cx, y0) is the top corner of the top cube.
    static const int8_t HEX_CUBES[7][2] = {{0, 0}, {-2, 1}, {2, 1}, {0, 2}, {-2, 3}, {2, 3}, {0, 4}};
    static void logoHex(int cx, int y0, int s, uint16_t gain)
    {
        for (auto &h : HEX_CUBES)
            logoCube(cx + h[0] * s, y0 + h[1] * s, s, gain);
    }
    static void wordmark(int x, int top)
    {
        text("open", x, top, C_WHITE, F_MID);
        text("UC2", x + 24, top, C_TURQ, F_MID);
    }

    // ---- Screens ----
    static void drawSplash()
    {
        logoCube(8, 3, 7, 256);
        wordmark(19, 4);
        text("LED panel", 19, 14, C_LIGHT, F_TINY);
        line(UC2_FW_VERSION, 19, W, 22, C_GREY, F_TINY, splashUntil - SPLASH_MS);
    }

    static void drawStatus(uint32_t now)
    {
        const char *tag = LEVEL_TAGS[level];
        int tagW = textW(tag, F_TINY);
        uint16_t tagC = LEVEL_COLOURS[level];
        if (level == LEVEL_RUN)
            tagC = scale565(tagC, pulse(now, 1600, 110));
        text(tag, W - tagW, 1, tagC, F_TINY);
        line(title, 0, W - tagW - 2, 0, C_TURQ, F_MID, titleSince);
        line(status, 0, W, 9, C_WHITE, F_MID, statusSince);
        if (progress >= 0)
            bar(0, 18, W, 3, progress);
        line(detail, 0, W, 24, C_LIGHT, F_MID, detailSince);
    }

    static void drawWorkflow(uint32_t now)
    {
        if (nSteps == 0)
        {
            drawStatus(now);
            return;
        }
        char cnt[8];
        snprintf(cnt, sizeof(cnt), "%d/%d", step >= 0 ? step + 1 : 0, nSteps);
        int cw = textW(cnt, F_TINY);
        text(cnt, W - cw, 1, C_LIGHT, F_TINY);
        line(title, 0, W - cw - 2, 0, C_TURQ, F_MID, titleSince);

        int sz = stepSize(nSteps), yc = 11, y = yc - sz / 2;
        int xa = stepX(0, nSteps, W, sz, 1) + sz / 2, xb = stepX(nSteps - 1, nSteps, W, sz, 1) + sz / 2;
        cv->drawFastHLine(xa, yc, xb - xa + 1, C_GREY);
        for (int i = 0; i < nSteps; i++)
        {
            int x = stepX(i, nSteps, W, sz, 1);
            if (i < step)
                cv->fillRect(x, y, sz, sz, C_GREEN);
            else if (i == step)
                cv->fillRect(x, y, sz, sz, scale565(C_TURQ, pulse(now, 1200, 90)));
            else if (sz >= 3)
            {
                cv->fillRect(x, y, sz, sz, 0);
                cv->drawRect(x, y, sz, sz, C_LIGHT);
            }
            else
                cv->fillRect(x, y, sz, sz, C_GREY);
        }
        const char *name = (step >= 0 && step < nSteps) ? steps[step] : status;
        line(name, 0, W, 16, C_WHITE, F_MID, stepSince);
        if (progress >= 0)
            bar(0, 27, W, 3, progress);
        else
            line(detail, 0, W, 25, C_LIGHT, F_MID, detailSince);
    }

    static void sceneLogo(uint32_t t)
    {
        logoHex(13, 1, 4, pulse(t, 3000, 200));
        text("open", 30, 2, C_WHITE, F_MID);
        text("UC2", 30, 11, C_TURQ, F_MID);
        line(adv.url, 28, W, 20, C_LIGHT, F_TINY, advertSince);
        // The bottom row: the machine's name, else the first text of the advert.
        line(devName[0] ? devName : adv.nText > 0 ? adv.text[0] : "", 0, W, 26, C_WHITE, F_TINY, advertSince, true);
    }

    // The seven cubes of the logo stacked bottom up, one by one, then the wordmark types out.
    static void sceneCubes(uint32_t t)
    {
        const int s = 4, cx = 13, yTop = 4;
        const uint32_t every = 300, dropMs = 280, typeAt = 7 * every + 300, typeMs = 110;
        uint16_t fade = t > 5500 ? (uint16_t)(t >= 6000 ? 0 : (6000 - t) * 256 / 500) : 256;
        for (int i = 0; i < 7; i++) // back to front; the bottom cube (6) lands first
        {
            uint32_t t0 = (6 - i) * every;
            if (t < t0)
                continue;
            int yRest = yTop + HEX_CUBES[i][1] * s, y0 = yRest;
            if (t < t0 + dropMs)
            {
                float f = (float)(t - t0) / dropMs; // ease-out fall
                y0 = -2 * s + (int)((yRest + 2 * s) * (1.0f - (1.0f - f) * (1.0f - f)));
            }
            logoCube(cx + HEX_CUBES[i][0] * s, y0, s, fade);
        }
        if (t < typeAt)
            return;
        int n = (int)((t - typeAt) / typeMs);
        char buf[5];
        snprintf(buf, sizeof(buf), "%.*s", n < 4 ? n : 4, "open");
        text(buf, 31, 5, scale565(C_WHITE, fade), F_MID);
        if (n > 4)
        {
            snprintf(buf, sizeof(buf), "%.*s", n - 4 < 3 ? n - 4 : 3, "UC2");
            text(buf, 31, 14, scale565(C_TURQ, fade), F_MID);
        }
        if (n > 8 && adv.url[0])
            line(adv.url, 29, W, 25, scale565(C_LIGHT, fade), F_TINY, advertSince);
    }

    // The FRAME scanning a well plate, side view: the illumination arm over the stage, the plate
    // in its red holder on the stage, the objective under it and the cube column, whose mirror
    // folds the light out to the camera on the side. The stage moves the plate a well column at
    // a time while the map on the right fills.
    static void sceneScope(uint32_t t)
    {
        const int cols = 6, rows = 4, wells = cols * rows, ax = 17; // ax: the optical axis
        const uint32_t perWell = 250;
        int k = (int)(t / perWell);
        bool flash = (t % perWell) < 80 && k < wells;
        int shift = 3 - (k < wells ? k % cols : cols - 1); // stage travel

        cv->fillRect(3, 2, 3, 10, C_GREY);  // arm post, behind the stage
        cv->fillRect(3, 2, 19, 3, C_GREY);  // arm
        cv->fillRect(ax - 2, 5, 5, 1, C_WHITE); // LED array over the sample
        cv->fillRect(10 + shift, 9, 14, 1, C_LIGHT); // well plate
        cv->fillRect(9 + shift, 10, 16, 2, C_RED);   // plate holder
        cv->fillRect(1, 12, 27, 5, C_DIM);  // stage box
        cv->drawRect(1, 12, 27, 5, C_GREY);
        cv->drawFastHLine(0, 17, 29, C_GREY); // lip between the boxes
        cv->fillRect(1, 18, 27, 3, C_DIM);  // lower box
        cv->drawRect(1, 18, 27, 3, C_GREY);
        cv->fillRect(1, 21, 2, 10, C_GREY);  // legs
        cv->fillRect(26, 21, 2, 10, C_GREY);
        for (int c = 0; c < 3; c++)          // cube column under the stage
            for (int r = 0; r < 2; r++)
                cv->drawRect(11 + c * 4, 22 + r * 4, 4, 4, C_GREY);
        cv->fillRect(4, 27, 5, 4, pack565(250, 200, 0)); // emergency stop
        cv->fillRect(5, 25, 3, 2, C_RED);

        // The optical axis: LED -> sample -> objective -> mirror cube -> camera.
        uint16_t b = flash ? C_WHITE : C_TURQ;
        cv->drawFastVLine(ax, 6, 3, scale565(C_WHITE, 140)); // illumination onto the sample
        cv->fillRect(ax - 1, 12, 3, 2, C_LIGHT);              // objective under the plate
        cv->drawFastVLine(ax, 14, 10, b);                     // down to the mirror (y 23)
        cv->drawFastHLine(ax, 23, 7, b);                      // folded out to the camera
        cv->fillRect(24, 21, 7, 5, C_GREY);                   // camera, out past the leg
        cv->fillRect(24, 22, 1, 3, C_LIGHT);                  // its C-mount

        cv->drawRect(34, 6, 28, 20, C_GREY); // plate map
        for (int i = 0; i < wells; i++)
        {
            int c = i % cols, r = i / cols;
            uint16_t col = i < k ? scale565(C_GREEN, 170) : (i == k ? C_TURQ : C_DIM);
            cv->fillRect(36 + c * 4, 8 + r * 4, 3, 3, col);
        }
        if (adv.url[0])
            line(adv.url, 32, W, 27, C_LIGHT, F_TINY, advertSince, true);
    }

    static void buildTicker()
    {
        ticker[0] = 0;
        for (int i = 0; i < adv.nText; i++)
        {
            if (i > 0)
                strncat(ticker, "  -  ", sizeof(ticker) - strlen(ticker) - 1);
            strncat(ticker, adv.text[i], sizeof(ticker) - strlen(ticker) - 1);
        }
    }
    static void sceneTicker(uint32_t t)
    {
        if (adv.url[0])
            line(adv.url, 0, W, 1, C_TURQ, F_TINY, advertSince, true);
        int x = W - (int)(t * TICKER_PX_S / 1000);
        text(ticker, x, 12, C_WHITE, F_MID);
        int shift = (int)(t * 30 / 1000);
        for (int i = 0; i < W; i++)
        {
            int k = ((i + shift) / 21) % 3;
            cv->drawFastVLine(i, 27, 2, k == 0 ? C_TURQ : (k == 1 ? C_GREEN : C_BLUE));
        }
    }
    static uint32_t sceneDuration(uint8_t sc)
    {
        switch (sc)
        {
        case SC_LOGO:
            return 6000;
        case SC_CUBES:
            return 6000;
        case SC_SCOPE:
            return 6400;
        case SC_TICKER:
        {
            uint32_t d = (uint32_t)(textW(ticker, F_MID) + W) * 1000u / TICKER_PX_S;
            return d < 4000 ? 4000 : d;
        }
        }
        return 5000;
    }
    static void drawAdvert(uint32_t now)
    {
        uint32_t dur[SCENES_MAX], total = 0;
        for (int i = 0; i < adv.nScenes; i++)
            total += (dur[i] = sceneDuration(adv.scenes[i]));
        if (total == 0)
            return;
        uint32_t t = (now - advertSince) % total;
        int i = 0;
        while (i < adv.nScenes - 1 && t >= dur[i])
            t -= dur[i++];
        switch (adv.scenes[i])
        {
        case SC_LOGO:
            sceneLogo(t);
            break;
        case SC_CUBES:
            sceneCubes(t);
            break;
        case SC_SCOPE:
            sceneScope(t);
            break;
        default:
            sceneTicker(t);
            break;
        }
    }

    // Colour fields, bars, a running line and the estimated current, 1.5 s each.
    static void drawTest(uint32_t now)
    {
        uint32_t t = now - modeSince, ph = (t / 1500) % 7, u = t % 1500;
        static const uint16_t BARS[8] = {0xFFFF, pack565(255, 255, 0), pack565(0, 255, 255), pack565(0, 255, 0),
                                         pack565(255, 0, 255), pack565(255, 0, 0), pack565(0, 0, 255), 0};
        char buf[16];
        switch (ph)
        {
        case 0:
            cv->fillScreen(pack565(255, 0, 0));
            break;
        case 1:
            cv->fillScreen(pack565(0, 255, 0));
            break;
        case 2:
            cv->fillScreen(pack565(0, 0, 255));
            break;
        case 3:
            cv->fillScreen(0xFFFF);
            break;
        case 4:
            for (int i = 0; i < 8; i++)
                cv->fillRect(i * 8, 0, 8, H, BARS[i]);
            break;
        case 5:
            cv->drawFastHLine(0, (int)(u * H / 1500), W, C_WHITE);
            cv->drawFastVLine((int)(u * W / 1500), 0, H, C_TURQ);
            break;
        default:
            snprintf(buf, sizeof(buf), "%lu mA", (unsigned long)lastDrive.ma);
            text("TEST", 0, 0, C_WHITE, F_MID);
            text(buf, 0, 12, C_LIGHT, F_TINY);
            snprintf(buf, sizeof(buf), "gain %u", (unsigned)lastDrive.gain);
            text(buf, 0, 20, C_LIGHT, F_TINY);
            break;
        }
    }

    static Screen pickScreen(uint32_t now)
    {
        if ((int32_t)(splashUntil - now) > 0)
            return SCR_SPLASH;
        idleFallback = false;
        switch (mode)
        {
        case MODE_OFF:
            return SCR_BLANK;
        case MODE_STATUS:
        case MODE_WORKFLOW:
            idleFallback = idleExpired(now, lastUpdate, idleS);
            if (idleFallback || interleaveAdvert(now, modeSince, interleaveS))
                return SCR_ADVERT;
            return mode == MODE_STATUS ? SCR_STATUS : SCR_WORKFLOW;
        case MODE_TEST:
            return SCR_TEST;
        default:
            return SCR_ADVERT;
        }
    }

    static void render(uint32_t now)
    {
        cv->fillScreen(0);
        if (!powerOn)
            return;
        Screen s = pickScreen(now);
        if (s == SCR_ADVERT && lastScreen != SCR_ADVERT)
            advertSince = now; // every advert stretch starts with its first scene
        lastScreen = s;
        switch (s)
        {
        case SCR_SPLASH:
            drawSplash();
            break;
        case SCR_ADVERT:
            drawAdvert(now);
            break;
        case SCR_STATUS:
            drawStatus(now);
            break;
        case SCR_WORKFLOW:
            drawWorkflow(now);
            break;
        case SCR_TEST:
            drawTest(now);
            break;
        default:
            break;
        }
    }

    // The frame onto the panel, with the gain of the current limit (and turned when flipped).
    static void push()
    {
        const uint16_t *src = cv->getBuffer();
        Drive d = drive(frameSum(src, NPIX), NPIX, powerOn ? brightness : 0, pinConfig.LEDPANEL_FULL_WHITE_MA,
                        pinConfig.LEDPANEL_MAX_MA);
        uint16_t *dst = matrix->getBuffer();
        for (int i = 0; i < NPIX; i++)
            dst[flip ? NPIX - 1 - i : i] = scale565(src[i], d.gain);
        matrix->show();
        lastDrive = d;
    }

    // ---- Settings ----
    static void defaultAdvert()
    {
        memset(&adv, 0, sizeof(adv));
        strncpy(adv.text[0], "openUC2 FRAME", ADV_LEN - 1);
        strncpy(adv.text[1], "Open-source modular microscopy", ADV_LEN - 1);
        adv.nText = 2;
        strncpy(adv.url, "openuc2.com", URL_LEN - 1);
        for (int i = 0; i < SC_COUNT; i++)
            adv.scenes[i] = (uint8_t)i;
        adv.nScenes = SC_COUNT;
    }
    static void applyAdvert(cJSON *a)
    {
        cJSON *j, *it;
        if ((j = cJSON_GetObjectItem(a, "text")))
        {
            if (cJSON_IsArray(j))
            {
                adv.nText = 0;
                cJSON_ArrayForEach(it, j)
                {
                    if (adv.nText >= ADV_LINES)
                        break;
                    if (cJSON_IsString(it))
                        sanitize(it->valuestring, adv.text[adv.nText++], ADV_LEN);
                }
            }
            else if (cJSON_IsString(j))
            {
                adv.nText = 1;
                sanitize(j->valuestring, adv.text[0], ADV_LEN);
            }
        }
        if ((j = cJSON_GetObjectItem(a, "url")) && cJSON_IsString(j))
            sanitize(j->valuestring, adv.url, URL_LEN);
        if ((j = cJSON_GetObjectItem(a, "scenes")) && cJSON_IsArray(j))
        {
            uint8_t n = 0;
            cJSON_ArrayForEach(it, j)
            {
                int k = cJSON_IsString(it) ? indexOf(it->valuestring, SCENE_NAMES, SC_COUNT) : -1;
                if (k >= 0 && n < SCENES_MAX)
                    adv.scenes[n++] = (uint8_t)k;
            }
            if (n > 0)
                adv.nScenes = n;
        }
        buildTicker();
    }
    static cJSON *advertJson()
    {
        cJSON *a = cJSON_CreateObject();
        cJSON *t = cJSON_CreateArray();
        for (int i = 0; i < adv.nText; i++)
            cJSON_AddItemToArray(t, cJSON_CreateString(adv.text[i]));
        cJSON_AddItemToObject(a, "text", t);
        cJSON_AddStringToObject(a, "url", adv.url);
        cJSON *s = cJSON_CreateArray();
        for (int i = 0; i < adv.nScenes; i++)
            cJSON_AddItemToArray(s, cJSON_CreateString(SCENE_NAMES[adv.scenes[i]]));
        cJSON_AddItemToObject(a, "scenes", s);
        return a;
    }
    static void loadSettings()
    {
        defaultAdvert();
        if (!prefs.begin("ledpanel", true))
        {
            buildTicker();
            return; // nothing saved yet
        }
        mode = prefs.getUChar("mode", MODE_ADVERT);
        if (mode >= MODE_COUNT || mode == MODE_TEST)
            mode = MODE_ADVERT; // never come back up in the test pattern
        brightness = prefs.getUChar("bright", 255);
        flip = prefs.getUChar("flip", 0) != 0;
        powerOn = prefs.getUChar("on", 1) != 0;
        idleS = prefs.getUShort("idle", 300);
        interleaveS = prefs.getUShort("ilv", 0);
        sanitize(prefs.getString("name", "").c_str(), devName, NAME_LEN);
        String a = prefs.getString("adv", "");
        prefs.end();
        if (a.length() > 0)
        {
            cJSON *j = cJSON_Parse(a.c_str());
            if (j && cJSON_IsObject(j))
                applyAdvert(j);
            if (j)
                cJSON_Delete(j);
        }
        buildTicker();
    }
    static void saveSettings(bool settings, bool advert)
    {
        if (!prefs.begin("ledpanel", false))
            return;
        if (settings)
        {
            prefs.putUChar("mode", mode);
            prefs.putUChar("bright", brightness);
            prefs.putUChar("flip", flip ? 1 : 0);
            prefs.putUChar("on", powerOn ? 1 : 0);
            prefs.putUShort("idle", idleS);
            prefs.putUShort("ilv", interleaveS);
            prefs.putString("name", devName);
        }
        if (advert)
        {
            cJSON *a = advertJson();
            char *s = cJSON_PrintUnformatted(a);
            if (s)
            {
                prefs.putString("adv", s);
                cJSON_free(s);
            }
            cJSON_Delete(a);
        }
        prefs.end();
    }

    // ---- JSON ----
    static bool flagOf(cJSON *j) { return cJSON_IsTrue(j) || (cJSON_IsNumber(j) && j->valueint != 0); }
    static bool isFlag(cJSON *j) { return j && (cJSON_IsBool(j) || cJSON_IsNumber(j)); }
    static int clampInt(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
    static void markSettings(uint32_t now)
    {
        if (!settingsDirty && !advertDirty)
            dirtySince = now;
        settingsDirty = true;
    }
    // Text into dst; the marquee restarts only when the text changed.
    static void setText(char *dst, size_t cap, const char *src, uint32_t &since, uint32_t now)
    {
        char tmp[64];
        sanitize(src, tmp, cap < sizeof(tmp) ? cap : sizeof(tmp));
        if (strcmp(tmp, dst) != 0)
        {
            strcpy(dst, tmp);
            since = now;
        }
    }

    // Applies one display object (from /display_act or OD 0x2A00). Caller holds `lock`.
    static void apply(cJSON *d, uint32_t now)
    {
        cJSON *j, *it;
        bool update = false;
        if ((j = cJSON_GetObjectItem(d, "clear")) && flagOf(j))
        {
            title[0] = status[0] = detail[0] = 0;
            progress = -1;
            nSteps = 0;
            step = -1;
            update = true;
        }
        if ((j = cJSON_GetObjectItem(d, "mode")))
        {
            int m = cJSON_IsString(j) ? modeFromName(j->valuestring) : (cJSON_IsNumber(j) ? j->valueint : -1);
            if (m >= 0 && m < MODE_COUNT)
            {
                if (m != mode)
                {
                    mode = (uint8_t)m;
                    modeSince = now;
                    markSettings(now);
                }
                update = true;
            }
        }
        if ((j = cJSON_GetObjectItem(d, "title")) && cJSON_IsString(j))
        {
            setText(title, sizeof(title), j->valuestring, titleSince, now);
            update = true;
        }
        if ((j = cJSON_GetObjectItem(d, "status")) && cJSON_IsString(j))
        {
            setText(status, sizeof(status), j->valuestring, statusSince, now);
            update = true;
        }
        if ((j = cJSON_GetObjectItem(d, "detail")) && cJSON_IsString(j))
        {
            setText(detail, sizeof(detail), j->valuestring, detailSince, now);
            update = true;
        }
        if ((j = cJSON_GetObjectItem(d, "progress")) && cJSON_IsNumber(j))
        {
            progress = clampProgress(j->valueint);
            update = true;
        }
        if ((j = cJSON_GetObjectItem(d, "level")) && cJSON_IsString(j))
        {
            int l = levelFromName(j->valuestring);
            if (l >= 0)
                level = (uint8_t)l;
        }
        if ((j = cJSON_GetObjectItem(d, "steps")) && cJSON_IsArray(j))
        {
            nSteps = 0;
            cJSON_ArrayForEach(it, j)
            {
                if (nSteps >= MAX_STEPS)
                    break;
                if (cJSON_IsString(it))
                    sanitize(it->valuestring, steps[nSteps++], STEP_LEN);
            }
            if (step >= nSteps)
                step = nSteps - 1;
            update = true;
        }
        if ((j = cJSON_GetObjectItem(d, "step")) && cJSON_IsNumber(j))
        {
            int s = (j->valueint < 0 || nSteps == 0) ? -1 : clampInt(j->valueint, 0, nSteps - 1);
            if (s != step)
                stepSince = now;
            step = s;
            update = true;
        }
        if ((j = cJSON_GetObjectItem(d, "brightness")) && cJSON_IsNumber(j))
        {
            uint8_t b = (uint8_t)clampInt(j->valueint, 0, 255);
            if (b != brightness)
            {
                brightness = b;
                markSettings(now);
            }
        }
        if ((j = cJSON_GetObjectItem(d, "idle")) && cJSON_IsNumber(j))
        {
            uint16_t v = (uint16_t)clampInt(j->valueint, 0, 65535);
            if (v != idleS)
            {
                idleS = v;
                markSettings(now);
            }
        }
        if ((j = cJSON_GetObjectItem(d, "interleave")) && cJSON_IsNumber(j))
        {
            uint16_t v = (uint16_t)clampInt(j->valueint, 0, 65535);
            if (v != interleaveS)
            {
                interleaveS = v;
                modeSince = now;
                markSettings(now);
            }
        }
        if (isFlag(j = cJSON_GetObjectItem(d, "flip")) && flagOf(j) != flip)
        {
            flip = flagOf(j);
            markSettings(now);
        }
        if (isFlag(j = cJSON_GetObjectItem(d, "on")) && flagOf(j) != powerOn)
        {
            powerOn = flagOf(j);
            markSettings(now);
        }
        if ((j = cJSON_GetObjectItem(d, "name")) && cJSON_IsString(j))
        {
            char tmp[NAME_LEN];
            sanitize(j->valuestring, tmp, NAME_LEN);
            if (strcmp(tmp, devName) != 0)
            {
                strcpy(devName, tmp);
                advertSince = now; // its marquee starts from the beginning
                markSettings(now);
            }
        }
        if ((j = cJSON_GetObjectItem(d, "advert")) && cJSON_IsObject(j))
        {
            applyAdvert(j);
            if (!settingsDirty && !advertDirty)
                dirtySince = now;
            advertDirty = true;
            advertSince = now;
        }
        if ((j = cJSON_GetObjectItem(d, "splash")) && flagOf(j))
            splashUntil = now + SPLASH_MS;
        if (update)
            lastUpdate = now;
        updates++;
        rejected = false;
    }

    // ---- API ----
    bool enqueueJson(const char *txt, size_t len)
    {
        if (!jsonQueue || !txt || len == 0 || len > JSON_MAX)
            return false;
        memcpy(txMsg.txt, txt, len);
        txMsg.txt[len] = 0;
        txMsg.len = (uint16_t)len;
        return xQueueSend(jsonQueue, &txMsg, 0) == pdTRUE;
    }

    int act(cJSON *root)
    {
        int qid = cJsonTool::getJsonInt(root, "qid");
        cJSON *d = cJSON_GetObjectItem(root, "display");
        if (!d || !cJSON_IsObject(d))
        {
            log_w("/display_act: missing 'display' object");
            return qid;
        }
        if (lock)
            xSemaphoreTake(lock, portMAX_DELAY);
        apply(d, millis());
        if (lock)
            xSemaphoreGive(lock);
        return qid;
    }

    cJSON *get(cJSON *root)
    {
        int qid = cJsonTool::getJsonInt(root, "qid");
        cJSON *ret = cJSON_CreateObject();
        cJSON *d = cJSON_CreateObject();
        if (lock)
            xSemaphoreTake(lock, portMAX_DELAY);
        cJSON_AddNumberToObject(d, "present", panelOk ? 1 : 0);
        cJSON_AddStringToObject(d, "type", "ledpanel");
        cJSON_AddNumberToObject(d, "w", W);
        cJSON_AddNumberToObject(d, "h", H);
        cJSON_AddStringToObject(d, "mode", MODE_NAMES[mode < MODE_COUNT ? mode : 0]);
        cJSON_AddNumberToObject(d, "on", powerOn ? 1 : 0);
        cJSON_AddNumberToObject(d, "brightness", brightness);
        cJSON_AddNumberToObject(d, "flip", flip ? 1 : 0);
        cJSON_AddNumberToObject(d, "idle", idleS);
        cJSON_AddNumberToObject(d, "interleave", interleaveS);
        cJSON_AddStringToObject(d, "title", title);
        cJSON_AddStringToObject(d, "status", status);
        cJSON_AddStringToObject(d, "detail", detail);
        cJSON_AddNumberToObject(d, "progress", progress);
        cJSON_AddStringToObject(d, "level", LEVEL_NAMES[level < LEVEL_COUNT ? level : 0]);
        cJSON_AddNumberToObject(d, "step", step);
        cJSON_AddNumberToObject(d, "steps", nSteps);
        cJSON_AddNumberToObject(d, "limited", lastDrive.limited ? 1 : 0);
        cJSON_AddNumberToObject(d, "gain", lastDrive.gain);
        cJSON_AddNumberToObject(d, "ma", lastDrive.ma);
        cJSON_AddNumberToObject(d, "idleFallback", idleFallback ? 1 : 0);
        cJSON_AddNumberToObject(d, "updates", updates);
        cJSON_AddNumberToObject(d, "rejected", rejectedTotal);
        cJSON_AddNumberToObject(d, "lastRejected", rejected ? 1 : 0);
        cJSON_AddItemToObject(d, "advert", advertJson());
        cJSON_AddStringToObject(d, "name", devName);
        cJSON_AddStringToObject(d, "fw", UC2_FW_VERSION);
        if (lock)
            xSemaphoreGive(lock);
        cJSON_AddItemToObject(ret, "display", d);
        cJSON_AddNumberToObject(ret, "qid", qid);
        return ret;
    }

    uint32_t stateWord()
    {
        State s;
        s.mode = mode;
        s.brightness = brightness;
        s.panelOk = panelOk;
        s.limited = lastDrive.limited;
        s.idleFallback = idleFallback;
        s.rejected = rejected;
        s.updates = updates;
        return packState(s);
    }

    void setup()
    {
        lock = xSemaphoreCreateMutex();
        jsonQueue = xQueueCreate(QUEUE_LEN, sizeof(JsonMsg));
        loadSettings();
        cv = new ClipCanvas();
        cv->setTextWrap(false);

        bool pins = pinConfig.LEDPANEL_CLK >= 0 && pinConfig.LEDPANEL_LAT >= 0 && pinConfig.LEDPANEL_OE >= 0;
        uint8_t nAddr = pinConfig.LEDPANEL_ADDR_COUNT > 5 ? 5 : pinConfig.LEDPANEL_ADDR_COUNT;
        for (int i = 0; i < 6; i++)
        {
            pins = pins && pinConfig.LEDPANEL_RGB[i] >= 0;
            rgbPins[i] = (uint8_t)pinConfig.LEDPANEL_RGB[i];
        }
        for (int i = 0; i < nAddr; i++)
        {
            pins = pins && pinConfig.LEDPANEL_ADDR[i] >= 0;
            addrPins[i] = (uint8_t)pinConfig.LEDPANEL_ADDR[i];
        }
        if (pins && cv->getBuffer())
        {
            matrix = new Adafruit_Protomatter(W, pinConfig.LEDPANEL_BIT_DEPTH, 1, rgbPins, nAddr, addrPins,
                                              (uint8_t)pinConfig.LEDPANEL_CLK, (uint8_t)pinConfig.LEDPANEL_LAT,
                                              (uint8_t)pinConfig.LEDPANEL_OE, true);
            ProtomatterStatus st = matrix->begin();
            panelOk = (st == PROTOMATTER_OK);
            if (!panelOk)
                log_e("LED panel: Protomatter begin failed (%d)", (int)st);
        }
        else
            log_e("LED panel: HUB75 pins not set in PinConfig");

        uint32_t now = millis();
        splashUntil = now + SPLASH_MS;
        lastUpdate = modeSince = advertSince = now;
        log_i("LED panel %dx%d: %s, mode %s, brightness %u, limit %lu mA", W, H, panelOk ? "running" : "absent",
              MODE_NAMES[mode], brightness, (unsigned long)pinConfig.LEDPANEL_MAX_MA);
    }

    void loop()
    {
        if (!lock)
            return;
        uint32_t now = millis();
        if ((settingsDirty || advertDirty) && now - dirtySince >= SAVE_DELAY_MS)
        {
            xSemaphoreTake(lock, portMAX_DELAY);
            bool s = settingsDirty, a = advertDirty;
            settingsDirty = advertDirty = false;
            xSemaphoreGive(lock);
            saveSettings(s, a); // flash write outside the lock
        }
        if (now - lastFrame < FRAME_MS)
            return;
        lastFrame = now;

        xSemaphoreTake(lock, portMAX_DELAY);
        while (jsonQueue && xQueueReceive(jsonQueue, &rxMsg, 0) == pdTRUE)
        {
            cJSON *d = cJSON_Parse(rxMsg.txt);
            if (d && cJSON_IsObject(d))
                apply(d, now);
            else
            {
                rejected = true;
                rejectedTotal++;
                log_w("LED panel: display JSON over CAN rejected (%u bytes)", (unsigned)rxMsg.len);
            }
            if (d)
                cJSON_Delete(d);
        }
        render(now);
        xSemaphoreGive(lock);
        if (panelOk)
            push();
    }
}
