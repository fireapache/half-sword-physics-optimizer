#include "ufunchook.h"

#include "log.h"

#include <windows.h>
#include <stdint.h>

namespace
{
	int g_funcOffset = 0; // 0 = not calibrated yet, -1 = failed

	bool InImage(uintptr_t value)
	{
		static uintptr_t base = 0;
		static uintptr_t end = 0;
		if (base == 0)
		{
			base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
			const IMAGE_DOS_HEADER* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
			const IMAGE_NT_HEADERS* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
			end = base + nt->OptionalHeader.SizeOfImage;
		}
		return value >= base && value < end;
	}

	uintptr_t ReadQword(const UObject* object, int offset)
	{
		__try
		{
			return *reinterpret_cast<const uintptr_t*>(reinterpret_cast<const uint8_t*>(object) + offset);
		}
		__except (1)
		{
			return 0;
		}
	}

	// UFunction::Func is the only pointer into the exe image after the UStruct part of a native UFunction.
	// Calibrated on engine functions nobody hooks, so the result does not depend on earlier swaps.
	void Calibrate()
	{
		const wchar_t* const probes[][2] = {
			{ L"Actor", L"K2_GetActorLocation" }, { L"Actor", L"K2_GetActorRotation" }, { L"Actor", L"GetVelocity" }, { L"Actor", L"GetActorScale3D" },
			{ L"SceneComponent", L"K2_GetComponentLocation" }, { L"SceneComponent", L"K2_GetComponentRotation" }, { L"SceneComponent", L"GetForwardVector" },
			{ L"PrimitiveComponent", L"GetMass" }, { L"PrimitiveComponent", L"GetCollisionEnabled" },
		};
		int votes[0x10] = {};
		int found = 0;
		for (const auto& probe : probes)
		{
			UObject* function = Reflect_FindFunction(probe[0], probe[1]);
			if (function == nullptr)
			{
				continue;
			}
			++found;
			for (int i = 0; i < 0x10; ++i)
			{
				votes[i] += InImage(ReadQword(function, 0xA0 + i * 8)) ? 1 : 0;
			}
		}
		int best = 0;
		for (int i = 1; i < 0x10; ++i)
		{
			best = votes[i] > votes[best] ? i : best;
		}
		if (found < 5 || votes[best] != found)
		{
			g_funcOffset = -1;
			Log(L"ufunchook: UFunction::Func offset not found (%d probes, best +0x%x with %d votes), disabled", found, 0xA0 + best * 8, votes[best]);
			return;
		}
		g_funcOffset = 0xA0 + best * 8;
		Log(L"ufunchook: UFunction::Func at +0x%x (%d of %d probes)", g_funcOffset, votes[best], found);
	}
}

bool UFuncHook_Swap(UObject* function, UFuncNative replacement, UFuncNative* original)
{
	if (g_funcOffset == 0)
	{
		Calibrate();
	}
	if (g_funcOffset < 0 || function == nullptr)
	{
		return false;
	}
	UFuncNative* slot = reinterpret_cast<UFuncNative*>(reinterpret_cast<uint8_t*>(function) + g_funcOffset);
	if (ReadQword(function, g_funcOffset) == 0)
	{
		return false;
	}
	*original = *slot;
	*slot = replacement;
	return true;
}
