#pragma once

#include <windows.h>
#include <stdint.h>
#include <vector>

// Position in the frame-delta ring buffer; each consumer owns one.
struct FrameCursor
{
	uint64_t next = 0;
};

// Hooks IDXGISwapChain::Present (address read from a temporary D3D11 swap chain). Logs and returns
// false on failure; the rest of the DLL keeps working without frame timing.
bool FrameTime_Init(int reportSeconds);

bool FrameTime_Active();

// Cursor at the current end of the ring buffer.
FrameCursor FrameTime_Now();

// Appends the frame deltas (ms) produced since the cursor to out and advances it. Returns the number
// of frames that were overwritten before they could be read.
uint64_t FrameTime_Drain(FrameCursor& cursor, std::vector<float>& out);

// Worker-thread tick: logs the FPS summary once per report interval.
void FrameTime_Poll();
