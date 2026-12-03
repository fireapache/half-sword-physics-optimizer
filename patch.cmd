@echo off
rem Builds HSPhysOpt.dll and installs the PhysOpt build of Half Sword. Arguments go to patch.ps1
rem (e.g. patch.cmd -SkipBuild, patch.cmd -GameDir "F:\SteamLibrary\steamapps\common\Half Sword").
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0patch.ps1" %*
exit /b %ERRORLEVEL%
