#pragma once
#include "MotionReport.h"

// The requests that take time, from the moment they are accepted until each is
// over on all of its axes. Pure C++, tested on the host
// (test/native/test_motion.cpp). Motion.cpp feeds it with the reports of the
// boards and sends the ends.
//
// An axis has at most one open command here. A newer one ends it as Replaced. A
// Stop takes it over: the board then reports the id of the Stop, and with that
// the request ends as Stopped.
class MotionRequests
{
public:
    static constexpr int SIZE = 8;
    static constexpr int AXES = 10;
    static constexpr uint32_t TAKEN_MS = 1000;  // a board has started a command it confirmed
    static constexpr uint32_t SILENT_MS = 3000; // a board that reports nothing for so long is gone

    // Who waits for the end: the host (its qid, always above 0) or one of these
    static constexpr int NOBODY = 0;
    static constexpr int TASK = -1;

    struct Axis
    {
        bool used = false;
        bool seen = false;     // the board has reported this command
        uint8_t commandId = 0; // 0 until it is sent
        uint32_t sentMs = 0;
        MotionEnd end = MotionEnd::Open;
        int32_t position = 0;  // where it ended
    };

    struct Request
    {
        bool used = false;
        bool replied = false; // the end must not come before the reply
        int qid = NOBODY;
        Axis axis[AXES];

        // Open while one axis is. Else how the first axis ended that did not
        // arrive, and Reached when all did.
        MotionEnd end() const
        {
            MotionEnd all = MotionEnd::Reached;
            for (const Axis &a : axis)
            {
                if (a.used && a.end == MotionEnd::Open)
                    return MotionEnd::Open;
                if (a.used && all == MotionEnd::Reached)
                    all = a.end;
            }
            return all;
        }
    };

    bool full() const
    {
        for (const Request &r : requests_)
            if (!r.used)
                return false;
        return true;
    }

    // A request for these axes, one bit each. Returns its handle, or -1 when full.
    int open(int qid, uint16_t axes)
    {
        for (int r = 0; r < SIZE; r++)
        {
            if (requests_[r].used)
                continue;
            requests_[r] = Request();
            requests_[r].used = true;
            requests_[r].qid = qid;
            for (int a = 0; a < AXES; a++)
                requests_[r].axis[a].used = (axes >> a) & 1;
            return r;
        }
        return -1;
    }

    // The open command of this axis goes out, or a Stop for it: from now on it
    // waits for a report with this id. Returns the id it waited for before.
    uint8_t sent(int axis, uint8_t commandId, uint32_t now)
    {
        Axis *a = openOn(axis);
        if (a == nullptr)
            return 0;
        const uint8_t before = a->commandId;
        a->commandId = commandId;
        a->seen = false;
        a->sentMs = now;
        return before;
    }

    // The open command of this axis is over.
    void finish(int axis, MotionEnd end, int32_t position)
    {
        if (Axis *a = openOn(axis))
        {
            a->end = end;
            a->position = position;
        }
    }

    // reportMs: when the board sent this report.
    void update(int axis, const AxisReport &report, uint32_t reportMs, uint32_t now)
    {
        Axis *a = openOn(axis);
        if (a == nullptr || a->commandId == 0)
            return;
        if (report.commandId == a->commandId)
        {
            a->seen = true;
            if (report.end != MotionEnd::Open)
                finish(axis, report.end, report.position);
        }
        // Another command is on the board. Before ours was seen that is the one
        // before, so give the board time to start.
        else if (a->seen || (int32_t)(reportMs - a->sentMs) > (int32_t)TAKEN_MS)
        {
            const bool taken = report.commandId == AxisReport::ID_OTHER ||
                               (a->seen && report.commandId != AxisReport::ID_RESTARTED);
            finish(axis, taken ? MotionEnd::Replaced : MotionEnd::Error, report.position);
        }
        if (a->end == MotionEnd::Open && (int32_t)(now - reportMs) > (int32_t)SILENT_MS &&
            (int32_t)(now - a->sentMs) > (int32_t)TAKEN_MS)
            finish(axis, MotionEnd::Error, report.position);
    }

    // This axis has a command whose end is not known. It counts as moving, also while
    // its board still reports the command before.
    bool isOpen(int axis) { return openOn(axis) != nullptr; }

    void replied(int qid)
    {
        for (Request &r : requests_)
            if (r.used && r.qid == qid)
                r.replied = true;
    }

    // How a request of a task ended. Its place is free after an answer other than Open.
    MotionEnd take(int handle)
    {
        const MotionEnd end = requests_[handle].end();
        if (end != MotionEnd::Open)
            requests_[handle].used = false;
        return end;
    }

    // The request is refused after all: its place is free, and nobody gets an end.
    void drop(int handle) { requests_[handle].used = false; }

    // The task on this board is over: nobody asks for its requests any more.
    void dropTasks()
    {
        for (Request &r : requests_)
            r.used = r.used && r.qid != TASK;
    }

    // The next request of the host that is over and answered. Its place is free after that.
    bool nextEnded(Request &out)
    {
        for (Request &r : requests_)
        {
            if (!r.used || r.qid == TASK || r.end() == MotionEnd::Open)
                continue;
            if (r.qid != NOBODY && !r.replied)
                continue;
            r.used = false;
            if (r.qid == NOBODY)
                continue;
            out = r;
            return true;
        }
        return false;
    }

private:
    Request requests_[SIZE];

    Axis *openOn(int axis)
    {
        if (axis < 0 || axis >= AXES)
            return nullptr;
        for (Request &r : requests_)
            if (r.used && r.axis[axis].used && r.axis[axis].end == MotionEnd::Open)
                return &r.axis[axis];
        return nullptr;
    }
};
