#pragma once

// rclone, through librclone.dll (built from librclone/, see BuildRclone.cs there). Every call is an rc call
// (https://rclone.org/rc/): a method name and a JSON object in, an HTTP status and a JSON object out.

#include "Base.h"
#include "Memory.h"

// The app links librclone.dll (librclone.lib), so Windows loads it with the exe, and refuses to start the exe when
// it is missing; the Go runtime can't unload anyway.
//
// Starts rclone with the app's own config, exeDirectory/rclone.conf (never the user's rclone.conf), and its log
// in exeDirectory/rclone.log. exeDirectory ends in a separator. Logs why and returns 0 when it can't.
// Call once, before any rcCall.
// NOTE: rclone points the process's stderr at its log file.
b32 rcInit(MemoryStack* scratch, Str8 exeDirectory);
// input is a JSON object, or "" for none. Returns the status, 200 on success; output is the reply, pushed on stack
// with no terminator (empty when the stack is full).
i32 rcCall(MemoryStack* stack, const char* method, const char* input, Str8* output);
