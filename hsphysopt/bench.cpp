#include "bench.h"

#include "frametime.h"
#include "log.h"
#include "stats.h"
#include "threads.h"
#include "util.h"

#include <algorithm>
#include <map>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

namespace
{
	const double kThreadRefreshMs = 1000.0;
	const size_t kTopThreads = 8;

	struct ThreadSpan
	{
		std::wstring name;
		uint64_t startCpu = 0;
		uint64_t lastCpu = 0;
	};

	struct Capture
	{
		bool active = false;
		HMODULE self = nullptr;
		std::wstring label;
		LARGE_INTEGER startTick = {};
		FrameCursor cursor;
		std::vector<float> deltas;
		std::map<DWORD, ThreadSpan> threads;
		double nextRefreshMs = 0.0;
	};

	Capture g_capture;

	double SecondsSince(const LARGE_INTEGER& start)
	{
		LARGE_INTEGER now;
		LARGE_INTEGER frequency;
		QueryPerformanceCounter(&now);
		QueryPerformanceFrequency(&frequency);
		return static_cast<double>(now.QuadPart - start.QuadPart) / static_cast<double>(frequency.QuadPart);
	}

	// Threads that appear after the start count from zero CPU; threads that exit keep their last reading.
	void RefreshThreads(bool initial)
	{
		std::vector<ThreadInfo> snapshot;
		if (!Threads_Snapshot(snapshot))
		{
			return;
		}
		for (const ThreadInfo& info : snapshot)
		{
			auto found = g_capture.threads.find(info.id);
			if (found == g_capture.threads.end())
			{
				ThreadSpan span;
				span.name = info.name;
				span.startCpu = initial ? info.cpu100ns : 0;
				span.lastCpu = info.cpu100ns;
				g_capture.threads.emplace(info.id, std::move(span));
			}
			else
			{
				found->second.lastCpu = info.cpu100ns;
				if (found->second.name.empty())
				{
					found->second.name = info.name;
				}
			}
		}
	}

	std::wstring SanitizeLabel(const std::wstring& label)
	{
		std::wstring clean;
		for (const wchar_t c : label)
		{
			const bool ok = (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || c == L'-' || c == L'_' || c == L'.';
			clean.push_back(ok ? c : L'_');
		}
		return clean.empty() ? std::wstring(L"unnamed") : clean;
	}

	std::string Narrow(const std::wstring& text)
	{
		std::string result;
		for (const wchar_t c : text)
		{
			result.push_back(c < 0x80 && c != L',' && c != L'"' ? static_cast<char>(c) : '_');
		}
		return result;
	}

	bool AppendFile(const std::wstring& path, const std::string& text, bool header, const char* headerLine)
	{
		HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE)
		{
			return false;
		}
		LARGE_INTEGER size = {};
		GetFileSizeEx(file, &size);
		DWORD written = 0;
		if (header && size.QuadPart == 0)
		{
			WriteFile(file, headerLine, static_cast<DWORD>(strlen(headerLine)), &written, nullptr);
		}
		WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
		CloseHandle(file);
		return true;
	}

	bool WriteFrames(const std::wstring& path, const std::vector<float>& deltas)
	{
		std::string text;
		text.reserve(deltas.size() * 8);
		char line[32];
		for (const float delta : deltas)
		{
			const int length = _snprintf_s(line, sizeof(line), _TRUNCATE, "%.3f\n", static_cast<double>(delta));
			text.append(line, static_cast<size_t>(length));
		}
		HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE)
		{
			return false;
		}
		DWORD written = 0;
		WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
		CloseHandle(file);
		return true;
	}

	bool StartsWith(const std::wstring& text, const wchar_t* prefix)
	{
		return text.rfind(prefix, 0) == 0;
	}
}

bool Bench_Start(HMODULE self, const std::wstring& label)
{
	if (g_capture.active)
	{
		Log(L"bench: already running ('%ls'), ignoring start", g_capture.label.c_str());
		return false;
	}
	if (!FrameTime_Active())
	{
		Log(L"bench: frame timing is not active, cannot start");
		return false;
	}
	g_capture = Capture();
	g_capture.active = true;
	g_capture.self = self;
	g_capture.label = SanitizeLabel(label);
	QueryPerformanceCounter(&g_capture.startTick);
	g_capture.cursor = FrameTime_Now();
	RefreshThreads(true);
	g_capture.nextRefreshMs = Log_ElapsedMs() + kThreadRefreshMs;
	Log(L"bench: started '%ls' (%zu threads)", g_capture.label.c_str(), g_capture.threads.size());
	return true;
}

void Bench_Tick()
{
	if (!g_capture.active)
	{
		return;
	}
	FrameTime_Drain(g_capture.cursor, g_capture.deltas);
	if (Log_ElapsedMs() >= g_capture.nextRefreshMs)
	{
		RefreshThreads(false);
		g_capture.nextRefreshMs = Log_ElapsedMs() + kThreadRefreshMs;
	}
}

bool Bench_Stop()
{
	if (!g_capture.active)
	{
		Log(L"bench: not running, ignoring stop");
		return false;
	}
	const double seconds = SecondsSince(g_capture.startTick);
	FrameTime_Drain(g_capture.cursor, g_capture.deltas);
	RefreshThreads(false);
	g_capture.active = false;

	const FrameStats stats = Stats_Compute(g_capture.deltas);

	double gameCpu = 0.0;
	double renderCpu = 0.0;
	double rhiCpu = 0.0;
	std::vector<std::pair<double, std::wstring>> busy;
	for (const auto& pair : g_capture.threads)
	{
		const ThreadSpan& span = pair.second;
		const double pct = static_cast<double>(span.lastCpu - span.startCpu) / 1.0e7 / seconds * 100.0;
		if (span.name == L"GameThread")
		{
			gameCpu += pct;
		}
		else if (StartsWith(span.name, L"RenderThread"))
		{
			renderCpu += pct;
		}
		else if (span.name == L"RHIThread")
		{
			rhiCpu += pct;
		}
		busy.emplace_back(pct, span.name.empty() ? std::wstring(L"tid") + std::to_wstring(pair.first) : span.name);
	}
	std::sort(busy.begin(), busy.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
	std::string top;
	for (size_t i = 0; i < busy.size() && i < kTopThreads; ++i)
	{
		char entry[32];
		_snprintf_s(entry, sizeof(entry), _TRUNCATE, ":%.1f", busy[i].first);
		if (i != 0)
		{
			top += '|';
		}
		top += Narrow(busy[i].second) + entry;
	}

	SYSTEMTIME utc;
	GetSystemTime(&utc);
	char row[2048];
	_snprintf_s(row, sizeof(row), _TRUNCATE, "%04u-%02u-%02uT%02u:%02u:%02uZ,%s,%.2f,%zu,%.2f,%.3f,%.3f,%.3f,%.3f,%.3f,%.2f,%.1f,%.1f,%.1f,%s\n", utc.wYear,
		utc.wMonth, utc.wDay, utc.wHour, utc.wMinute, utc.wSecond, Narrow(g_capture.label).c_str(), seconds, stats.frames, stats.avgFps, stats.avgMs,
		stats.p50Ms, stats.p95Ms, stats.p99Ms, stats.maxMs, stats.low1pctFps, gameCpu, renderCpu, rhiCpu, top.c_str());

	const std::wstring csv = SiblingPath(g_capture.self, L"HSPhysOpt_bench.csv");
	const bool csvOk = AppendFile(csv, row, true,
		"utc_time,label,seconds,frames,avg_fps,avg_ms,p50_ms,p95_ms,p99_ms,max_ms,low1pct_fps,gt_cpu_pct,rt_cpu_pct,rhi_cpu_pct,top_threads\n");
	const std::wstring framesName = L"HSPhysOpt_frames_" + g_capture.label + L".csv";
	const bool framesOk = WriteFrames(SiblingPath(g_capture.self, framesName.c_str()), g_capture.deltas);
	Log(L"bench: stopped '%ls': %.2f s, %zu frames, avg %.1f fps, p99 %.2f ms, GT %.1f%% RT %.1f%% RHI %.1f%% (csv %ls, frames %ls)", g_capture.label.c_str(),
		seconds, stats.frames, stats.avgFps, stats.p99Ms, gameCpu, renderCpu, rhiCpu, csvOk ? L"ok" : L"FAILED", framesOk ? L"ok" : L"FAILED");
	g_capture.deltas.clear();
	g_capture.threads.clear();
	return csvOk && framesOk;
}
