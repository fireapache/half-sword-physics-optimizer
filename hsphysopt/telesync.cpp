#include "telesync.h"

#include "gamethread.h"
#include "log.h"
#include "reflect.h"
#include "ufunchook.h"

#include <stdint.h>
#include <utility>

namespace
{
	struct Hooked
	{
		const wchar_t* className;
		const wchar_t* funcName;
		bool actor;
		UFuncNative original = nullptr;
	};

	// Blueprint nodes that write a world transform (a physics teleport when the target simulates).
	Hooked g_hooked[] = {
		{ L"SceneComponent", L"K2_SetWorldLocation", false }, { L"SceneComponent", L"K2_SetWorldRotation", false },
		{ L"SceneComponent", L"K2_SetWorldTransform", false }, { L"SceneComponent", L"K2_SetWorldLocationAndRotation", false },
		{ L"SceneComponent", L"K2_AddWorldOffset", false }, { L"SceneComponent", L"K2_AddWorldRotation", false },
		{ L"SceneComponent", L"K2_AddWorldTransform", false }, { L"SceneComponent", L"K2_AddLocalOffset", false },
		{ L"SceneComponent", L"K2_AddLocalRotation", false }, { L"SceneComponent", L"K2_AddLocalTransform", false },
		{ L"SceneComponent", L"K2_SetRelativeLocation", false }, { L"SceneComponent", L"K2_SetRelativeRotation", false },
		{ L"SceneComponent", L"K2_SetRelativeTransform", false }, { L"SceneComponent", L"K2_SetRelativeLocationAndRotation", false },
		{ L"Actor", L"K2_SetActorLocation", true }, { L"Actor", L"K2_SetActorRotation", true },
		{ L"Actor", L"K2_SetActorLocationAndRotation", true }, { L"Actor", L"K2_SetActorTransform", true },
		{ L"Actor", L"K2_TeleportTo", true }, { L"Actor", L"K2_AddActorWorldOffset", true },
		{ L"Actor", L"K2_AddActorWorldRotation", true }, { L"Actor", L"K2_AddActorWorldTransform", true },
		{ L"Actor", L"K2_AddActorLocalOffset", true }, { L"Actor", L"K2_AddActorLocalRotation", true },
		{ L"Actor", L"K2_AddActorLocalTransform", true },
	};
	const int kHookedCount = static_cast<int>(sizeof(g_hooked) / sizeof(g_hooked[0]));

	struct alignas(16) Parms
	{
		uint8_t bytes[64] = {};
	};

	int* g_blockMode = nullptr;
	bool g_enabled = false;
	bool g_installed = false;
	UObject* g_isSimulating = nullptr;
	int g_simulatingValue = -1;
	int g_rootComponent = -1;
	uint32_t g_frame = 0;
	uint32_t g_lastWriteFrame = 0;
	bool g_holding = false;   // the global is 0 because of us
	int g_restoreMode = 2;
	uint32_t g_syncedFrames = 0;
	uint32_t g_reportFrame = 0;
	uint32_t g_installAttemptFrame = 0;

	bool Simulates(UObject* context, bool actor)
	{
		UObject* component = context;
		if (actor && (!Reflect_ReadPointer(context, static_cast<uint32_t>(g_rootComponent), &component) || component == nullptr))
		{
			return false;
		}
		Parms parms;
		return Reflect_Call(component, g_isSimulating, parms.bytes) && parms.bytes[g_simulatingValue] != 0;
	}

	// Game thread, inside the Blueprint VM, right after the engine wrote the transform.
	void OnTransformWrite(const Hooked& hooked, UObject* context)
	{
		if (!g_enabled || context == nullptr || !Simulates(context, hooked.actor))
		{
			return;
		}
		g_lastWriteFrame = g_frame;
		if (!g_holding && *g_blockMode != 0)
		{
			g_restoreMode = *g_blockMode;
			*g_blockMode = 0;
			g_holding = true;
		}
	}

	template <int N>
	void Thunk(UObject* context, void* stack, void* result)
	{
		g_hooked[N].original(context, stack, result);
		OnTransformWrite(g_hooked[N], context);
	}

	template <int... I>
	const UFuncNative* ThunkTable(std::integer_sequence<int, I...>)
	{
		static const UFuncNative table[] = { &Thunk<I>... };
		return table;
	}

	bool Install()
	{
		if (!Reflect_Ensure())
		{
			return false;
		}
		UObject* actorClass = Reflect_FindClass(L"Actor");
		g_isSimulating = Reflect_FindFunction(L"SceneComponent", L"IsSimulatingPhysics");
		if (actorClass == nullptr || g_isSimulating == nullptr)
		{
			return false; // engine classes not registered yet
		}
		g_simulatingValue = Reflect_ParamOffset(g_isSimulating, L"ReturnValue");
		g_rootComponent = Reflect_FindPropertyOffset(actorClass, L"RootComponent");
		if (g_simulatingValue < 0 || g_rootComponent < 0)
		{
			Log(L"telesync: offsets not found (IsSimulatingPhysics return %d, RootComponent %d), disabled", g_simulatingValue, g_rootComponent);
			g_enabled = false;
			return true;
		}
		const UFuncNative* thunks = ThunkTable(std::make_integer_sequence<int, 32>());
		int hooked = 0;
		for (int i = 0; i < kHookedCount; ++i)
		{
			UObject* function = Reflect_FindFunction(g_hooked[i].className, g_hooked[i].funcName);
			hooked += UFuncHook_Swap(function, thunks[i], &g_hooked[i].original) ? 1 : 0;
		}
		Log(L"telesync: %d of %d transform functions hooked; block mode global %p (now %d)", hooked, kHookedCount, static_cast<void*>(g_blockMode), *g_blockMode);
		return true;
	}

	// Game thread, after every engine tick.
	void OnFrame()
	{
		++g_frame;
		if (!g_installed)
		{
			// The reflection scan is not free: try once the engine has ticked a while, then every ~2 s.
			if (g_frame - g_installAttemptFrame < 120)
			{
				return;
			}
			g_installAttemptFrame = g_frame;
			g_installed = Install();
			return;
		}
		if (g_holding)
		{
			++g_syncedFrames;
			// Keep waiting for one more frame after the last write: its result is then on the game thread too.
			if (g_frame - g_lastWriteFrame > 1)
			{
				if (*g_blockMode == 0)
				{
					*g_blockMode = g_restoreMode;
				}
				g_holding = false;
			}
		}
		if (g_frame - g_reportFrame >= 1800)
		{
			if (g_syncedFrames > 0)
			{
				Log(L"telesync: %u of the last %u frames waited for physics (transform writes on simulating bodies)", g_syncedFrames, g_frame - g_reportFrame);
			}
			g_syncedFrames = 0;
			g_reportFrame = g_frame;
		}
	}
}

void TeleSync_Setup(int* blockModeGlobal, bool enabled)
{
	g_blockMode = blockModeGlobal;
	g_enabled = enabled && blockModeGlobal != nullptr;
	if (!g_enabled)
	{
		Log(L"telesync: off (%ls)", blockModeGlobal == nullptr ? L"block mode global not found" : L"TeleportSync=0");
		return;
	}
	GameThread_AddFrameCallback(&OnFrame);
}

void TeleSync_Enable(bool enabled)
{
	g_enabled = enabled && g_blockMode != nullptr;
	Log(L"telesync: %ls", g_enabled ? L"on" : L"off");
}
