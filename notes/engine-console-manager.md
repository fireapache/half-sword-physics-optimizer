# Console manager internals (Half Sword, UE 5.4.4 fork "Halfsword+Main")

Build analysed: `HalfSwordUE5-Win64-Shipping.exe` CL-2980, Steam build 26820056 (appid 2397300),
exe 154,116,608 bytes. RVAs below are for that build only; the DLL re-derives them at runtime
with the recipes given.

## Singleton

- `IConsoleManager::Singleton` global: RVA `0x8adce58` (CL-2980).
- Recipe: find any CVar name (UTF-16) in `.rdata`, find its rip-relative `lea rdx,[rip+X]`
  in a static initializer; the function starts with
  `mov rcx,[rip+SINGLETON]; test rcx,rcx; jne ...; call SetupSingleton; mov rcx,[rip+SINGLETON]`.
- `FConsoleManager` vtable: RVA `0x6ca0b30` (37 slots).

## IConsoleManager vtable slots (UE 5.4)

| offset | function |
|---|---|
| `0x38` | `RegisterConsoleVariableRef(int32&)` (name, ref, help, flags) |
| `0xb8` | `FindConsoleVariable(const TCHAR* Name, bool bTrackFrequentCalls)` |

## IConsoleVariable vtable slots (FConsoleVariableRef<int32> vtable RVA `0x6ca1958`)

| offset | function |
|---|---|
| `0x30` | `AsVariable()` (returns this) |
| `0x38`..`0x50` | `IsVariableBool/Int/Float/String` |
| `0x88` | `Set(const TCHAR* Value, EConsoleVariableFlags SetBy)` |
| `0x98` | `GetBool()` |
| `0xa0` | `GetInt()` |
| `0xa8` | `GetFloat()` |
| `0xb0` | `GetString()` (hidden FString* return in rdx) |
| `0xd8` | `OnChanged(SetBy, ...)` (internal) |

FConsoleVariableRef<int32> object: `+0x18` flags, `+0x50` pointer to backing global, `+0x58` shadow.

## SetBy priorities (UE 5.4 order, `<< 24`)

Constructor 0, Scalability 1, GameSetting 2, ProjectSetting 3, SystemSettingsIni 4,
PluginLowPriority 5, DeviceProfile 6, PluginHighPriority 7, ConsoleVariablesIni 8, Hotfix 9,
Preview 0xA, Commandline 0xB, **Code 0xC** (`0x0C000000`), Console 0xD.
Evidence: UTF-16 name table in `.rdata` in that order ("Code" is shorter than the 6-char
string-extraction minimum, so it only shows up as the gap).

## Data facts

- Pak index is AES-encrypted (pak v11): project ini cannot be read offline; read live CVar values
  from the DLL log instead.
