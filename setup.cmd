@echo off
rem Installs what patch.cmd needs that is missing (Python + pefile, Visual Studio Build Tools C++ compiler).
rem patch.cmd runs this by itself when needed. Arguments go to setup.ps1 (setup.cmd --help).
setlocal
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0setup.ps1" %*
set RC=%ERRORLEVEL%
rem Started by double-click (Explorer runs "cmd /c"): keep the window open so the result can be read.
echo %CMDCMDLINE% | "%SystemRoot%\System32\find.exe" /i "/c" >nul && pause
exit /b %RC%
