<#
.SYNOPSIS
Builds HSPhysOpt.dll and installs the PhysOpt build of Half Sword next to the original exe.

.DESCRIPTION
1. Finds the game (Steam libraries) unless -GameDir is given.
2. Builds hsphysopt\ (Visual Studio vcvars64) unless -SkipBuild; falls back to an existing build\HSPhysOpt.dll.
3. Runs patcher\make_physopt.py: writes HalfSwordUE5-Win64-Shipping-PhysOpt.exe (original sections
   verified byte-identical), copies HSPhysOpt.dll, and copies profiles\HSPhysOpt.ini only if none exists.
The original exe and the game data are never modified. Start the PhysOpt exe to play the optimized build.

.EXAMPLE
.\patch.ps1
.\patch.ps1 -GameDir "F:\SteamLibrary\steamapps\common\Half Sword" -SkipBuild
.\patch.ps1 -ResetIni      # replace the game's HSPhysOpt.ini with the profile (old one backed up)
.\patch.ps1 -VerifyOnly    # re-check an existing PhysOpt exe against the original
#>
[CmdletBinding()]
param(
	[string]$GameDir,
	[switch]$SkipBuild,
	[switch]$ResetIni,
	[switch]$VerifyOnly
)

$ErrorActionPreference = 'Stop'
$Repo = $PSScriptRoot
$ExeRel = 'HalfSwordUE5\Binaries\Win64'
$SourceExe = 'HalfSwordUE5-Win64-Shipping.exe'
$OutExe = 'HalfSwordUE5-Win64-Shipping-PhysOpt.exe'

function Find-GameDir {
	$roots = @()
	foreach ($key in 'HKCU:\Software\Valve\Steam', 'HKLM:\SOFTWARE\WOW6432Node\Valve\Steam') {
		try {
			$item = Get-ItemProperty -Path $key -ErrorAction Stop
			foreach ($name in 'SteamPath', 'InstallPath') {
				if ($item.$name) { $roots += $item.$name }
			}
		} catch {}
	}
	$libraries = @()
	foreach ($root in $roots | Select-Object -Unique) {
		$libraries += $root
		$vdf = Join-Path $root 'steamapps\libraryfolders.vdf'
		if (Test-Path $vdf) {
			foreach ($m in [regex]::Matches((Get-Content $vdf -Raw), '"path"\s+"([^"]+)"')) {
				$libraries += $m.Groups[1].Value -replace '\\', '\'
			}
		}
	}
	foreach ($lib in $libraries | Select-Object -Unique) {
		$candidate = Join-Path $lib 'steamapps\common\Half Sword'
		if (Test-Path (Join-Path $candidate "$ExeRel\$SourceExe")) { return $candidate }
	}
	return $null
}

function Find-Python {
	$venv = Join-Path $Repo '.venv\Scripts\python.exe'
	if (Test-Path $venv) { return $venv }
	foreach ($name in 'python', 'py') {
		$cmd = Get-Command $name -ErrorAction SilentlyContinue
		if ($cmd) { return $cmd.Source }
	}
	throw 'Python not found. Create the venv: python -m venv .venv; .venv\Scripts\pip install pefile capstone numpy'
}

if (-not $GameDir) { $GameDir = Find-GameDir }
if ($GameDir) { $GameDir = [System.IO.Path]::GetFullPath(($GameDir -replace '\\{2,}', '\')) }
if (-not $GameDir -or -not (Test-Path (Join-Path $GameDir "$ExeRel\$SourceExe"))) {
	throw 'Half Sword not found. Pass -GameDir "<...>\steamapps\common\Half Sword".'
}
$BinDir = Join-Path $GameDir $ExeRel
Write-Host "Game: $GameDir"

$python = Find-Python
& $python -c 'import pefile' 2>$null
if ($LASTEXITCODE -ne 0) { throw "pefile is missing for $python. Install it: `"$python`" -m pip install pefile" }

if ($VerifyOnly) {
	& $python (Join-Path $Repo 'patcher\make_physopt.py') --verify-only (Join-Path $BinDir $OutExe) --source (Join-Path $BinDir $SourceExe)
	exit $LASTEXITCODE
}

if (Get-Process -Name ($OutExe -replace '\.exe$', '') -ErrorAction SilentlyContinue) {
	throw 'The PhysOpt game is running (the DLL is locked). Close it and run the script again.'
}

$dll = Join-Path $Repo 'build\HSPhysOpt.dll'
if (-not $SkipBuild) {
	Write-Host 'Building HSPhysOpt.dll...'
	& cmd.exe /c "`"$Repo\hsphysopt\build.cmd`""
	if ($LASTEXITCODE -ne 0) {
		if (Test-Path $dll) {
			Write-Warning "Build failed; using the existing $dll"
		} else {
			throw 'Build failed and no prebuilt build\HSPhysOpt.dll exists (needs Visual Studio with C++ tools).'
		}
	}
}
if (-not (Test-Path $dll)) { throw "Missing $dll (run without -SkipBuild)." }

$gameIni = Join-Path $BinDir 'HSPhysOpt.ini'
if ($ResetIni -and (Test-Path $gameIni)) {
	$backup = "$gameIni.$(Get-Date -Format yyyyMMdd-HHmmss).bak"
	Move-Item $gameIni $backup
	Write-Host "Old ini backed up to $backup"
}

& $python (Join-Path $Repo 'patcher\make_physopt.py') --game-dir $GameDir --dll $dll --ini (Join-Path $Repo 'profiles\HSPhysOpt.ini')
if ($LASTEXITCODE -ne 0) { throw "make_physopt.py failed ($LASTEXITCODE)." }

if (Test-Path $gameIni) {
	$extra = Select-String -Path $gameIni -Pattern '^\s*ExtraCommandLine\s*=\s*(.+)$'
	if ($extra -and $extra.Matches[0].Groups[1].Value.Trim()) {
		Write-Warning "HSPhysOpt.ini has ExtraCommandLine=$($extra.Matches[0].Groups[1].Value.Trim()) (test leftovers can move the window off-screen; clear it or use -ResetIni)."
	}
}

Write-Host ''
Write-Host "Done. Play with: $(Join-Path $BinDir $OutExe)"
Write-Host 'Raise the in-game Frame Rate option above 30 to see the gains; after the first start check HSPhysOpt.log (every patch line must say it patched).'
