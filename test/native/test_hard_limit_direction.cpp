// Host test: the lockout direction is the way the axis moved at contact.
#include "../../main/src/motor/HardLimitDirection.h"
#include "test_harness.h"

static void test_plain_contact()
{
    HardLimitDirection d;
    int32_t p = 1000;
    for (int i = 0; i < 10; ++i) d.sample(p += 50, false, true);
    CHECK(d.atContact() == 0);
    d.sample(p += 50, true, false);
    CHECK(d.atContact() == 1);
}

static void test_command_reversed_while_braking()
{
    // The stick was flipped: the command says -1, the axis still runs +.
    HardLimitDirection d;
    int32_t p = 0;
    for (int i = 0; i < 10; ++i) d.sample(p += 50, false, true);
    for (int v = 40; v > 10; v -= 10) d.sample(p += v, false, true);
    d.sample(p += 10, true, false);            // contact while braking
    for (int v = 0; v < 40; v += 10) d.sample(p -= v, true, false); // now it turns
    CHECK(d.atContact() == 1);                 // the wall is on the + side
}

static void test_bounce_keeps_the_first_contact()
{
    HardLimitDirection d;
    int32_t p = 0;
    for (int i = 0; i < 5; ++i) d.sample(p -= 20, false, true);
    d.sample(p -= 20, true, false);
    d.sample(p, false, false);   // chatter, not released for good yet
    d.sample(p += 5, false, false);
    d.sample(p += 5, true, false);
    CHECK(d.atContact() == -1);
}

static void test_release_rearms_for_the_far_end()
{
    HardLimitDirection d;
    int32_t p = 0;
    d.sample(p, false, true);
    d.sample(p -= 20, true, false);
    CHECK(d.atContact() == -1);
    for (int i = 0; i < 5; ++i) d.sample(p += 20, true, false);
    d.sample(p += 20, false, false);
    d.sample(p += 20, false, true);
    CHECK(d.atContact() == 0);
    for (int i = 0; i < 5; ++i) d.sample(p += 20, false, true);
    d.sample(p += 20, true, false);
    CHECK(d.atContact() == 1);
}

static void test_never_moved()
{
    HardLimitDirection d;
    d.sample(0, false, true);
    d.sample(0, true, false);    // switch pressed by hand at standstill
    CHECK(d.atContact() == 0);   // caller falls back to the command
}

int main()
{
    test_plain_contact();
    test_command_reversed_while_braking();
    test_bounce_keeps_the_first_contact();
    test_release_rearms_for_the_far_end();
    test_never_moved();
    FINISH("hard_limit_direction");
}
