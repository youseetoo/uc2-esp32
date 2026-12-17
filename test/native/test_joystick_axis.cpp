// Host test of the stick -> jog speed conversion (dead zone, inversion, gate).
#include "../../main/src/motor/JoystickAxis.h"
#include "test_harness.h"

using namespace JoystickAxis;

static void test_dead_zone()
{
    CHECK(curve(0) == 0.0f);
    CHECK(curve(kDeadZone) == 0.0f);
    CHECK(curve(-kDeadZone) == 0.0f);
    // a DS4 that rests 6 steps off centre does not creep
    CHECK(curve(6 * 256) == 0.0f);
    CHECK(curve(-6 * 256) == 0.0f);
    // it starts slowly at the edge, without a jump
    CHECK(curve(kDeadZone + 256) > 0.0f);
    CHECK(curve(kDeadZone + 256) < 0.02f);
}

static void test_full_scale_is_symmetric()
{
    // 8-bit pads: 255 -> 32512, 0 -> -32768
    CHECK(curve(32767) == 1.0f);
    CHECK(curve(-32767) == -1.0f);
    CHECK(curve(-32768) == -1.0f);
    CHECK(curve(32512) > 0.97f);
}

static void test_monotonic_and_odd()
{
    float last = -2.0f;
    for (int32_t raw = -32767; raw <= 32767; raw += 7)
    {
        const float v = curve(raw);
        CHECK(v >= last);
        CHECK(v == -curve(-raw));
        last = v;
    }
}

static void test_inversion_keeps_both_directions()
{
    for (int32_t raw = -32768; raw <= 32767; raw += 256)
    {
        const int32_t normal = speed(raw, 50000.0f, false);
        const int32_t inverted = speed(raw, 50000.0f, true);
        CHECK(normal == -inverted);
        if (!atRest(raw))
            CHECK((normal > 0) == (raw > 0) && normal != 0);
    }
    CHECK(speed(32767, 50000.0f, true) == -50000);
    CHECK(speed(-32768, 50000.0f, true) == 50000);
}

static void test_gate()
{
    Gate g;
    // tipped while connecting: off, also after the hold changes
    CHECK(!g.pass(9000));
    CHECK(!g.pass(-20000));
    // let go once -> armed, then every value passes and 0 is really 0
    CHECK(g.pass(100));
    CHECK(g.pass(9000));
    CHECK(curve(0) == 0.0f);
    g.reset();
    CHECK(!g.pass(9000));
}

int main()
{
    test_dead_zone();
    test_full_scale_is_symmetric();
    test_monotonic_and_odd();
    test_inversion_keeps_both_directions();
    test_gate();
    FINISH("joystick_axis");
}
