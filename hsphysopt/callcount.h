#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string>

// Counting hooks on host-exe functions (by RVA), for questions like "how many physics steps per frame".
// The detours only increment a counter and forward up to 8 integer/pointer arguments unchanged; they do
// no floating-point work, so XMM argument and return registers pass through untouched.
// withDt: the function is (this, double dt, ...); dt is summed and logged as simulated time per wall time.
bool CallCount_Add(uintptr_t rva, const std::wstring& label, bool withDt = false, bool capture = false, bool perRcx = false);

// Capture mode: records the first argument (rcx) of 'capture' hooks once armed, up to 512 values.
void CallCount_CaptureArm();
// Which argument capture hooks record: 0 = rcx (default), 1 = rdx, 2 = r8, 3 = r9 (applies to the next capture hook added).
void CallCount_SetCaptureArg(int index);
void CallCount_CaptureDump();

// Logs calls and calls-per-frame for every active counter over the last report window, then resets.
void CallCount_Report(size_t frames, double wallMs);
