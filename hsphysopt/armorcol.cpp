#include "armorcol.h"

#include "components.h"
#include "gamethread.h"
#include "log.h"

#include <atomic>
#include <limits.h>
#include <map>
#include <mutex>
#include <unordered_set>
#include <vector>

namespace
{
	const double kPassIntervalMs = 500.0;
	// Objects whose class has to be read per pass (cache misses); the rest of a cold pass waits for the next one.
	const int kClassifyBudget = 30000;
	// Components modified per pass, so enabling it in a crowded scene does not hitch.
	const int kApplyBudget = 300;
	// The pointer cache is revalidated slice by slice: 1/20 of the array per pass (about 10 s per round).
	const int kRevalidateSlices = 20;

	enum SlotState : uint8_t
	{
		kUnseen = 0,
		kNotMatching = 1,
		kProcessed = 2,
	};

	// Per FUObjectItem index: the object pointer last classified. A different pointer means a new object.
	struct Slot
	{
		UObject* object = nullptr;
		uint64_t hash = 0;
		uint8_t state = kUnseen;
	};

	std::mutex g_lock;
	ArmorConfig g_config;
	std::atomic<bool> g_enabled(false);
	std::atomic<bool> g_busy(false);
	std::atomic<long> g_generation(0);
	double g_nextPassMs = 0.0;

	// Game thread only
	std::vector<Slot> g_slots;
	long g_slotsGeneration = -1;
	int32_t g_revalCursor = 0;
	std::unordered_set<const UObject*> g_owners;
	size_t g_totalComponents = 0;
	size_t g_passes = 0;
	double g_totalMs = 0.0;
	double g_maxMs = 0.0;
	int g_samplesLogged = 0;

	bool HasCriteria(const ArmorConfig& config)
	{
		return !config.matchComponent.empty() || !config.matchOwnerClass.empty() || config.matchObjectType >= 0;
	}

	bool ConfigsDiffer(const ArmorConfig& a, const ArmorConfig& b)
	{
		return a.matchComponent != b.matchComponent || a.matchOwnerClass != b.matchOwnerClass || a.matchObjectType != b.matchObjectType
			|| a.ignoreChannels != b.ignoreChannels;
	}

	std::wstring Join(const std::vector<std::wstring>& parts)
	{
		std::wstring text;
		for (const std::wstring& part : parts)
		{
			text += (text.empty() ? L"" : L",") + part;
		}
		return text.empty() ? std::wstring(L"-") : text;
	}

	std::wstring JoinInts(const std::vector<int>& values)
	{
		std::wstring text;
		for (const int value : values)
		{
			text += (text.empty() ? L"" : L",") + std::to_wstring(value);
		}
		return text.empty() ? std::wstring(L"-") : text;
	}

	bool ContainsAny(const std::wstring& haystack, const std::vector<std::wstring>& needles)
	{
		const std::wstring lower = Comp_Lower(haystack);
		for (const std::wstring& needle : needles)
		{
			if (lower.find(needle) != std::wstring::npos)
			{
				return true;
			}
		}
		return false;
	}

	bool MatchesConfig(const ArmorConfig& config, const CompInfo& info)
	{
		if (!config.matchOwnerClass.empty() && !ContainsAny(info.ownerClass, config.matchOwnerClass))
		{
			return false;
		}
		if (!config.matchComponent.empty()
			&& !(ContainsAny(info.name, config.matchComponent) || ContainsAny(info.className, config.matchComponent)
				|| ContainsAny(info.mesh, config.matchComponent) || ContainsAny(info.chain, config.matchComponent)))
		{
			return false;
		}
		return config.matchObjectType < 0 || Comp_ObjectType(info.component) == config.matchObjectType;
	}

	uint64_t HashText(const std::wstring& text)
	{
		uint64_t hash = 1469598103934665603ull;
		for (const wchar_t c : text)
		{
			hash = (hash ^ static_cast<uint64_t>(c)) * 1099511628211ull;
		}
		return hash;
	}

	struct OwnerAgg
	{
		std::wstring name;
		std::wstring className;
		int components = 0;
	};

	struct Pass
	{
		ArmorConfig config;
		int32_t revalFirst = 0;
		int32_t revalLast = 0;
		int classifyBudget = kClassifyBudget;
		int applyBudget = kApplyBudget;
		bool failed = false;
		size_t changedComponents = 0;
		std::map<const UObject*, OwnerAgg> owners;
	};

	// Sets every configured channel to ignore; returns the number of channels that actually changed, -1 on a fault.
	int Apply(Pass& pass, const CompInfo& info)
	{
		int changed = 0;
		for (const int channel : pass.config.ignoreChannels)
		{
			const int before = Comp_Response(info.component, channel);
			if (before == 0)
			{
				continue;
			}
			if (!Comp_SetResponse(info.component, channel, 0))
			{
				return -1;
			}
			++changed;
			if (g_samplesLogged < 4)
			{
				++g_samplesLogged;
				Log(L"armorcol: sample comp=%ls(%ls) channel %d response %d -> %d (read back)", info.name.c_str(), info.className.c_str(), channel,
					before, Comp_Response(info.component, channel));
			}
		}
		return changed;
	}

	bool Visit(void* context, int32_t index, UObject* object)
	{
		Pass& pass = *static_cast<Pass*>(context);
		if (static_cast<size_t>(index) >= g_slots.size())
		{
			g_slots.resize(static_cast<size_t>(index) + 4096);
		}
		Slot& slot = g_slots[static_cast<size_t>(index)];
		const bool revalidate = index >= pass.revalFirst && index < pass.revalLast;
		if (slot.object == object && !revalidate && slot.state != kUnseen)
		{
			return true;
		}
		if (pass.classifyBudget <= 0)
		{
			return true;
		}
		--pass.classifyBudget;

		UObject* cls = Reflect_ClassOf(object);
		if (cls == nullptr || !Comp_ClassIsPrimitive(cls))
		{
			slot.object = object;
			slot.hash = 0;
			slot.state = kNotMatching;
			return true;
		}
		CompInfo info;
		if (!Comp_Describe(object, info))
		{
			return true;
		}
		const uint64_t hash = HashText(info.name + L"|" + info.ownerName);
		if (slot.object == object && slot.state == kProcessed && slot.hash == hash)
		{
			return true;
		}
		if (info.templateObject || !MatchesConfig(pass.config, info))
		{
			slot.object = object;
			slot.hash = hash;
			slot.state = kNotMatching;
			return true;
		}
		if (pass.applyBudget <= 0)
		{
			return true;
		}
		--pass.applyBudget;

		const int changed = Apply(pass, info);
		if (changed < 0)
		{
			pass.failed = true;
			return false;
		}
		slot.object = object;
		slot.hash = hash;
		slot.state = kProcessed;
		++g_totalComponents;
		if (changed > 0)
		{
			++pass.changedComponents;
			OwnerAgg& agg = pass.owners[info.owner];
			agg.name = info.ownerName;
			agg.className = info.ownerClass;
			++agg.components;
			g_owners.insert(info.owner);
		}
		return true;
	}

	void RunPass(bool force)
	{
		if (!Comp_Ensure())
		{
			g_enabled = false;
			Log(L"armorcol: reflection unavailable, disabled");
			return;
		}
		Pass pass;
		{
			std::lock_guard<std::mutex> lock(g_lock);
			pass.config = g_config;
		}
		if (!HasCriteria(pass.config) || pass.config.ignoreChannels.empty())
		{
			Log(L"armorcol: nothing to do (needs MatchComponent, MatchOwnerClass or MatchObjectType, and IgnoreChannels)");
			g_enabled = false;
			return;
		}

		const double start = Log_ElapsedMs();
		const int32_t count = Reflect_ObjectCount();
		const long generation = g_generation;
		if (force || generation != g_slotsGeneration)
		{
			g_slots.assign(static_cast<size_t>(count), Slot());
			g_slotsGeneration = generation;
		}
		else if (g_slots.size() < static_cast<size_t>(count))
		{
			g_slots.resize(static_cast<size_t>(count));
		}
		if (force)
		{
			pass.classifyBudget = INT_MAX;
			pass.applyBudget = INT_MAX;
		}
		else
		{
			const int32_t slice = count / kRevalidateSlices > 1000 ? count / kRevalidateSlices : 1000;
			pass.revalFirst = g_revalCursor;
			pass.revalLast = pass.revalFirst + slice;
			g_revalCursor = pass.revalLast >= count ? 0 : pass.revalLast;
		}

		const bool ok = Reflect_ForEachRange(0, -1, Visit, &pass);
		const double elapsed = Log_ElapsedMs() - start;
		++g_passes;
		g_totalMs += elapsed;
		g_maxMs = elapsed > g_maxMs ? elapsed : g_maxMs;

		for (const auto& entry : pass.owners)
		{
			Log(L"armorcol: owner=%ls(%ls) %d components changed", entry.second.name.c_str(), entry.second.className.c_str(), entry.second.components);
		}
		if (pass.changedComponents > 0 || force)
		{
			Log(L"armorcol: %zu components changed this pass (%zu owners), running total %zu components / %zu owners, pass %.2f ms%ls",
				pass.changedComponents, pass.owners.size(), g_totalComponents, g_owners.size(), elapsed, force ? L" (forced full pass)" : L"");
		}
		if (pass.applyBudget <= 0 && !force)
		{
			Log(L"armorcol: per-pass limit of %d components reached, the rest follows next pass", kApplyBudget);
		}
		if (pass.failed || !ok)
		{
			g_enabled = false;
			Log(L"armorcol: DISABLED after an engine fault");
		}
	}

	void PostPass(bool force)
	{
		const bool posted = Reflect_RunOnGameThread(
			L"armorcol", [force]() {
				RunPass(force);
				g_busy = false;
			},
			force ? 120000 : 5000);
		if (!posted && !GameThread_Ticking())
		{
			g_busy = false;
		}
	}

	void LogStatus()
	{
		Log(L"armorcol: %ls, %zu passes (avg %.2f ms, max %.2f ms), %zu components / %zu owners changed", g_enabled ? L"on" : L"off", g_passes,
			g_passes > 0 ? g_totalMs / static_cast<double>(g_passes) : 0.0, g_maxMs, g_totalComponents, g_owners.size());
	}
}

void ArmorCol_Configure(const ArmorConfig& config)
{
	{
		std::lock_guard<std::mutex> lock(g_lock);
		if (ConfigsDiffer(g_config, config))
		{
			++g_generation;
		}
		g_config = config;
	}
	Log(L"armorcol: enabled=%d matchComponent=[%ls] matchOwnerClass=[%ls] matchObjectType=%d ignoreChannels=[%ls]", config.enabled ? 1 : 0,
		Join(config.matchComponent).c_str(), Join(config.matchOwnerClass).c_str(), config.matchObjectType, JoinInts(config.ignoreChannels).c_str());
	if (config.enabled && (!HasCriteria(config) || config.ignoreChannels.empty()))
	{
		Log(L"armorcol: refusing to run without a match rule and IgnoreChannels (it would touch every component)");
		g_enabled = false;
		return;
	}
	g_enabled = config.enabled;
}

void ArmorCol_Tick(double nowMs)
{
	if (!g_enabled || nowMs < g_nextPassMs || !GameThread_Ticking())
	{
		return;
	}
	g_nextPassMs = nowMs + kPassIntervalMs;
	if (g_busy.exchange(true))
	{
		return;
	}
	PostPass(false);
}

void ArmorCol_Command(const std::wstring& args)
{
	const std::wstring action = Comp_Lower(args);
	if (action == L"apply")
	{
		if (g_busy.exchange(true))
		{
			Log(L"armorcol: a pass is still running, try again");
			return;
		}
		PostPass(true);
	}
	else if (action == L"off")
	{
		g_enabled = false;
		Log(L"armorcol: off (changes made so far stay)");
	}
	else if (action == L"on")
	{
		std::lock_guard<std::mutex> lock(g_lock);
		if (!HasCriteria(g_config) || g_config.ignoreChannels.empty())
		{
			Log(L"armorcol: not configured (needs a match rule and IgnoreChannels in the ini)");
			return;
		}
		g_enabled = true;
		Log(L"armorcol: on");
	}
	else if (action == L"status")
	{
		Reflect_RunOnGameThread(L"armorcol status", []() { LogStatus(); });
	}
	else
	{
		Log(L"command: usage: armorcol apply | off | on | status");
	}
}
