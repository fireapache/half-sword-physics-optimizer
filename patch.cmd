@echo off
rem Installs the PhysOpt build of Half Sword: finds the game in Steam or Epic, builds HSPhysOpt.dll if needed,
rem writes the PhysOpt exe next to the original. Arguments go to patch.ps1
rem (e.g. patch.cmd --rebuild, patch.cmd -l, patch.cmd --path "D:\SteamLibrary\steamapps\common\Half Sword").
setlocal
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0patch.ps1" %*
set RC=%ERRORLEVEL%
rem Started by double-click (Explorer runs "cmd /c"): keep the window open so the result can be read.
echo %CMDCMDLINE% | "%SystemRoot%\System32\find.exe" /i "/c" >nul && pause
exit /b %RC%
