@echo off
setlocal
set VCVARS=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat
call "%VCVARS%" >nul
if errorlevel 1 exit /b 1

set SRC=%~dp0
set OUT=%~dp0..\build
if not exist "%OUT%\obj" mkdir "%OUT%\obj"

cl /nologo /W4 /WX /O2 /MT /EHsc /std:c++20 /LD /Fo"%OUT%\obj\\" /Fd"%OUT%\obj\\" /Fe:"%OUT%\HSPhysOpt.dll" "%SRC%dllmain.cpp" "%SRC%worker.cpp" "%SRC%console.cpp" "%SRC%config.cpp" "%SRC%pe_scan.cpp" "%SRC%log.cpp" "%SRC%util.cpp" /link /INCREMENTAL:NO kernel32.lib
if errorlevel 1 exit /b 1

cl /nologo /W4 /WX /O2 /MT /EHsc /std:c++20 /Fo"%OUT%\obj\\" /Fd"%OUT%\obj\\" /Fe:"%OUT%\testhost.exe" "%SRC%testhost.cpp" /link /INCREMENTAL:NO
if errorlevel 1 exit /b 1
exit /b 0
