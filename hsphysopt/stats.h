#pragma once

#include <stddef.h>
#include <vector>

struct FrameStats
{
	size_t frames = 0;
	double totalMs = 0.0;
	double avgMs = 0.0;
	double avgFps = 0.0;
	double p50Ms = 0.0;
	double p95Ms = 0.0;
	double p99Ms = 0.0;
	double maxMs = 0.0;
	double low1pctFps = 0.0;
};

// Frame deltas in milliseconds (taken by value, sorted internally).
FrameStats Stats_Compute(std::vector<float> deltas);
