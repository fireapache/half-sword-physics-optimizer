#include "weapmon.h"

#include "gamethread.h"
#include "log.h"
#include "reflect.h"
#include "ufunchook.h"
#include "util.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <utility>
#include <vector>

namespace
{
	struct alignas(16) Parms
	{
		uint8_t bytes[256] = {};
	};

	struct Tracked
	{
		UObject* object = nullptr;
		int32_t index = -1;
		bool weapon = false;
		std::wstring className;
	};

	struct Api
	{
		UObject* weaponClass = nullptr;
		UObject* fighterClass = nullptr;
		UObject* getLocation = nullptr;
		UObject* getRotation = nullptr;
		UObject* getVelocity = nullptr;
		UObject* isSimulating = nullptr;
		int locationValue = -1;
		int rotationValue = -1;
		int velocityValue = -1;
		int simulatingValue = -1;
		int rootComponent = -1;
		int isHeld = -1;
		int stuckInBody = -1;
		int rubberBanded = -1;
		int sheathed = -1;
		int length = -1;
		int weaponR = -1;
		int weaponL = -1;
	};

	Api g_api;
	FILE* g_file = nullptr;
	std::vector<Tracked> g_tracked;
	double g_nextRefreshMs = 0.0;
	uint32_t g_frame = 0;
	double g_startMs = 0.0;

	// Offset of the named property on cls or a super class (same walk as the props command); -1 if absent.
	int FindProp(const UObject* cls, const wchar_t* name)
	{
		int found = -1;
		Reflect_ForEachProperty(cls, [&](const std::wstring& propName, const std::wstring&, int offset) {
			if (propName == name)
			{
				found = offset;
				return false;
			}
			return true;
		});
		return found;
	}

	// --- Blueprint call tracing: native UFunctions that move or reconfigure a body, swapped at UFunction::Func ---
	typedef void (*NativeFn)(UObject* context, void* stack, void* result);

	struct Traced
	{
		const wchar_t* className;
		const wchar_t* funcName;
		UObject* function = nullptr;
		NativeFn original = nullptr;
	};

	Traced g_traced[] = {
		{ L"SceneComponent", L"K2_SetWorldLocation" }, { L"SceneComponent", L"K2_SetWorldRotation" }, { L"SceneComponent", L"K2_SetWorldTransform" },
		{ L"SceneComponent", L"K2_SetWorldLocationAndRotation" }, { L"SceneComponent", L"K2_AddWorldOffset" }, { L"SceneComponent", L"K2_AddWorldRotation" },
		{ L"SceneComponent", L"K2_AddLocalOffset" }, { L"SceneComponent", L"K2_AddLocalRotation" }, { L"SceneComponent", L"K2_SetRelativeLocation" },
		{ L"SceneComponent", L"K2_SetRelativeRotation" }, { L"SceneComponent", L"K2_SetRelativeTransform" }, { L"SceneComponent", L"K2_SetRelativeLocationAndRotation" },
		{ L"SceneComponent", L"K2_AttachToComponent" }, { L"SceneComponent", L"K2_DetachFromComponent" }, { L"SceneComponent", L"K2_AddWorldTransform" },
		{ L"Actor", L"K2_SetActorLocation" }, { L"Actor", L"K2_SetActorRotation" }, { L"Actor", L"K2_SetActorLocationAndRotation" },
		{ L"Actor", L"K2_SetActorTransform" }, { L"Actor", L"K2_TeleportTo" }, { L"Actor", L"K2_AttachToComponent" }, { L"Actor", L"K2_AttachToActor" },
		{ L"Actor", L"K2_DetachFromActor" }, { L"Actor", L"K2_AddActorWorldOffset" }, { L"Actor", L"K2_AddActorWorldRotation" },
		{ L"Actor", L"K2_SetActorRelativeLocation" }, { L"Actor", L"SetActorEnableCollision" }, { L"Actor", L"K2_AddActorWorldTransform" },
		{ L"PrimitiveComponent", L"SetSimulatePhysics" }, { L"PrimitiveComponent", L"SetPhysicsLinearVelocity" },
		{ L"PrimitiveComponent", L"SetPhysicsAngularVelocityInDegrees" }, { L"PrimitiveComponent", L"SetPhysicsAngularVelocityInRadians" },
		{ L"PrimitiveComponent", L"SetAllPhysicsLinearVelocity" }, { L"PrimitiveComponent", L"PutRigidBodyToSleep" }, { L"PrimitiveComponent", L"WakeRigidBody" },
		{ L"PrimitiveComponent", L"WakeAllRigidBodies" }, { L"PrimitiveComponent", L"SetCollisionEnabled" }, { L"PrimitiveComponent", L"SetCollisionProfileName" },
		{ L"PrimitiveComponent", L"SetCollisionResponseToChannel" }, { L"PrimitiveComponent", L"SetCollisionResponseToAllChannels" },
		{ L"PrimitiveComponent", L"SetCollisionObjectType" }, { L"PrimitiveComponent", L"SetEnableGravity" }, { L"PrimitiveComponent", L"SetMassOverrideInKg" },
		{ L"PrimitiveComponent", L"SetMassScale" }, { L"PrimitiveComponent", L"SetCenterOfMass" }, { L"PrimitiveComponent", L"SetUseCCD" },
		{ L"PrimitiveComponent", L"SetLinearDamping" }, { L"PrimitiveComponent", L"SetAngularDamping" }, { L"PrimitiveComponent", L"AddImpulse" },
		{ L"PrimitiveComponent", L"AddImpulseAtLocation" }, { L"PrimitiveComponent", L"AddForce" }, { L"PrimitiveComponent", L"AddForceAtLocation" },
		{ L"PrimitiveComponent", L"AddAngularImpulseInDegrees" }, { L"PrimitiveComponent", L"AddTorqueInDegrees" }, { L"PrimitiveComponent", L"IgnoreActorWhenMoving" },
		{ L"PrimitiveComponent", L"SetPhysMaterialOverride" }, { L"PrimitiveComponent", L"SetGenerateOverlapEvents" }, { L"PrimitiveComponent", L"SetNotifyRigidBodyCollision" },
		{ L"PrimitiveComponent", L"SetConstraintMode" }, { L"PrimitiveComponent", L"SetPhysicsMaxAngularVelocityInDegrees" },
		{ L"StaticMeshComponent", L"SetStaticMesh" }, { L"PhysicsConstraintComponent", L"SetConstrainedComponents" }, { L"PhysicsConstraintComponent", L"BreakConstraint" },
		{ L"PhysicsConstraintComponent", L"SetConstraintReferencePosition" }, { L"PhysicsConstraintComponent", L"SetConstraintReferenceFrame" },
	};
	const int kTracedCount = static_cast<int>(sizeof(g_traced) / sizeof(g_traced[0]));
	bool g_traceInstalled = false;
	uint32_t g_callCounts[80][2] = {}; // [function][0 = total this second, 1 = on a tracked weapon this second]

	int WeaponIndexOf(UObject* object);
	void RecordCall(int which, UObject* context);

	template <int N>
	void TraceThunk(UObject* context, void* stack, void* result)
	{
		RecordCall(N, context);
		g_traced[N].original(context, stack, result);
	}

	template <int... I>
	const NativeFn* ThunkTable(std::integer_sequence<int, I...>)
	{
		static const NativeFn table[] = { &TraceThunk<I>... };
		return table;
	}

	void InstallTrace()
	{
		if (g_traceInstalled)
		{
			return;
		}
		g_traceInstalled = true;
		const NativeFn* thunks = ThunkTable(std::make_integer_sequence<int, 80>());
		int hooked = 0;
		for (int i = 0; i < kTracedCount; ++i)
		{
			Traced& traced = g_traced[i];
			traced.function = Reflect_FindFunction(traced.className, traced.funcName);
			hooked += UFuncHook_Swap(traced.function, thunks[i], &traced.original) ? 1 : 0;
		}
		Log(L"weapmon: trace: %d of %d functions traced", hooked, kTracedCount);
	}

	bool EnsureApi()
	{
		if (g_api.getLocation != nullptr)
		{
			return true;
		}
		Api api;
		api.weaponClass = Reflect_FindClass(L"ModularWeaponBP_C");
		api.fighterClass = Reflect_FindClass(L"Willie_BP_C");
		api.getLocation = Reflect_FindFunction(L"Actor", L"K2_GetActorLocation");
		api.getRotation = Reflect_FindFunction(L"Actor", L"K2_GetActorRotation");
		api.getVelocity = Reflect_FindFunction(L"Actor", L"GetVelocity");
		api.isSimulating = Reflect_FindFunction(L"SceneComponent", L"IsSimulatingPhysics");
		if (api.weaponClass == nullptr || api.getLocation == nullptr || api.getRotation == nullptr || api.getVelocity == nullptr || api.isSimulating == nullptr)
		{
			Log(L"weapmon: missing class/function (weapon %p loc %p rot %p vel %p sim %p)", static_cast<void*>(api.weaponClass),
				static_cast<void*>(api.getLocation), static_cast<void*>(api.getRotation), static_cast<void*>(api.getVelocity), static_cast<void*>(api.isSimulating));
			return false;
		}
		api.locationValue = Reflect_ParamOffset(api.getLocation, L"ReturnValue");
		api.rotationValue = Reflect_ParamOffset(api.getRotation, L"ReturnValue");
		api.velocityValue = Reflect_ParamOffset(api.getVelocity, L"ReturnValue");
		api.simulatingValue = Reflect_ParamOffset(api.isSimulating, L"ReturnValue");
		api.rootComponent = FindProp(api.weaponClass, L"RootComponent");
		api.isHeld = FindProp(api.weaponClass, L"Is Held");
		api.stuckInBody = FindProp(api.weaponClass, L"Stuck In Body");
		api.rubberBanded = FindProp(api.weaponClass, L"Being Rubber Banded");
		api.sheathed = FindProp(api.weaponClass, L"Sheathed");
		api.length = FindProp(api.weaponClass, L"Weapon Length");
		if (api.fighterClass != nullptr)
		{
			api.weaponR = FindProp(api.fighterClass, L"Weapon R");
			api.weaponL = FindProp(api.fighterClass, L"Weapon L");
		}
		Log(L"weapmon: offsets loc %d rot %d vel %d sim %d root 0x%x held 0x%x stuck 0x%x rubber 0x%x sheathed 0x%x length 0x%x weaponR 0x%x weaponL 0x%x", api.locationValue, api.rotationValue,
			api.velocityValue, api.simulatingValue, api.rootComponent, api.isHeld, api.stuckInBody, api.rubberBanded, api.sheathed, api.length, api.weaponR, api.weaponL);
		if (api.locationValue < 0 || api.rotationValue < 0 || api.velocityValue < 0 || api.simulatingValue < 0 || api.rootComponent < 0)
		{
			return false;
		}
		g_api = api;
		return true;
	}

	int WeaponIndexOf(UObject* object)
	{
		for (const Tracked& t : g_tracked)
		{
			if (t.object == object)
			{
				return t.weapon ? t.index : -1;
			}
		}
		return -1;
	}

	// Game thread (Blueprint VM). Calls on a tracked weapon or one of its components become csv rows
	// "ms,frame,id,CALL,<function>,<component name>".
	void RecordCall(int which, UObject* context)
	{
		if (g_file == nullptr || context == nullptr)
		{
			return;
		}
		++g_callCounts[which][0];
		int weapon = WeaponIndexOf(context);
		const bool component = weapon < 0;
		if (component)
		{
			weapon = WeaponIndexOf(Reflect_Outer(context));
		}
		if (weapon < 0)
		{
			return;
		}
		++g_callCounts[which][1];
		fwprintf(g_file, L"%.1f,%u,%d,CALL,%ls,%ls\n", Log_ElapsedMs() - g_startMs, g_frame + 1, weapon, g_traced[which].funcName,
			component ? Reflect_Name(context).c_str() : L"actor");
	}

	void Refresh()
	{
		g_tracked.clear();
		Reflect_ForEachObject([&](int32_t index, UObject* object) {
			if ((Reflect_ObjectFlags(object) & 0x30) != 0)
			{
				return true;
			}
			const bool weapon = Reflect_IsAClass(object, g_api.weaponClass);
			if (weapon || (g_api.fighterClass != nullptr && Reflect_IsAClass(object, g_api.fighterClass)))
			{
				Tracked t;
				t.object = object;
				t.index = index;
				t.weapon = weapon;
				t.className = Reflect_ClassName(object);
				g_tracked.push_back(t);
			}
			return true;
		});
	}

	// Still the same live object at that index (not destroyed or collected since the last refresh).
	bool StillLive(const Tracked& t)
	{
		UObject* found = nullptr;
		Reflect_ForEachRange(t.index, t.index + 1, [](void* context, int32_t, UObject* object) {
			*static_cast<UObject**>(context) = object;
			return false;
		}, &found);
		return found == t.object;
	}

	int ReadFlag(UObject* object, int offset)
	{
		if (offset < 0)
		{
			return -1;
		}
		__try
		{
			return reinterpret_cast<const uint8_t*>(object)[offset] != 0 ? 1 : 0;
		}
		__except (1)
		{
			return -1;
		}
	}

	double ReadDouble(UObject* object, int offset)
	{
		__try
		{
			return *reinterpret_cast<const double*>(reinterpret_cast<const uint8_t*>(object) + offset);
		}
		__except (1)
		{
			return 0.0;
		}
	}

	bool ReadVector(UObject* object, UObject* function, int valueOffset, double out[3])
	{
		Parms parms;
		if (!Reflect_Call(object, function, parms.bytes))
		{
			return false;
		}
		memcpy(out, parms.bytes + valueOffset, 3 * sizeof(double));
		return true;
	}

	void Sample()
	{
		if (g_file == nullptr)
		{
			return;
		}
		const double now = Log_ElapsedMs();
		if (now >= g_nextRefreshMs)
		{
			Refresh();
			g_nextRefreshMs = now + 1000.0;
			fflush(g_file);
		}
		++g_frame;
		// weapon pointer -> index of the fighter whose Weapon R / Weapon L points at it
		std::vector<std::pair<UObject*, int32_t>> holders;
		for (const Tracked& t : g_tracked)
		{
			if (t.weapon || !StillLive(t))
			{
				continue;
			}
			for (int offset : { g_api.weaponR, g_api.weaponL })
			{
				UObject* weapon = nullptr;
				if (offset >= 0 && Reflect_ReadPointer(t.object, static_cast<uint32_t>(offset), &weapon) && weapon != nullptr)
				{
					holders.emplace_back(weapon, t.index);
				}
			}
		}
		for (const Tracked& t : g_tracked)
		{
			if (!StillLive(t))
			{
				continue;
			}
			int32_t holder = -1;
			for (const auto& h : holders)
			{
				if (h.first == t.object)
				{
					holder = h.second;
				}
			}
			double length = 0.0;
			if (t.weapon && g_api.length >= 0)
			{
				length = ReadDouble(t.object, g_api.length);
			}
			double location[3] = {};
			double rotation[3] = {};
			double velocity[3] = {};
			if (!ReadVector(t.object, g_api.getLocation, g_api.locationValue, location))
			{
				continue;
			}
			int simulating = -1;
			if (t.weapon)
			{
				ReadVector(t.object, g_api.getRotation, g_api.rotationValue, rotation);
				ReadVector(t.object, g_api.getVelocity, g_api.velocityValue, velocity);
				UObject* root = nullptr;
				if (Reflect_ReadPointer(t.object, static_cast<uint32_t>(g_api.rootComponent), &root) && root != nullptr)
				{
					Parms parms;
					if (Reflect_Call(root, g_api.isSimulating, parms.bytes))
					{
						simulating = parms.bytes[g_api.simulatingValue] != 0 ? 1 : 0;
					}
				}
			}
			fwprintf(g_file, L"%.1f,%u,%d,%ls,%d,%.0f,%d,%d,%d,%d,%d,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.1f,%.1f,%.1f\n", now - g_startMs, g_frame, t.index, t.className.c_str(), holder, length,
				t.weapon ? ReadFlag(t.object, g_api.isHeld) : -1, simulating, t.weapon ? ReadFlag(t.object, g_api.stuckInBody) : -1,
				t.weapon ? ReadFlag(t.object, g_api.rubberBanded) : -1, t.weapon ? ReadFlag(t.object, g_api.sheathed) : -1, location[0], location[1], location[2],
				rotation[0], rotation[1], rotation[2], velocity[0], velocity[1], velocity[2]);
		}
	}

	void Stop()
	{
		GameThread_RemoveFrameCallback(&Sample);
		if (g_file != nullptr)
		{
			fclose(g_file);
			g_file = nullptr;
			Log(L"weapmon: stopped after %u frames", g_frame);
		}
	}

	void Start(HMODULE self, const std::wstring& label)
	{
		Stop();
		if (!EnsureApi())
		{
			return;
		}
		const std::wstring path = SiblingPath(self, L"HSPhysOpt_weapons.csv");
		if (_wfopen_s(&g_file, path.c_str(), L"w") != 0 || g_file == nullptr)
		{
			g_file = nullptr;
			Log(L"weapmon: cannot open %ls", path.c_str());
			return;
		}
		fwprintf(g_file, L"ms,frame,id,class,holder,length,held,simulating,stuck,rubber,sheathed,x,y,z,pitch,yaw,roll,vx,vy,vz\n");
		g_frame = 0;
		g_startMs = Log_ElapsedMs();
		g_nextRefreshMs = 0.0;
		InstallTrace();
		GameThread_AddFrameCallback(&Sample);
		Log(L"weapmon: started '%ls'", label.c_str());
	}
}

void WeapMon_Command(HMODULE self, const std::wstring& action, const std::wstring& label)
{
	if (action == L"start")
	{
		Reflect_RunOnGameThread(L"weapmon", [self, label]() { Start(self, label); });
	}
	else if (action == L"stop")
	{
		Reflect_RunOnGameThread(L"weapmon", []() { Stop(); });
	}
	else
	{
		Log(L"command: usage: weapmon start [label] | weapmon stop");
	}
}
