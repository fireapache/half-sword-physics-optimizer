#include "stats.h"

#include <algorithm>

namespace
{
	double Percentile(const std::vector<float>& sorted, double fraction)
	{
		const size_t index = static_cast<size_t>(fraction * static_cast<double>(sorted.size() - 1) + 0.5);
		return sorted[index];
	}
}

FrameStats Stats_Compute(std::vector<float> deltas)
{
	FrameStats stats;
	stats.frames = deltas.size();
	if (deltas.empty())
	{
		return stats;
	}

	std::sort(deltas.begin(), deltas.end());
	for (const float delta : deltas)
	{
		stats.totalMs += delta;
	}
	stats.avgMs = stats.totalMs / static_cast<double>(deltas.size());
	stats.avgFps = stats.avgMs > 0.0 ? 1000.0 / stats.avgMs : 0.0;
	stats.p50Ms = Percentile(deltas, 0.50);
	stats.p95Ms = Percentile(deltas, 0.95);
	stats.p99Ms = Percentile(deltas, 0.99);
	stats.maxMs = deltas.back();

	size_t slowCount = deltas.size() / 100;
	if (slowCount == 0)
	{
		slowCount = 1;
	}
	double slowSum = 0.0;
	for (size_t i = deltas.size() - slowCount; i < deltas.size(); ++i)
	{
		slowSum += deltas[i];
	}
	const double slowMean = slowSum / static_cast<double>(slowCount);
	stats.low1pctFps = slowMean > 0.0 ? 1000.0 / slowMean : 0.0;
	return stats;
}
