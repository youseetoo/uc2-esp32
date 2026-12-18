// Host tests for main/src/ledpanel/PanelLogic.h (LED panel display node).
#include "../../main/src/ledpanel/PanelLogic.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

using namespace PanelLogic;

static int fails = 0;
#define CHECK(c)                                                         \
    do                                                                   \
    {                                                                    \
        if (!(c))                                                        \
        {                                                                \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);          \
            fails++;                                                     \
        }                                                                \
    } while (0)

static void test_names()
{
    CHECK(modeFromName("status") == MODE_STATUS);
    CHECK(modeFromName("advert") == MODE_ADVERT);
    CHECK(modeFromName("workflow") == MODE_WORKFLOW);
    CHECK(modeFromName("Status") == -1);
    CHECK(modeFromName(nullptr) == -1);
    CHECK(levelFromName("error") == LEVEL_ERROR);
    CHECK(strcmp(LEVEL_TAGS[LEVEL_RUN], "RUN") == 0);
}

static void test_565()
{
    uint8_t r, g, b;
    unpack565(0xFFFF, r, g, b);
    CHECK(r == 255 && g == 255 && b == 255);
    unpack565(0x0000, r, g, b);
    CHECK(r == 0 && g == 0 && b == 0);
    CHECK(pack565(255, 255, 255) == 0xFFFF);
    // round trip of every 565 value
    for (uint32_t c = 0; c < 65536; c++)
    {
        unpack565((uint16_t)c, r, g, b);
        if (pack565(r, g, b) != c)
        {
            CHECK(false);
            break;
        }
    }
    CHECK(scale565(0xFFFF, 256) == 0xFFFF);
    CHECK(scale565(0xFFFF, 0) == 0);
    unpack565(scale565(0xFFFF, 128), r, g, b);
    CHECK(r >= 120 && r <= 128 && g >= 124 && g <= 128 && b >= 120 && b <= 128);
}

static void test_drive()
{
    const size_t n = 64 * 32;
    static uint16_t px[64 * 32];
    // full white, brightness 255, 4000 mA full white, limit 3000 mA -> gain 192, 3000 mA
    for (size_t i = 0; i < n; i++) px[i] = 0xFFFF;
    uint32_t s = frameSum(px, n);
    CHECK(s == n * 765u);
    Drive d = drive(s, n, 255, 4000, 3000);
    CHECK(d.limited);
    CHECK(d.gain == 192);
    CHECK(d.ma == 3000);
    // no limit
    d = drive(s, n, 255, 4000, 0);
    CHECK(!d.limited && d.gain == 256 && d.ma == 4000);
    // brightness 0 -> dark
    d = drive(s, n, 0, 4000, 3000);
    CHECK(d.gain == 0 && d.ma == 0 && !d.limited);
    // 15 % lit white text on black stays at full gain
    for (size_t i = 0; i < n; i++) px[i] = (i % 100) < 15 ? 0xFFFF : 0;
    s = frameSum(px, n);
    d = drive(s, n, 255, 4000, 3000);
    CHECK(!d.limited && d.gain == 256);
    CHECK(d.ma > 500 && d.ma < 700);
    // black frame
    for (size_t i = 0; i < n; i++) px[i] = 0;
    d = drive(frameSum(px, n), n, 255, 4000, 3000);
    CHECK(d.ma == 0 && d.gain == 256);
    CHECK(estimateMa(0, 0, 256, 4000) == 0);
}

static void test_state()
{
    State s;
    s.mode = MODE_WORKFLOW;
    s.brightness = 200;
    s.panelOk = true;
    s.limited = false;
    s.idleFallback = true;
    s.rejected = true;
    s.updates = 0xAB;
    uint32_t w = packState(s);
    CHECK(w == (3u | (200u << 8) | (1u << 16) | (1u << 18) | (1u << 19) | (0xABu << 24)));
    State t = unpackState(w);
    CHECK(t.mode == MODE_WORKFLOW && t.brightness == 200 && t.panelOk && !t.limited && t.idleFallback &&
          t.rejected && t.updates == 0xAB);
}

static void test_sanitize()
{
    char out[32];
    CHECK(sanitize("Well B3", out, sizeof(out)) == 7 && strcmp(out, "Well B3") == 0);
    sanitize("Z 12.5 \xC2\xB5m", out, sizeof(out)); // micro sign
    CHECK(strcmp(out, "Z 12.5 um") == 0);
    sanitize("37 \xC2\xB0" "C", out, sizeof(out)); // degree sign
    CHECK(strcmp(out, "37 oC") == 0);
    sanitize("a\xE2\x82\xAC" "b", out, sizeof(out)); // euro sign: one '?'
    CHECK(strcmp(out, "a?b") == 0);
    sanitize("x\xF0\x9F\x94\xAC" "y", out, sizeof(out)); // 4-byte emoji
    CHECK(strcmp(out, "x?y") == 0);
    sanitize("bad\xC3", out, sizeof(out)); // cut sequence at the end
    CHECK(strcmp(out, "bad?") == 0);
    sanitize("\x80z", out, sizeof(out)); // stray continuation byte
    CHECK(strcmp(out, "?z") == 0);
    sanitize("tab\there", out, sizeof(out));
    CHECK(strcmp(out, "tab here") == 0);
    CHECK(sanitize("abcdef", out, 4) == 3 && strcmp(out, "abc") == 0);
    CHECK(sanitize(nullptr, out, sizeof(out)) == 0 && out[0] == 0);
}

static void test_marquee()
{
    // fits: never moves
    CHECK(marqueeOffset(40, 64, 12345, 1000, 20, 16) == 0);
    // 100 px in 64: pause 1 s, then 20 px/s, period 116 px = 5.8 s
    CHECK(marqueeOffset(100, 64, 500, 1000, 20, 16) == 0);
    CHECK(marqueeOffset(100, 64, 1000, 1000, 20, 16) == 0);
    CHECK(marqueeOffset(100, 64, 2000, 1000, 20, 16) == 20);
    CHECK(marqueeOffset(100, 64, 6700, 1000, 20, 16) == 114);
    CHECK(marqueeOffset(100, 64, 6800 + 500, 1000, 20, 16) == 0); // next cycle, in its pause
    for (uint32_t t = 0; t < 30000; t += 37)
    {
        int o = marqueeOffset(100, 64, t, 1000, 20, 16);
        if (o < 0 || o >= 116)
        {
            CHECK(false);
            break;
        }
    }
}

static void test_steps()
{
    CHECK(stepX(0, 1, 64, 5, 2) == 29);
    CHECK(stepX(0, 4, 64, 5, 2) == 2);
    CHECK(stepX(3, 4, 64, 5, 2) == 57); // last box ends at 62, 2 px margin
    for (int n = 2; n <= 16; n++)
    {
        int sz = stepSize(n);
        int prev = -100;
        for (int i = 0; i < n; i++)
        {
            int x = stepX(i, n, 64, sz, 1);
            CHECK(x >= 1 && x + sz <= 63);
            CHECK(x - prev > sz); // boxes do not touch
            prev = x;
        }
    }
}

static void test_timers()
{
    CHECK(!idleExpired(10000, 0, 0));
    CHECK(!idleExpired(299999, 0, 300));
    CHECK(idleExpired(300000, 0, 300));
    CHECK(idleExpired(5000, 0xFFFFF000u, 1)); // millis() wrap
    CHECK(!interleaveAdvert(5000, 0, 0));
    CHECK(!interleaveAdvert(5000, 0, 10));
    CHECK(interleaveAdvert(15000, 0, 10));
    CHECK(!interleaveAdvert(25000, 0, 10));
    CHECK(clampProgress(-5) == -1 && clampProgress(150) == 100 && clampProgress(42) == 42);
}

int main()
{
    test_names();
    test_565();
    test_drive();
    test_state();
    test_sanitize();
    test_marquee();
    test_steps();
    test_timers();
    if (fails)
    {
        printf("test_ledpanel_logic: %d failures\n", fails);
        return 1;
    }
    printf("test_ledpanel_logic: ok\n");
    return 0;
}
