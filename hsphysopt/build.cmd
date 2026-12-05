@echo off
setlocal
rem Compiler: an x64 Developer prompt (cl already on PATH), else %VCVARS%, else the newest
rem Visual Studio / Build Tools with the MSVC x64 tools, found by vswhere.
where cl >nul 2>nul && goto :have_cl
if defined VCVARS if exist "%VCVARS%" goto :call_vcvars
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto :no_vs
set VSDIR=
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR goto :no_vs
set "VCVARS=%VSDIR%\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" goto :no_vs
:call_vcvars
call "%VCVARS%" >nul
if errorlevel 1 exit /b 1
:have_cl

set SRC=%~dp0
set OUT=%~dp0..\build
set MH=%SRC%third_party\minhook
if not exist "%OUT%\obj" mkdir "%OUT%\obj"
if not exist "%OUT%\obj\minhook" mkdir "%OUT%\obj\minhook"

rem MinHook is third-party C: compiled at /W3 into its own object folder.
cl /nologo /W3 /O2 /MT /c /I"%MH%\include" /Fo"%OUT%\obj\minhook\\" /Fd"%OUT%\obj\minhook\\" "%MH%\src\buffer.c" "%MH%\src\hook.c" "%MH%\src\trampoline.c" "%MH%\src\hde\hde64.c"
if errorlevel 1 exit /b 1

cl /nologo /W4 /WX /O2 /MT /EHsc /std:c++20 /LD /I"%MH%\include" /Fo"%OUT%\obj\\" /Fd"%OUT%\obj\\" /Fe:"%OUT%\HSPhysOpt.dll" "%SRC%dllmain.cpp" "%SRC%worker.cpp" "%SRC%console.cpp" "%SRC%config.cpp" "%SRC%pe_scan.cpp" "%SRC%log.cpp" "%SRC%util.cpp" "%SRC%threads.cpp" "%SRC%stats.cpp" "%SRC%frametime.cpp" "%SRC%bench.cpp" "%SRC%commands.cpp" "%SRC%profiler.cpp" "%SRC%callcount.cpp" "%SRC%cmdline.cpp" "%SRC%poke.cpp" "%SRC%patches.cpp" "%SRC%gamethread.cpp" "%SRC%reflect.cpp" "%SRC%components.cpp" "%SRC%objdump.cpp" "%SRC%armorcol.cpp" "%SRC%sqcache.cpp" "%SRC%remote.cpp" "%SRC%weapmon.cpp" "%SRC%ufunchook.cpp" "%SRC%telesync.cpp" "%OUT%\obj\minhook\buffer.obj" "%OUT%\obj\minhook\hook.obj" "%OUT%\obj\minhook\trampoline.obj" "%OUT%\obj\minhook\hde64.obj" /link /INCREMENTAL:NO kernel32.lib user32.lib winmm.lib
if errorlevel 1 exit /b 1

rem testhost.exe is a developer tool only (D3D11 test window); "build.cmd dll" skips it.
if /i "%~1"=="dll" exit /b 0
cl /nologo /W4 /WX /O2 /MT /EHsc /std:c++20 /Fo"%OUT%\obj\\" /Fd"%OUT%\obj\\" /Fe:"%OUT%\testhost.exe" "%SRC%testhost.cpp" /link /INCREMENTAL:NO d3d11.lib dxgi.lib user32.lib
if errorlevel 1 exit /b 1
exit /b 0

:no_vs
echo build.cmd: no Visual Studio / Build Tools with the "Desktop development with C++" workload (MSVC x64) found. 1>&2
exit /b 2
