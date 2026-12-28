#pragma once
#include "cJSON.h"
#include <stdint.h>

// The serial port to the host: one JSON object per line in both directions
// (DOCS/SERIAL_PROTOCOL.md). Three kinds of line leave this board:
//   reply  exactly one per request, written here from what the handler returns
//   end    one per request that takes time, written by motor/Motion.cpp
//   event  what nobody asked for: event()
namespace SerialProcess
{
    void setup();
    void loop(); // reads the port

    // Send a line; waits while the queue is full. Takes the JSON over.
    void send(cJSON *line);
    // Send an event; dropped while the queue is full, and the next one says how
    // many were lost. Takes the fields over.
    void event(const char *name, cJSON *fields = nullptr);

    uint32_t droppedLines(); // lines from the host that were no JSON object
}
