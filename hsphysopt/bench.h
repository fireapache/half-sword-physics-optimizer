#pragma once

#include <windows.h>
#include <string>

// Starts a capture of frame deltas and per-thread CPU time. Returns false if one is already running
// or frame timing is unavailable.
bool Bench_Start(HMODULE self, const std::wstring& label);

// Ends the capture, appends one line to HSPhysOpt_bench.csv and writes HSPhysOpt_frames_<label>.csv.
bool Bench_Stop();

// Worker-thread tick: drains the frame ring and refreshes the thread CPU snapshot while capturing.
void Bench_Tick();
