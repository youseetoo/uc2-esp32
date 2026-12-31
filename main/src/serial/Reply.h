#pragma once
#include <cJSON.h>
#include <cstdarg>
#include <cstdio>

// What a handler returns is the body of the reply: the data of a _get, nothing
// (ok()) for a command that was taken, or a refusal. The dispatcher in
// SerialProcess.cpp adds "qid" and "ok"; nothing else does. The body is a new object,
// never the request itself: the dispatcher deletes both.
namespace Reply
{
    // The words a host acts on. The list is part of the protocol (DOCS/SERIAL_PROTOCOL.md).
    constexpr const char *BAD_REQUEST = "bad_request";   // the request makes no sense as it is
    constexpr const char *UNKNOWN_TASK = "unknown_task"; // this image has no such command
    constexpr const char *BUSY = "busy";                 // not now
    constexpr const char *LIMIT = "limit";               // an end switch locks this direction
    constexpr const char *UNREACHABLE = "unreachable";   // the board on the CAN bus did not answer
    constexpr const char *ESTOP = "estop";               // the emergency stop is pressed

    inline cJSON *ok() { return cJSON_CreateObject(); }

    // error: one of the words above. The message is for people.
    __attribute__((format(printf, 2, 3))) inline cJSON *refuse(const char *error, const char *message, ...)
    {
        char text[160];
        va_list args;
        va_start(args, message);
        vsnprintf(text, sizeof(text), message, args);
        va_end(args);
        cJSON *body = cJSON_CreateObject();
        cJSON_AddStringToObject(body, "error", error);
        cJSON_AddStringToObject(body, "message", text);
        return body;
    }

    inline bool refused(const cJSON *body) { return cJSON_HasObjectItem(body, "error"); }
}
