@echo off
setlocal
set VCVARS=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat
call "%VCVARS%" >nul
if errorlevel 1 exit /b 1

set SRC=%~dp0
set OUT=%~dp0..\build
set MH=%SRC%third_party\minhook
if not exist "%OUT%\obj" mkdir "%OUT%\obj"
if not exist "%OUT%\obj\minhook" mkdir "%OUT%\obj\minhook"

rem MinHook is third-party C: compiled at /W3 into its own object folder.
cl /nologo /W3 /O2 /MT /c /I"%MH%\include" /Fo"%OUT%\obj\minhook\\" /Fd"%OUT%\obj\minhook\\" "%MH%\src\buffer.c" "%MH%\src\hook.c" "%MH%\src\trampoline.c" "%MH%\src\hde\hde64.c"
if errorlevel 1 exit /b 1

cl /nologo /W4 /WX /O2 /MT /EHsc /std:c++20 /LD /I"%MH%\include" /Fo"%OUT%\obj\\" /Fd"%OUT%\obj\\" /Fe:"%OUT%\HSPhysOpt.dll" "%SRC%dllmain.cpp" "%SRC%worker.cpp" "%SRC%console.cpp" "%SRC%config.cpp" "%SRC%pe_scan.cpp" "%SRC%log.cpp" "%SRC%util.cpp" "%SRC%threads.cpp" "%SRC%stats.cpp" "%SRC%frametime.cpp" "%SRC%bench.cpp" "%SRC%commands.cpp" "%SRC%profiler.cpp" "%SRC%callcount.cpp" "%SRC%cmdline.cpp" "%SRC%poke.cpp" "%SRC%patches.cpp" "%SRC%gamethread.cpp" "%SRC%reflect.cpp" "%SRC%components.cpp" "%SRC%objdump.cpp" "%SRC%armorcol.cpp" "%SRC%sqcache.cpp" "%SRC%remote.cpp" "%OUT%\obj\minhook\buffer.obj" "%OUT%\obj\minhook\hook.obj" "%OUT%\obj\minhook\trampoline.obj" "%OUT%\obj\minhook\hde64.obj" /link /INCREMENTAL:NO kernel32.lib user32.lib winmm.lib
if errorlevel 1 exit /b 1

cl /nologo /W4 /WX /O2 /MT /EHsc /std:c++20 /Fo"%OUT%\obj\\" /Fd"%OUT%\obj\\" /Fe:"%OUT%\testhost.exe" "%SRC%testhost.cpp" /link /INCREMENTAL:NO d3d11.lib dxgi.lib user32.lib
if errorlevel 1 exit /b 1
exit /b 0
