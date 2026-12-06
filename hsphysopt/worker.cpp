#include "worker.h"

#include "armorcol.h"
#include "cmdline.h"
#include "patches.h"
#include "gamethread.h"

#include <functional>

#include <math.h>

#include "bench.h"
#include "commands.h"
#include "config.h"
#include "console.h"
#include "frametime.h"
#include "log.h"
#include "pe_scan.h"
#include "reflect.h"
#include "telesync.h"
#include "version.h"

#include <vector>

namespace
{
	const DWORD kWaitTimeoutMs = 60000;

	struct Anchor
	{
		const wchar_t* name;
		CVarType expectedType;
	};

	const Anchor kAnchors[] = {
		{ L"p.Chaos.Solver.IslandGroups.MaxWorkers", CVarType::Int },
		{ L"p.Chaos.Solver.Iterations.Position", CVarType::Int },
		{ L"t.MaxFPS", CVarType::Float },
		{ L"r.VSync", CVarType::Int },
	};

	struct Entry
	{
		std::wstring name;
		std::wstring value;
		void* variable = nullptr;
		std::wstring applied;
	};

	struct Session
	{
		void* const* slot = nullptr;
		const Anchor* anchor = nullptr;
		void* anchorVariable = nullptr;
		std::vector<Entry> entries;
	};

	bool FindSingleton(const ImageView& image, SingletonInfo& info, const Anchor*& anchor)
	{
		for (const Anchor& candidate : kAnchors)
		{
			const double start = Log_ElapsedMs();
			const bool found = Pe_FindSingleton(image, candidate.name, info);
			Log(L"signature scan '%ls': %ls (string rva 0x%x, refs tried %d, %.1f ms)", candidate.name,
				found ? L"found" : L"no match", info.stringRva, info.refsTried, Log_ElapsedMs() - start);
			if (found)
			{
				anchor = &candidate;
				return true;
			}
		}
		return false;
	}

	// Looks the variable up; returns false only if the engine call faulted.
	bool TryFind(Session& session, const wchar_t* name, void** variable)
	{
		void* manager = *session.slot;
		if (manager == nullptr)
		{
			*variable = nullptr;
			return true;
		}
		return Console_Find(manager, name, variable);
	}

	bool CheckAnchor(Session& session, bool& ready)
	{
		ready = false;
		if (session.anchorVariable == nullptr)
		{
			if (!TryFind(session, session.anchor->name, &session.anchorVariable))
			{
				Log(L"ERROR: exception in FindConsoleVariable (vtable slot 0xb8 is wrong)");
				return false;
			}
			if (session.anchorVariable == nullptr)
			{
				return true;
			}
			bool typeOk = false;
			if (!Console_HasType(session.anchorVariable, session.anchor->expectedType, &typeOk) || !typeOk)
			{
				Log(L"ERROR: sanity check failed: '%ls' is not of the expected type, vtable layout differs", session.anchor->name);
				return false;
			}
			Log(L"sanity check ok: '%ls' found, type %ls", session.anchor->name, Console_TypeName(session.anchor->expectedType));
		}
		ready = true;
		return true;
	}

	// Polls until the manager exists and all configured CVars are registered, or the timeout passes.
	bool WaitForConsole(Session& session)
	{
		const double start = Log_ElapsedMs();
		bool managerLogged = false;
		for (;;)
		{
			bool ready = false;
			if (*session.slot != nullptr)
			{
				if (!managerLogged)
				{
					managerLogged = true;
					Log(L"console manager pointer set: %p (+%.1f ms)", *session.slot, Log_ElapsedMs() - start);
				}
				if (!CheckAnchor(session, ready))
				{
					return false;
				}
			}

			bool allFound = ready;
			for (Entry& entry : session.entries)
			{
				if (entry.variable != nullptr || !ready)
				{
					continue;
				}
				if (!TryFind(session, entry.name.c_str(), &entry.variable))
				{
					Log(L"ERROR: exception while looking up '%ls'", entry.name.c_str());
					return false;
				}
				allFound = allFound && entry.variable != nullptr;
			}
			for (const Entry& entry : session.entries)
			{
				allFound = allFound && entry.variable != nullptr;
			}
			if (allFound)
			{
				Log(L"console ready after %.1f ms", Log_ElapsedMs() - start);
				return true;
			}
			if (Log_ElapsedMs() - start > kWaitTimeoutMs)
			{
				break;
			}
			Sleep(1);
		}

		if (session.anchorVariable == nullptr)
		{
			Log(L"ERROR: timed out waiting for console manager / '%ls'", session.anchor->name);
			return false;
		}
		for (const Entry& entry : session.entries)
		{
			if (entry.variable == nullptr)
			{
				Log(L"WARNING: CVar never registered within %lu ms: %ls", kWaitTimeoutMs, entry.name.c_str());
			}
		}
		return true;
	}

	bool ReadFormatted(void* variable, std::wstring& text, const wchar_t*& typeName)
	{
		CVarValue value;
		if (!Console_Read(variable, &value))
		{
			return false;
		}
		wchar_t buffer[300];
		Console_Format(value, buffer, _countof(buffer));
		text = buffer;
		typeName = Console_TypeName(value.type);
		return true;
	}

	bool ValueMatches(const std::wstring& actual, const std::wstring& requested)
	{
		wchar_t* endA = nullptr;
		wchar_t* endR = nullptr;
		const double a = wcstod(actual.c_str(), &endA);
		const double r = wcstod(requested.c_str(), &endR);
		if (endA != actual.c_str() && endR != requested.c_str() && *endR == L'\0')
		{
			return fabs(a - r) <= 1e-4 * (fabs(r) + 1.0);
		}
		return _wcsicmp(actual.c_str(), requested.c_str()) == 0;
	}

	// Sets at Code priority; if the value does not stick (the game set it at Console priority, e.g. t.MaxFPS
	// from the frame-rate option) retries at Console priority. Returns false on an engine exception.
	bool SetWithFallback(void* variable, const std::wstring& value, std::wstring& after, const wchar_t*& typeName, bool& usedConsole)
	{
		usedConsole = false;
		if (!Console_Set(variable, value.c_str()) || !ReadFormatted(variable, after, typeName))
		{
			return false;
		}
		if (!ValueMatches(after, value))
		{
			usedConsole = true;
			if (!Console_Set(variable, value.c_str(), kConsoleSetByConsole) || !ReadFormatted(variable, after, typeName))
			{
				return false;
			}
		}
		return true;
	}

	bool ApplyAll(Session& session)
	{
		for (Entry& entry : session.entries)
		{
			if (entry.variable == nullptr)
			{
				continue;
			}
			std::wstring before;
			std::wstring after;
			const wchar_t* typeName = L"";
			bool usedConsole = false;
			if (!ReadFormatted(entry.variable, before, typeName) || !SetWithFallback(entry.variable, entry.value, after, typeName, usedConsole))
			{
				Log(L"ERROR: exception while applying '%ls', stopping", entry.name.c_str());
				return false;
			}
			entry.applied = after;
			Log(L"%ls: %ls -> %ls (requested %ls, %ls%ls)", entry.name.c_str(), before.c_str(), after.c_str(), entry.value.c_str(), typeName,
				usedConsole ? L", console priority" : L"");
		}
		return true;
	}

	bool Reapply(Session& session)
	{
		Log(L"re-applying configured CVars");
		for (Entry& entry : session.entries)
		{
			if (entry.variable == nullptr)
			{
				continue;
			}
			std::wstring current;
			const wchar_t* typeName = L"";
			if (!ReadFormatted(entry.variable, current, typeName))
			{
				Log(L"ERROR: exception while reading '%ls', stopping", entry.name.c_str());
				return false;
			}
			if (current != entry.applied)
			{
				Log(L"DRIFT %ls: expected %ls, now %ls", entry.name.c_str(), entry.applied.c_str(), current.c_str());
			}
		}
		return ApplyAll(session);
	}

	bool Dump(Session& session, const ImageView& image, const Config& config)
	{
		const double start = Log_ElapsedMs();
		NameSet names;
		Pe_CollectCVarNames(image, config.dumpPrefixes, names);
		Log(L"dump: %zu candidate names in .rdata (%.1f ms)", names.size(), Log_ElapsedMs() - start);

		size_t live = 0;
		for (const std::wstring& name : names)
		{
			void* variable = nullptr;
			if (!TryFind(session, name.c_str(), &variable))
			{
				Log(L"ERROR: exception during dump lookup of '%ls', stopping", name.c_str());
				return false;
			}
			if (variable == nullptr)
			{
				continue;
			}
			std::wstring text;
			const wchar_t* typeName = L"";
			if (!ReadFormatted(variable, text, typeName))
			{
				Log(L"ERROR: exception reading '%ls', stopping", name.c_str());
				return false;
			}
			++live;
			Log(L"CVAR %ls = %ls (%ls)", name.c_str(), text.c_str(), typeName);
		}
		Log(L"dump done: %zu live CVars (%.1f ms)", live, Log_ElapsedMs() - start);
		return true;
	}

	struct Context
	{
		bool gtApplied = false;
		HMODULE self = nullptr;
		ImageView image;
		Config config;
		Session session;
		bool consoleOk = false;
		bool dumpDone = false;
		double dumpAtMs = 0.0;
		FILETIME iniStamp = {};
		double nextIniMs = 0.0;
		double nextCommandMs = 0.0;
	};

	bool SameStamp(const FILETIME& a, const FILETIME& b)
	{
		return a.dwLowDateTime == b.dwLowDateTime && a.dwHighDateTime == b.dwHighDateTime;
	}

	// CVar refs (the globals engine code reads) are only written when Set runs on the game thread, so all
	// console work goes through the UGameEngine::Tick hook once the engine ticks; before that it runs here.
	void OnGameThread(const wchar_t* what, const std::function<void()>& fn)
	{
		if (GameThread_Ticking())
		{
			if (!GameThread_Run(fn, 5000))
			{
				Log(L"gamethread: '%ls' timed out (still queued for a later tick)", what);
			}
			return;
		}
		fn();
	}

	void RunApply(Context& context)
	{
		if (!context.consoleOk)
		{
			Log(L"console unavailable, cannot apply");
			return;
		}
		if (!ApplyAll(context.session))
		{
			context.consoleOk = false;
		}
	}

	void RunDump(Context& context)
	{
		if (!context.consoleOk)
		{
			Log(L"console unavailable, cannot dump");
			return;
		}
		if (!Dump(context.session, context.image, context.config))
		{
			context.consoleOk = false;
		}
	}

	void RunSet(Context& context, const std::wstring& name, const std::wstring& value)
	{
		if (!context.consoleOk)
		{
			Log(L"console unavailable, cannot set '%ls'", name.c_str());
			return;
		}
		void* variable = nullptr;
		if (!TryFind(context.session, name.c_str(), &variable))
		{
			Log(L"ERROR: exception while looking up '%ls'", name.c_str());
			context.consoleOk = false;
			return;
		}
		if (variable == nullptr)
		{
			Log(L"set: CVar not registered: %ls", name.c_str());
			return;
		}
		std::wstring before;
		std::wstring after;
		const wchar_t* typeName = L"";
		bool usedConsole = false;
		if (!ReadFormatted(variable, before, typeName) || !SetWithFallback(variable, value, after, typeName, usedConsole))
		{
			Log(L"ERROR: exception while setting '%ls'", name.c_str());
			context.consoleOk = false;
			return;
		}
		Log(L"%ls: %ls -> %ls (requested %ls, %ls%ls)", name.c_str(), before.c_str(), after.c_str(), value.c_str(), typeName,
			usedConsole ? L", console priority" : L"");
	}

	void ReloadIni(Context& context)
	{
		Config fresh = Config_Load(context.self);
		Log(L"ini changed, reloading: %zu CVars", fresh.cvars.size());
		ArmorCol_Configure(fresh.armor);
		context.session.entries.clear();
		for (const auto& pair : fresh.cvars)
		{
			Entry entry;
			entry.name = pair.first;
			entry.value = pair.second;
			context.session.entries.push_back(entry);
		}
		if (!context.consoleOk)
		{
			for (const Entry& entry : context.session.entries)
			{
				Log(L"  parsed %ls=%ls", entry.name.c_str(), entry.value.c_str());
			}
			Log(L"console unavailable, nothing applied");
			return;
		}
		for (Entry& entry : context.session.entries)
		{
			if (!TryFind(context.session, entry.name.c_str(), &entry.variable))
			{
				Log(L"ERROR: exception while looking up '%ls'", entry.name.c_str());
				context.consoleOk = false;
				return;
			}
			if (entry.variable == nullptr)
			{
				Log(L"WARNING: CVar not registered: %ls", entry.name.c_str());
			}
		}
		OnGameThread(L"reload apply", [&context]() { RunApply(context); });
	}

	void Tick(Context& context)
	{
		const double now = Log_ElapsedMs();

		if (!context.dumpDone && now >= context.dumpAtMs)
		{
			context.dumpDone = true;
			// The dump logs hundreds of lines (~1 s): keep it on the worker thread so the game never hitches.
			RunDump(context);
			if (context.consoleOk && context.config.reapplyAfterDump)
			{
				OnGameThread(L"reapply", [&context]() {
					if (!Reapply(context.session))
					{
						context.consoleOk = false;
					}
				});
			}
		}

		if (!context.gtApplied && context.consoleOk && GameThread_Ticking())
		{
			context.gtApplied = true;
			Log(L"gamethread: engine ticking, re-applying ini CVars on the game thread");
			OnGameThread(L"initial apply", [&context]() { RunApply(context); });
		}

		if (now >= context.nextIniMs)
		{
			context.nextIniMs = now + 500.0;
			FILETIME stamp;
			if (Config_Stamp(context.self, &stamp) && !SameStamp(stamp, context.iniStamp))
			{
				context.iniStamp = stamp;
				ReloadIni(context);
			}
		}

		if (now >= context.nextCommandMs)
		{
			context.nextCommandMs = now + 250.0;
			CommandHandlers handlers;
			handlers.apply = [&context]() { OnGameThread(L"apply", [&context]() { RunApply(context); }); };
			handlers.dump = [&context]() { RunDump(context); };
			handlers.set = [&context](const std::wstring& name, const std::wstring& value) {
				OnGameThread(L"set", [&context, name, value]() { RunSet(context, name, value); });
			};
			Commands_Poll(context.self, handlers);
		}

		ArmorCol_Tick(now);
		Bench_Tick();
		FrameTime_Poll();
	}

	// A fault in one tick is logged and the loop carries on.
	void TickGuarded(Context& context)
	{
		__try
		{
			Tick(context);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			Log(L"ERROR: unhandled exception 0x%08lx in worker tick", GetExceptionCode());
		}
	}

	// Locates the console manager and applies the ini; leaves consoleOk false on any failure.
	void SetUpConsole(Context& context)
	{
		SingletonInfo info;
		Session& session = context.session;
		if (!FindSingleton(context.image, info, session.anchor))
		{
			Log(L"singleton not found");
			return;
		}
		Log(L"singleton: string rva 0x%x, reference rva 0x%x, function rva 0x%x, singleton global rva 0x%x", info.stringRva, info.refRva,
			info.functionRva, info.singletonRva);
		session.slot = reinterpret_cast<void* const*>(context.image.base + info.singletonRva);

		for (const auto& pair : context.config.cvars)
		{
			Entry entry;
			entry.name = pair.first;
			entry.value = pair.second;
			session.entries.push_back(entry);
		}
		context.consoleOk = WaitForConsole(session) && ApplyAll(session);
	}

	void RunSession(HMODULE self)
	{
		Log_Open(self);
		Log(L"HSPhysOpt %hs", HSPHYSOPT_VERSION);
		Context context;
		context.self = self;
		context.config = Config_Load(self);
		const Config& config = context.config;

		HMODULE host = GetModuleHandleW(nullptr);
		if (!Pe_Open(host, context.image))
		{
			Log(L"ERROR: host image headers invalid");
			return;
		}
		const ImageView& image = context.image;
		Log(L"host module base %p, image size 0x%x (%u bytes), %u sections", static_cast<const void*>(image.base), image.size, image.size,
			static_cast<unsigned>(image.sectionCount));
		Log(L"%ls", Cmdline_Status());
		Patches_Apply(context.self, config.asyncInFlightSteps);
		GameThread_Install(image);
		Reflect_Setup(self, image);
		TeleSync_Setup(Patches_BlockModeGlobal(), config.teleportSync && config.asyncInFlightSteps > 0);
		ArmorCol_Configure(config.armor);
		Log(L"enabled=%d dumpDelay=%ds reapply=%d fpsReport=%ds cvars=%zu prefixes=%zu", config.enabled ? 1 : 0, config.dumpDelaySeconds,
			config.reapplyAfterDump ? 1 : 0, config.fpsReportSeconds, config.cvars.size(), config.dumpPrefixes.size());
		if (!config.enabled)
		{
			Log(L"disabled by ini, exiting worker");
			return;
		}

		Config_Stamp(self, &context.iniStamp);
		SetUpConsole(context);

		if (!FrameTime_Init(config.fpsReportSeconds))
		{
			Log(L"continuing without frame timing");
		}

		const double now = Log_ElapsedMs();
		context.dumpAtMs = now + config.dumpDelaySeconds * 1000.0;
		context.nextIniMs = now + 500.0;
		context.nextCommandMs = now;
		Log(L"worker loop running (dump in %d s, ini polled every 500 ms, commands every 250 ms)", config.dumpDelaySeconds);
		for (;;)
		{
			TickGuarded(context);
			Sleep(25);
		}
	}

	// Last-resort guard so a fault in scanning code can never take the game down.
	void RunGuarded(HMODULE self)
	{
		__try
		{
			RunSession(self);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			Log(L"ERROR: unhandled exception 0x%08lx in worker", GetExceptionCode());
		}
	}
}

DWORD WINAPI Worker_Run(LPVOID parameter)
{
	RunGuarded(static_cast<HMODULE>(parameter));
	return 0;
}
