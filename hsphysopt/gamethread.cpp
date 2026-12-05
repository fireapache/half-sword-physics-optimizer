#include "gamethread.h"

#include "log.h"

#include "third_party/minhook/include/MinHook.h"

#include <memory>
#include <mutex>
#include <vector>

namespace
{
	typedef void (*TickFn)(void* self, float deltaSeconds, bool idleMode);

	struct Job
	{
		std::function<void()> fn;
		HANDLE done = nullptr;
	};

	TickFn g_original = nullptr;
	void (*volatile g_frameCallbacks[4])() = {};
	bool g_active = false;
	volatile LONG g_ticks = 0;
	std::mutex g_mutex;
	std::vector<std::shared_ptr<Job>> g_queue;

	void Drain()
	{
		std::vector<std::shared_ptr<Job>> jobs;
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			jobs.swap(g_queue);
		}
		for (const std::shared_ptr<Job>& job : jobs)
		{
			job->fn();
			SetEvent(job->done);
		}
	}

	// Typed so the compiler preserves the float (xmm1) and bool (r8b) arguments across Drain().
	void TickDetour(void* self, float deltaSeconds, bool idleMode)
	{
		InterlockedIncrement(&g_ticks);
		Drain();
		g_original(self, deltaSeconds, idleMode);
		for (int i = 0; i < 4; ++i)
		{
			void (*callback)() = g_frameCallbacks[i];
			if (callback != nullptr)
			{
				callback();
			}
		}
	}
}

bool GameThread_Install(const ImageView& image)
{
	const uint32_t rva = Pe_FindFunctionByString(image, L"UGameEngine::Tick.ViewportClosed");
	if (rva == 0)
	{
		Log(L"gamethread: UGameEngine::Tick not found, CVar sets stay on the worker thread");
		return false;
	}
	MH_STATUS status = MH_Initialize();
	if (status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED)
	{
		Log(L"gamethread: MH_Initialize failed (%hs)", MH_StatusToString(status));
		return false;
	}
	void* target = const_cast<uint8_t*>(image.base) + rva;
	status = MH_CreateHook(target, reinterpret_cast<void*>(&TickDetour), reinterpret_cast<void**>(&g_original));
	if (status == MH_OK)
	{
		status = MH_EnableHook(target);
	}
	if (status != MH_OK)
	{
		Log(L"gamethread: hooking UGameEngine::Tick at rva 0x%x failed (%hs)", rva, MH_StatusToString(status));
		return false;
	}
	g_active = true;
	Log(L"gamethread: hooked UGameEngine::Tick at rva 0x%x", rva);
	return true;
}

void GameThread_AddFrameCallback(void (*fn)())
{
	GameThread_RemoveFrameCallback(fn);
	for (int i = 0; i < 4; ++i)
	{
		if (g_frameCallbacks[i] == nullptr)
		{
			g_frameCallbacks[i] = fn;
			return;
		}
	}
}

void GameThread_RemoveFrameCallback(void (*fn)())
{
	for (int i = 0; i < 4; ++i)
	{
		if (g_frameCallbacks[i] == fn)
		{
			g_frameCallbacks[i] = nullptr;
		}
	}
}

bool GameThread_Active()
{
	return g_active;
}

bool GameThread_Ticking()
{
	return g_ticks > 0;
}

bool GameThread_Run(const std::function<void()>& fn, DWORD timeoutMs)
{
	if (!g_active)
	{
		return false;
	}
	std::shared_ptr<Job> job = std::make_shared<Job>();
	job->fn = fn;
	job->done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		g_queue.push_back(job);
	}
	const bool ok = WaitForSingleObject(job->done, timeoutMs) == WAIT_OBJECT_0;
	if (ok)
	{
		CloseHandle(job->done);
	}
	// on timeout the job stays queued (it still owns its event) and runs at a later tick
	return ok;
}
