#include "profiler.h"

#include "log.h"
#include "threads.h"
#include "util.h"

#include <algorithm>
#include <atomic>
#include <stdio.h>
#include <string.h>
#include <timeapi.h>
#include <tlhelp32.h>

namespace
{
	bool g_rawLeaf = false;
	const int kMaxFrames = 48;
	const size_t kMaxTargets = 512;
	const size_t kMaxGroups = 64;
	const size_t kTableSize = 1u << 18;
	const size_t kStackTableSize = 1u << 14;
	const size_t kStackKeep = 300;
	const double kRefreshMs = 500.0;
	const wchar_t* const kDefaultPrefixes[] = { L"GameThread", L"Chaos", L"Foreground Worker", L"Background Worker", L"RenderThread", L"RHIThread", L"tid" };

	struct ModuleInfo
	{
		uint64_t base = 0;
		uint32_t size = 0;
		std::wstring name;
		const RUNTIME_FUNCTION* pdata = nullptr;
		uint32_t pdataCount = 0;
	};

	struct Target
	{
		DWORD id = 0;
		HANDLE handle = nullptr;
		uint32_t group = 0;
	};

	struct Slot
	{
		uint64_t key = 0;
		uint32_t exclusive = 0;
		uint32_t inclusive = 0;
	};

	struct StackSlot
	{
		uint64_t hash = 0;
		uint32_t count = 0;
		uint32_t group = 0;
		uint32_t depth = 0;
		uint64_t frames[kMaxFrames] = {};
	};

	// Scratch written while a target is suspended: fixed arrays only.
	struct Sample
	{
		int depth = 0;
		uint64_t fn[kMaxFrames] = {};
		bool raw[kMaxFrames] = {};
	};

	struct Job
	{
		HMODULE self = nullptr;
		int seconds = 0;
		std::vector<std::wstring> prefixes;
	};

	std::atomic<bool> g_running(false);
	int g_nextIndex = 1;

	CONTEXT g_context;
	Sample g_sample;

	Target g_targets[kMaxTargets];
	size_t g_targetCount = 0;
	std::vector<std::wstring> g_groupNames;
	bool g_groupStacks[kMaxGroups];
	uint64_t g_groupSamples[kMaxGroups];
	std::vector<ModuleInfo> g_modules;
	uint32_t g_mainModule = 0;
	Slot* g_table = nullptr;
	StackSlot* g_stacks = nullptr;
	uint64_t g_totalSamples = 0;
	uint64_t g_contextFailures = 0;
	uint64_t g_tableDrops = 0;
	uint64_t g_stackDrops = 0;

	std::wstring StripDigits(const std::wstring& name)
	{
		std::wstring result;
		for (const wchar_t c : name)
		{
			if (c < L'0' || c > L'9')
			{
				result.push_back(c);
			}
		}
		return result;
	}

	bool MatchesPrefix(const std::wstring& name, const std::vector<std::wstring>& prefixes)
	{
		for (const std::wstring& prefix : prefixes)
		{
			if (prefix == L"*" || name.rfind(prefix, 0) == 0)
			{
				return true;
			}
		}
		return false;
	}

	uint32_t GroupFor(const std::wstring& group)
	{
		for (size_t i = 0; i < g_groupNames.size(); ++i)
		{
			if (g_groupNames[i] == group)
			{
				return static_cast<uint32_t>(i);
			}
		}
		if (g_groupNames.size() >= kMaxGroups)
		{
			return static_cast<uint32_t>(kMaxGroups - 1);
		}
		g_groupNames.push_back(group);
		const size_t index = g_groupNames.size() - 1;
		g_groupStacks[index] = group == L"GameThread" || group.find(L"Chaos") != std::wstring::npos || group.find(L"Physics") != std::wstring::npos
			|| group.rfind(L"tid-", 0) == 0 || group.rfind(L"Foreground Worker", 0) == 0;
		return static_cast<uint32_t>(index);
	}

	// Exception directory (.pdata) of a loaded image; empty if the headers are not readable.
	void ReadPdata(ModuleInfo& module)
	{
		__try
		{
			const BYTE* base = reinterpret_cast<const BYTE*>(module.base);
			const IMAGE_DOS_HEADER* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
			if (dos->e_magic != IMAGE_DOS_SIGNATURE)
			{
				return;
			}
			const IMAGE_NT_HEADERS64* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
			if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
			{
				return;
			}
			const IMAGE_DATA_DIRECTORY& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
			if (directory.VirtualAddress != 0 && directory.Size >= sizeof(RUNTIME_FUNCTION))
			{
				module.pdata = reinterpret_cast<const RUNTIME_FUNCTION*>(base + directory.VirtualAddress);
				module.pdataCount = directory.Size / sizeof(RUNTIME_FUNCTION);
			}
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			module.pdata = nullptr;
			module.pdataCount = 0;
		}
	}

	void LoadModules()
	{
		g_modules.clear();
		ModuleInfo unknown;
		unknown.name = L"?";
		g_modules.push_back(unknown);
		HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, GetCurrentProcessId());
		if (snapshot == INVALID_HANDLE_VALUE)
		{
			return;
		}
		std::vector<ModuleInfo> found;
		MODULEENTRY32W entry = {};
		entry.dwSize = sizeof(entry);
		for (BOOL more = Module32FirstW(snapshot, &entry); more; more = Module32NextW(snapshot, &entry))
		{
			ModuleInfo module;
			module.base = reinterpret_cast<uint64_t>(entry.modBaseAddr);
			module.size = entry.modBaseSize;
			module.name = entry.szModule;
			ReadPdata(module);
			found.push_back(std::move(module));
		}
		CloseHandle(snapshot);
		std::sort(found.begin(), found.end(), [](const ModuleInfo& a, const ModuleInfo& b) { return a.base < b.base; });
		const uint64_t main = reinterpret_cast<uint64_t>(GetModuleHandleW(nullptr));
		for (ModuleInfo& module : found)
		{
			if (module.base == main)
			{
				g_mainModule = static_cast<uint32_t>(g_modules.size());
			}
			g_modules.push_back(std::move(module));
		}
	}

	// Module id (index into g_modules, 0 = unknown) and image-relative address.
	uint32_t Resolve(uint64_t address, uint32_t& rva)
	{
		size_t low = 1;
		size_t high = g_modules.size();
		while (low < high)
		{
			const size_t mid = (low + high) / 2;
			if (g_modules[mid].base <= address)
			{
				low = mid + 1;
			}
			else
			{
				high = mid;
			}
		}
		if (low > 1)
		{
			const ModuleInfo& module = g_modules[low - 1];
			if (address - module.base < module.size)
			{
				rva = static_cast<uint32_t>(address - module.base);
				return static_cast<uint32_t>(low - 1);
			}
		}
		rva = static_cast<uint32_t>(address);
		return 0;
	}

	// A pc without unwind info (leaf function without a stack frame) lies in a gap between .pdata
	// functions: the end of the preceding function, rounded up to 16, is the best start estimate.
	uint32_t GapStart(const ModuleInfo& module, uint32_t rva)
	{
		size_t low = 0;
		size_t high = module.pdataCount;
		while (low < high)
		{
			const size_t mid = (low + high) / 2;
			if (module.pdata[mid].BeginAddress <= rva)
			{
				low = mid + 1;
			}
			else
			{
				high = mid;
			}
		}
		if (low == 0)
		{
			return rva;
		}
		const uint32_t end = module.pdata[low - 1].EndAddress;
		if (end > rva)
		{
			return rva;
		}
		const uint32_t start = (end + 15u) & ~15u;
		return start <= rva ? start : rva;
	}

	// Runs while the target is suspended: no allocation, no locks, no logging.
	int WalkStack(CONTEXT& context, Sample& sample)
	{
		int depth = 0;
		__try
		{
			while (depth < kMaxFrames)
			{
				const DWORD64 pc = context.Rip;
				if (pc == 0)
				{
					break;
				}
				DWORD64 base = 0;
				PRUNTIME_FUNCTION entry = RtlLookupFunctionEntry(depth == 0 ? pc : pc - 1, &base, nullptr);
				if (base == 0)
				{
					break;
				}
				// 'raw' mode keeps the exact leaf instruction address (instruction-level hotspots)
				sample.fn[depth] = (entry != nullptr && !(depth == 0 && g_rawLeaf)) ? base + entry->BeginAddress : pc;
				sample.raw[depth] = entry == nullptr;
				++depth;
				const DWORD64 stackBefore = context.Rsp;
				if (entry != nullptr)
				{
					PVOID handlerData = nullptr;
					DWORD64 establisher = 0;
					RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, pc, entry, &context, &handlerData, &establisher, nullptr);
				}
				else
				{
					context.Rip = *reinterpret_cast<const DWORD64*>(context.Rsp);
					context.Rsp += 8;
				}
				if (context.Rsp <= stackBefore)
				{
					break;
				}
			}
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
		}
		return depth;
	}

	Slot* FindSlot(uint64_t key)
	{
		const uint64_t stored = key | (1ull << 63);
		size_t index = static_cast<size_t>((stored * 0x9E3779B97F4A7C15ull) >> 40) & (kTableSize - 1);
		for (int probe = 0; probe < 256; ++probe)
		{
			Slot& slot = g_table[index];
			if (slot.key == stored)
			{
				return &slot;
			}
			if (slot.key == 0)
			{
				slot.key = stored;
				return &slot;
			}
			index = (index + 1) & (kTableSize - 1);
		}
		return nullptr;
	}

	void CountStack(uint32_t group, const uint64_t* frames, int depth)
	{
		uint64_t hash = 0xcbf29ce484222325ull ^ group;
		for (int i = 0; i < depth; ++i)
		{
			hash = (hash ^ frames[i]) * 0x100000001b3ull;
		}
		hash |= 1;
		size_t index = static_cast<size_t>(hash >> 40) & (kStackTableSize - 1);
		for (int probe = 0; probe < 256; ++probe)
		{
			StackSlot& slot = g_stacks[index];
			if (slot.hash == hash)
			{
				++slot.count;
				return;
			}
			if (slot.hash == 0)
			{
				slot.hash = hash;
				slot.count = 1;
				slot.group = group;
				slot.depth = static_cast<uint32_t>(depth);
				memcpy(slot.frames, frames, static_cast<size_t>(depth) * sizeof(uint64_t));
				return;
			}
			index = (index + 1) & (kStackTableSize - 1);
		}
		++g_stackDrops;
	}

	// Runs after the target was resumed.
	void Aggregate(const Sample& sample, uint32_t group)
	{
		uint64_t keys[kMaxFrames];
		uint64_t frames[kMaxFrames];
		for (int i = 0; i < sample.depth; ++i)
		{
			uint32_t rva = 0;
			const uint32_t module = Resolve(sample.fn[i], rva);
			if (sample.raw[i] && module != 0)
			{
				rva = GapStart(g_modules[module], rva);
			}
			frames[i] = (static_cast<uint64_t>(module) << 32) | rva;
			keys[i] = (static_cast<uint64_t>(group) << 48) | frames[i];
		}

		Slot* leaf = FindSlot(keys[0]);
		if (leaf != nullptr)
		{
			++leaf->exclusive;
		}
		else
		{
			++g_tableDrops;
		}
		for (int i = 0; i < sample.depth; ++i)
		{
			bool seen = false;
			for (int j = 0; j < i && !seen; ++j)
			{
				seen = keys[j] == keys[i];
			}
			if (seen)
			{
				continue;
			}
			Slot* slot = FindSlot(keys[i]);
			if (slot != nullptr)
			{
				++slot->inclusive;
			}
			else
			{
				++g_tableDrops;
			}
		}
		if (g_groupStacks[group])
		{
			CountStack(group, frames, sample.depth);
		}
		++g_groupSamples[group];
		++g_totalSamples;
	}

	void RefreshTargets(const std::vector<std::wstring>& prefixes)
	{
		HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
		if (snapshot == INVALID_HANDLE_VALUE)
		{
			return;
		}
		std::vector<DWORD> alive;
		const DWORD process = GetCurrentProcessId();
		const DWORD self = GetCurrentThreadId();
		THREADENTRY32 entry = {};
		entry.dwSize = sizeof(entry);
		for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry))
		{
			entry.dwSize = sizeof(entry);
			if (entry.th32OwnerProcessID != process || entry.th32ThreadID == self)
			{
				continue;
			}
			alive.push_back(entry.th32ThreadID);
			bool known = false;
			for (size_t i = 0; i < g_targetCount && !known; ++i)
			{
				known = g_targets[i].id == entry.th32ThreadID;
			}
			if (known || g_targetCount >= kMaxTargets)
			{
				continue;
			}
			HANDLE handle = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, entry.th32ThreadID);
			if (handle == nullptr)
			{
				continue;
			}
			std::wstring name = Threads_Name(handle);
			const bool unnamed = name.empty();
			if (unnamed)
			{
				// Unnamed threads (e.g. the Chaos physics thread) get a per-thread group "tid-<id as letters>"
				// so StripDigits keeps them apart; match them with prefix "tid" or "*".
				name = L"tid-";
				for (wchar_t c : std::to_wstring(entry.th32ThreadID))
				{
					name.push_back(static_cast<wchar_t>(L'a' + (c - L'0')));
				}
			}
			if (!MatchesPrefix(name, prefixes))
			{
				CloseHandle(handle);
				continue;
			}
			Target& target = g_targets[g_targetCount++];
			target.id = entry.th32ThreadID;
			target.handle = handle;
			target.group = GroupFor(unnamed ? name : StripDigits(name));
		}
		CloseHandle(snapshot);

		size_t kept = 0;
		for (size_t i = 0; i < g_targetCount; ++i)
		{
			if (std::find(alive.begin(), alive.end(), g_targets[i].id) == alive.end())
			{
				CloseHandle(g_targets[i].handle);
				continue;
			}
			g_targets[kept++] = g_targets[i];
		}
		g_targetCount = kept;
	}

	std::string Narrow(const std::wstring& text)
	{
		std::string result;
		for (const wchar_t c : text)
		{
			result.push_back(c < 0x80 && c != L',' ? static_cast<char>(c) : '_');
		}
		return result;
	}

	bool WriteText(const std::wstring& path, const std::string& text)
	{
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

	std::string FrameText(uint64_t frame)
	{
		const uint32_t module = static_cast<uint32_t>(frame >> 32);
		char buffer[64];
		_snprintf_s(buffer, sizeof(buffer), _TRUNCATE, "%x", static_cast<uint32_t>(frame));
		if (module == g_mainModule)
		{
			return buffer;
		}
		return Narrow(g_modules[module].name) + "+" + buffer;
	}

	bool WriteProfile(const std::wstring& path)
	{
		std::vector<const Slot*> rows;
		for (size_t i = 0; i < kTableSize; ++i)
		{
			if (g_table[i].key != 0 && g_table[i].inclusive >= 2)
			{
				rows.push_back(&g_table[i]);
			}
		}
		std::sort(rows.begin(), rows.end(), [](const Slot* a, const Slot* b)
		{
			return a->exclusive != b->exclusive ? a->exclusive > b->exclusive : a->inclusive > b->inclusive;
		});

		std::string text = "group,module,func_rva,exclusive,inclusive\n";
		char line[512];
		for (const Slot* slot : rows)
		{
			const uint64_t key = slot->key & ~(1ull << 63);
			const uint32_t group = static_cast<uint32_t>(key >> 48);
			const uint32_t module = static_cast<uint32_t>((key >> 32) & 0xffff);
			_snprintf_s(line, sizeof(line), _TRUNCATE, "%s,%s,0x%x,%u,%u\n", Narrow(g_groupNames[group]).c_str(), Narrow(g_modules[module].name).c_str(),
				static_cast<uint32_t>(key), slot->exclusive, slot->inclusive);
			text += line;
		}
		return WriteText(path, text);
	}

	bool WriteStacks(const std::wstring& path)
	{
		std::string text = "count,group,rva1;rva2;...\n";
		for (size_t group = 0; group < g_groupNames.size(); ++group)
		{
			if (!g_groupStacks[group])
			{
				continue;
			}
			std::vector<const StackSlot*> rows;
			for (size_t i = 0; i < kStackTableSize; ++i)
			{
				if (g_stacks[i].hash != 0 && g_stacks[i].group == group)
				{
					rows.push_back(&g_stacks[i]);
				}
			}
			std::sort(rows.begin(), rows.end(), [](const StackSlot* a, const StackSlot* b) { return a->count > b->count; });
			if (rows.size() > kStackKeep)
			{
				rows.resize(kStackKeep);
			}
			for (const StackSlot* slot : rows)
			{
				text += std::to_string(slot->count) + "," + Narrow(g_groupNames[group]) + ",";
				for (uint32_t i = 0; i < slot->depth; ++i)
				{
					text += (i != 0 ? ";" : "") + FrameText(slot->frames[i]);
				}
				text += "\n";
			}
		}
		return WriteText(path, text);
	}

	bool FileExists(const std::wstring& path)
	{
		return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
	}

	void ResetState()
	{
		g_targetCount = 0;
		g_groupNames.clear();
		memset(g_groupStacks, 0, sizeof(g_groupStacks));
		memset(g_groupSamples, 0, sizeof(g_groupSamples));
		g_modules.clear();
		g_mainModule = 0;
		g_totalSamples = 0;
		g_contextFailures = 0;
		g_tableDrops = 0;
		g_stackDrops = 0;
	}

	void Run(const Job& job)
	{
		std::vector<std::wstring> prefixes = job.prefixes;
		if (prefixes.empty())
		{
			prefixes.assign(std::begin(kDefaultPrefixes), std::end(kDefaultPrefixes));
		}

		g_table = static_cast<Slot*>(VirtualAlloc(nullptr, kTableSize * sizeof(Slot), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
		g_stacks = static_cast<StackSlot*>(VirtualAlloc(nullptr, kStackTableSize * sizeof(StackSlot), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
		if (g_table == nullptr || g_stacks == nullptr)
		{
			Log(L"profiler: could not allocate tables");
			return;
		}
		ResetState();
		LoadModules();

		timeBeginPeriod(1);
		const int oldPriority = GetThreadPriority(GetCurrentThread());
		SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);

		LARGE_INTEGER frequency;
		QueryPerformanceFrequency(&frequency);
		const double ticksToMs = 1000.0 / static_cast<double>(frequency.QuadPart);
		LARGE_INTEGER begin;
		QueryPerformanceCounter(&begin);
		const double durationMs = job.seconds * 1000.0;
		double busyMs = 0.0;
		uint64_t cycles = 0;
		double nextRefreshMs = 0.0;
		double elapsedMs = 0.0;

		Log(L"profiler: sampling for %d s (%zu modules in table)", job.seconds, g_modules.size() - 1);
		while (elapsedMs < durationMs)
		{
			if (elapsedMs >= nextRefreshMs)
			{
				RefreshTargets(prefixes);
				nextRefreshMs = elapsedMs + kRefreshMs;
			}

			LARGE_INTEGER cycleStart;
			QueryPerformanceCounter(&cycleStart);
			for (size_t i = 0; i < g_targetCount; ++i)
			{
				HANDLE handle = g_targets[i].handle;
				if (SuspendThread(handle) == static_cast<DWORD>(-1))
				{
					continue;
				}
				g_context.ContextFlags = CONTEXT_FULL;
				int depth = 0;
				if (GetThreadContext(handle, &g_context))
				{
					depth = WalkStack(g_context, g_sample);
				}
				else
				{
					++g_contextFailures;
				}
				ResumeThread(handle);
				if (depth > 0)
				{
					g_sample.depth = depth;
					Aggregate(g_sample, g_targets[i].group);
				}
			}
			++cycles;

			LARGE_INTEGER cycleEnd;
			QueryPerformanceCounter(&cycleEnd);
			busyMs += static_cast<double>(cycleEnd.QuadPart - cycleStart.QuadPart) * ticksToMs;
			Sleep(1);
			LARGE_INTEGER now;
			QueryPerformanceCounter(&now);
			elapsedMs = static_cast<double>(now.QuadPart - begin.QuadPart) * ticksToMs;
		}

		SetThreadPriority(GetCurrentThread(), oldPriority);
		timeEndPeriod(1);
		for (size_t i = 0; i < g_targetCount; ++i)
		{
			CloseHandle(g_targets[i].handle);
		}
		g_targetCount = 0;

		Log(L"profiler: %llu cycles in %.0f ms (%.2f ms/cycle), %llu samples, sampler busy %.1f%% of one core, context failures %llu, drops %llu/%llu",
			static_cast<unsigned long long>(cycles), elapsedMs, cycles != 0 ? elapsedMs / static_cast<double>(cycles) : 0.0,
			static_cast<unsigned long long>(g_totalSamples), elapsedMs > 0.0 ? busyMs / elapsedMs * 100.0 : 0.0,
			static_cast<unsigned long long>(g_contextFailures), static_cast<unsigned long long>(g_tableDrops), static_cast<unsigned long long>(g_stackDrops));
		for (size_t i = 0; i < g_groupNames.size(); ++i)
		{
			Log(L"profiler: group '%ls': %llu samples", g_groupNames[i].c_str(), static_cast<unsigned long long>(g_groupSamples[i]));
		}

		int index = g_nextIndex;
		while (FileExists(SiblingPath(job.self, (L"HSPhysOpt_profile_" + std::to_wstring(index) + L".csv").c_str())))
		{
			++index;
		}
		g_nextIndex = index + 1;
		const std::wstring profilePath = SiblingPath(job.self, (L"HSPhysOpt_profile_" + std::to_wstring(index) + L".csv").c_str());
		const std::wstring stacksPath = SiblingPath(job.self, (L"HSPhysOpt_profile_" + std::to_wstring(index) + L"_stacks.csv").c_str());
		const bool profileOk = WriteProfile(profilePath);
		const bool stacksOk = WriteStacks(stacksPath);
		Log(L"profiler: wrote %ls (%ls) and %ls (%ls)", profilePath.c_str(), profileOk ? L"ok" : L"FAILED", stacksPath.c_str(), stacksOk ? L"ok" : L"FAILED");

		VirtualFree(g_table, 0, MEM_RELEASE);
		VirtualFree(g_stacks, 0, MEM_RELEASE);
		g_table = nullptr;
		g_stacks = nullptr;
	}

	DWORD WINAPI ProfilerThread(LPVOID parameter)
	{
		Job* job = static_cast<Job*>(parameter);
		Run(*job);
		delete job;
		g_running.store(false);
		return 0;
	}
}

bool Profiler_Start(HMODULE self, int seconds, const std::vector<std::wstring>& prefixesIn)
{
	std::vector<std::wstring> prefixes;
	g_rawLeaf = false;
	for (const std::wstring& prefix : prefixesIn)
	{
		if (prefix == L"raw")
		{
			g_rawLeaf = true;
		}
		else
		{
			prefixes.push_back(prefix);
		}
	}
	bool expected = false;
	if (!g_running.compare_exchange_strong(expected, true))
	{
		Log(L"profiler: already running, ignoring start");
		return false;
	}
	Job* job = new Job();
	job->self = self;
	job->seconds = seconds > 0 ? seconds : 5;
	job->prefixes = prefixes;
	HANDLE thread = CreateThread(nullptr, 0, ProfilerThread, job, 0, nullptr);
	if (thread == nullptr)
	{
		Log(L"profiler: CreateThread failed (error %lu)", GetLastError());
		delete job;
		g_running.store(false);
		return false;
	}
	CloseHandle(thread);
	return true;
}

bool Profiler_Running()
{
	return g_running.load();
}
