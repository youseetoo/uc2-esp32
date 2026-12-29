// Host test of the axis report (status byte on the CAN bus) and of the table of
// open requests: every accepted request ends once, with the right word.
#include "../../main/src/motor/MotionRequests.h"
#include "test_harness.h"
#include <cstring>

typedef MotionRequests::Request Request;
static const uint16_t X = 1 << 1, Y = 1 << 2;

static AxisReport report(uint8_t id, MotionEnd end, int32_t position)
{
    AxisReport r;
    r.commandId = id;
    r.end = end;
    r.position = position;
    r.moving = end == MotionEnd::Open;
    return r;
}

static void test_status_byte()
{
    for (int e = 0; e <= (int)MotionEnd::Replaced; e++)
        for (int limit = -1; limit <= 1; limit++)
            for (int bits = 0; bits < 4; bits++)
            {
                AxisReport out, in;
                out.end = (MotionEnd)e;
                out.limit = (int8_t)limit;
                out.moving = bits & 1;
                out.homed = bits & 2;
                CHECK((out.status() & 0x02) == 0); // the toggle bit is free
                in.setStatus(out.status() | 0x02);
                CHECK(in.end == out.end && in.limit == out.limit);
                CHECK(in.moving == out.moving && in.homed == out.homed);
            }
}

// A scan gives an axis no command that stands at the next place already.
static void test_stands_at()
{
    CHECK(report(20, MotionEnd::Reached, 100).standsAt(100, 20));
    CHECK(report(20, MotionEnd::Stopped, 100).standsAt(100, 20));
    CHECK(!report(20, MotionEnd::Reached, 101).standsAt(100, 20));
    CHECK(!report(20, MotionEnd::Open, 100).standsAt(100, 20));    // it only passes there
    CHECK(!report(20, MotionEnd::Reached, 100).standsAt(100, 21)); // it was sent on since
    AxisReport turning = report(20, MotionEnd::Reached, 100);
    turning.moving = true;
    CHECK(!turning.standsAt(100, 20));
}

static void test_reached_once_and_after_the_reply()
{
    MotionRequests m;
    Request r;
    CHECK(m.open(7, X) >= 0);
    m.sent(1, 20, 1000);
    // the board still reports the command before, which had reached its target
    m.update(1, report(19, MotionEnd::Reached, 0), 1010, 1010);
    CHECK(!m.nextEnded(r));
    CHECK(m.isOpen(1) && !m.isOpen(2));
    m.update(1, report(20, MotionEnd::Open, 50), 1020, 1020);
    m.update(1, report(20, MotionEnd::Reached, 100), 1500, 1500);
    CHECK(!m.isOpen(1));
    CHECK(!m.nextEnded(r)); // no end before the reply
    m.replied(6);
    CHECK(!m.nextEnded(r));
    m.replied(7);
    CHECK(m.nextEnded(r));
    CHECK(r.qid == 7 && r.end() == MotionEnd::Reached && r.axis[1].position == 100);
    CHECK(!m.nextEnded(r));
}

static void test_two_axes_end_together()
{
    MotionRequests m;
    Request r;
    m.open(8, X | Y);
    m.replied(8);
    m.sent(1, 20, 0);
    m.sent(2, 21, 0);
    m.update(1, report(20, MotionEnd::Reached, 10), 5, 5);
    CHECK(!m.nextEnded(r));
    m.update(2, report(21, MotionEnd::Limit, 20), 9, 9);
    CHECK(m.nextEnded(r));
    CHECK(r.end() == MotionEnd::Limit);
    CHECK(r.axis[1].end == MotionEnd::Reached && r.axis[2].end == MotionEnd::Limit);
    CHECK(!r.axis[0].used && !r.axis[3].used);
}

static void test_replaced()
{
    MotionRequests m;
    Request r;
    // by the host
    m.open(1, X);
    m.replied(1);
    m.sent(1, 20, 0);
    m.finish(1, MotionEnd::Replaced, 33);
    m.open(2, X);
    m.sent(1, 21, 10);
    m.update(1, report(21, MotionEnd::Open, 40), 20, 20);
    CHECK(m.nextEnded(r) && r.qid == 1 && r.end() == MotionEnd::Replaced && r.axis[1].position == 33);
    // by the gamepad
    m.replied(2);
    m.update(1, report(0, MotionEnd::Open, 44), 30, 30);
    CHECK(m.nextEnded(r) && r.qid == 2 && r.end() == MotionEnd::Replaced && r.axis[1].position == 44);
    // by the gamepad, before the board reported our command
    m.open(3, X);
    m.replied(3);
    m.sent(1, 22, 100);
    m.update(1, report(0, MotionEnd::Open, 50), 200, 200);
    CHECK(!m.nextEnded(r)); // could still be the command before
    m.update(1, report(0, MotionEnd::Open, 51), 1101, 1101);
    CHECK(m.nextEnded(r) && r.end() == MotionEnd::Replaced);
}

static void test_error()
{
    MotionRequests m;
    Request r;
    // the board restarted during the move
    m.open(1, X);
    m.replied(1);
    m.sent(1, 20, 0);
    m.update(1, report(20, MotionEnd::Open, 5), 10, 10);
    m.update(1, report(255, MotionEnd::Reached, 5), 900, 900);
    CHECK(m.nextEnded(r) && r.end() == MotionEnd::Error);
    // it confirmed the command but never started it
    m.open(2, X);
    m.replied(2);
    m.sent(1, 21, 1000);
    m.update(1, report(20, MotionEnd::Reached, 5), 1900, 1900);
    CHECK(!m.nextEnded(r));
    m.update(1, report(20, MotionEnd::Reached, 5), 2001, 2001);
    CHECK(m.nextEnded(r) && r.end() == MotionEnd::Error);
    // it reports nothing any more
    m.open(3, X);
    m.replied(3);
    m.sent(1, 22, 5000);
    m.update(1, report(22, MotionEnd::Open, 7), 5010, 5010);
    m.update(1, report(22, MotionEnd::Open, 7), 5010, 8010);
    CHECK(!m.nextEnded(r));
    m.update(1, report(22, MotionEnd::Open, 7), 5010, 8011);
    CHECK(m.nextEnded(r) && r.end() == MotionEnd::Error && r.axis[1].position == 7);
}

static void test_no_time_limit()
{
    MotionRequests m;
    Request r;
    m.open(1, X);
    m.replied(1);
    m.sent(1, 20, 0);
    for (uint32_t t = 0; t < 3600000; t += 500)
        m.update(1, report(20, MotionEnd::Open, (int32_t)t), t, t);
    CHECK(!m.nextEnded(r));
    m.update(1, report(20, MotionEnd::Reached, 9), 3600000, 3600000);
    CHECK(m.nextEnded(r) && r.end() == MotionEnd::Reached);
}

static void test_stop()
{
    MotionRequests m;
    Request r;
    m.open(1, X);
    m.replied(1);
    m.sent(1, 20, 0);
    CHECK(m.sent(1, 21, 5) == 20); // the Stop, before the board reported the move at all
    m.update(1, report(19, MotionEnd::Reached, 0), 10, 10);
    CHECK(!m.nextEnded(r));
    m.update(1, report(21, MotionEnd::Stopped, 3), 20, 20);
    CHECK(m.nextEnded(r) && r.end() == MotionEnd::Stopped && r.axis[1].position == 3);
    CHECK(m.sent(1, 22, 30) == 0); // a Stop at rest: nothing to end
    CHECK(!m.nextEnded(r));
}

static void test_drop()
{
    MotionRequests m;
    Request r;
    const int h = m.open(1, X); // the board did not take the command
    m.sent(1, 20, 0);
    m.drop(h);
    m.replied(1);
    m.update(1, report(20, MotionEnd::Stopped, 1), 5, 5);
    CHECK(!m.nextEnded(r));
    CHECK(m.open(2, X) == h);
}

static void test_who_waits()
{
    MotionRequests m;
    Request r;
    // a request without a qid gets no end and leaves no trace
    m.open(MotionRequests::NOBODY, X);
    m.sent(1, 20, 0);
    m.update(1, report(20, MotionEnd::Reached, 1), 5, 5);
    CHECK(!m.nextEnded(r));
    // a task on the board asks for it itself
    const int h = m.open(MotionRequests::TASK, X);
    m.sent(1, 21, 10);
    CHECK(m.take(h) == MotionEnd::Open);
    m.update(1, report(21, MotionEnd::Reached, 2), 15, 15);
    CHECK(!m.nextEnded(r));
    CHECK(m.take(h) == MotionEnd::Reached);
    // one that ends without asking for the end of its last move leaves no trace either
    m.open(MotionRequests::TASK, X);
    m.dropTasks();

    int n = 0;
    while (m.open(100 + n, X) >= 0)
        n++;
    CHECK(n == MotionRequests::SIZE); // so both places above were free again
    CHECK(m.full());
}

static void test_words()
{
    CHECK(!std::strcmp(motionEndWord(MotionEnd::Reached), "reached"));
    CHECK(!std::strcmp(motionEndWord(MotionEnd::Replaced), "replaced"));
    CHECK(!std::strcmp(motionEndWord((MotionEnd)7), "error"));
}

int main()
{
    test_status_byte();
    test_stands_at();
    test_reached_once_and_after_the_reply();
    test_two_axes_end_together();
    test_replaced();
    test_error();
    test_no_time_limit();
    test_stop();
    test_drop();
    test_who_waits();
    test_words();
    FINISH("motion");
}
