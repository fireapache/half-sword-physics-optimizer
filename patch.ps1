<#
.SYNOPSIS
Installs the PhysOpt build of Half Sword next to the original exe (finds the game, builds if needed, patches).

.DESCRIPTION
1. Finds Half Sword through Steam (registry, default install folders, every library in libraryfolders.vdf,
   the app manifest of app 2397300) unless -GameDir is given.
2. Builds build\HSPhysOpt.dll with Visual Studio / Build Tools (found by vswhere) when it is missing or older
   than the sources in hsphysopt\. -Rebuild forces a build, -SkipBuild never builds.
3. Finds Python 3.8+; when the "pefile" package is missing, creates a private .venv in this folder and
   installs it there (nothing is installed system-wide).
4. Runs patcher\make_physopt.py: writes HalfSwordUE5-Win64-Shipping-PhysOpt.exe (original sections verified
   byte-identical), copies HSPhysOpt.dll, and copies profiles\HSPhysOpt.ini only if none exists.
The original exe and the game data are never modified. Start the PhysOpt exe to play the optimized build.
Run it again after every game update.

.EXAMPLE
.\patch.ps1
.\patch.ps1 -GameDir "D:\SteamLibrary\steamapps\common\Half Sword"
.\patch.ps1 -Rebuild       # always recompile HSPhysOpt.dll
.\patch.ps1 -ResetIni      # replace the game's HSPhysOpt.ini with the profile (old one backed up)
.\patch.ps1 -VerifyOnly    # re-check an existing PhysOpt exe against the original
#>
[CmdletBinding()]
param(
	[string]$GameDir,
	[switch]$SkipBuild,
	[switch]$Rebuild,
	[switch]$ResetIni,
	[switch]$VerifyOnly
)

$ErrorActionPreference = 'Stop'
$Repo = $PSScriptRoot
$AppId = '2397300'
$ExeRel = 'HalfSwordUE5\Binaries\Win64'
$SourceExe = 'HalfSwordUE5-Win64-Shipping.exe'
$OutExe = 'HalfSwordUE5-Win64-Shipping-PhysOpt.exe'
$Dll = Join-Path $Repo 'build\HSPhysOpt.dll'

# Runs a native program without letting its stderr turn into a terminating error (Windows PowerShell 5.1).
function Invoke-Native {
	param([string]$Exe, [string[]]$Arguments, [switch]$Quiet)
	$old = $ErrorActionPreference
	$ErrorActionPreference = 'Continue'
	try {
		if ($Quiet) { $out = & $Exe @Arguments 2>$null } else { & $Exe @Arguments | Out-Host; $out = $null }
		return @{ Code = $LASTEXITCODE; Out = $out }
	} catch {
		return @{ Code = -1; Out = $null }
	} finally {
		$ErrorActionPreference = $old
	}
}

function Find-SteamLibraries {
	$roots = @()
	foreach ($key in 'HKCU:\Software\Valve\Steam', 'HKLM:\SOFTWARE\WOW6432Node\Valve\Steam', 'HKLM:\SOFTWARE\Valve\Steam') {
		try {
			$item = Get-ItemProperty -Path $key -ErrorAction Stop
			foreach ($name in 'SteamPath', 'InstallPath') {
				if ($item.$name) { $roots += ($item.$name -replace '/', '\') }
			}
		} catch {}
	}
	foreach ($base in ${env:ProgramFiles(x86)}, $env:ProgramFiles) {
		if ($base) { $roots += (Join-Path $base 'Steam') }
	}
	$libraries = @()
	foreach ($root in $roots | Select-Object -Unique) {
		if (-not (Test-Path $root)) { continue }
		$libraries += $root
		$vdf = Join-Path $root 'steamapps\libraryfolders.vdf'
		if (Test-Path $vdf) {
			foreach ($m in [regex]::Matches((Get-Content $vdf -Raw), '"path"\s+"([^"]+)"')) {
				# vdf strings escape backslashes: "D:\\SteamLibrary"
				$libraries += ($m.Groups[1].Value -replace '\\\\', '\')
			}
		}
	}
	return $libraries | Where-Object { $_ -and (Test-Path $_) } | ForEach-Object { [System.IO.Path]::GetFullPath($_) } | Select-Object -Unique
}

function Find-GameDir {
	foreach ($lib in Find-SteamLibraries) {
		$folders = @('Half Sword')
		$manifest = Join-Path $lib "steamapps\appmanifest_$AppId.acf"
		if (Test-Path $manifest) {
			$m = [regex]::Match((Get-Content $manifest -Raw), '"installdir"\s+"([^"]+)"')
			if ($m.Success) { $folders = @($m.Groups[1].Value) + $folders }
		}
		foreach ($folder in $folders | Select-Object -Unique) {
			$candidate = Join-Path $lib "steamapps\common\$folder"
			if (Test-Path (Join-Path $candidate "$ExeRel\$SourceExe")) { return $candidate }
		}
	}
	return $null
}

# A Python 3.8+ interpreter path, or $null. Skips the Microsoft Store "python" stub (it fails to run).
function Find-BasePython {
	$probe = 'import sys; print(sys.executable) if sys.version_info >= (3, 8) else sys.exit(1)'
	$candidates = @()
	$py = Get-Command 'py' -ErrorAction SilentlyContinue
	if ($py) { $candidates += , @($py.Source, '-3') }
	foreach ($name in 'python', 'python3') {
		foreach ($cmd in @(Get-Command $name -All -ErrorAction SilentlyContinue)) {
			if ($cmd.Source -notlike '*\WindowsApps\*') { $candidates += , @($cmd.Source) }
		}
	}
	foreach ($c in $candidates) {
		$probeArgs = @($c | Select-Object -Skip 1) + @('-c', $probe)
		$r = Invoke-Native -Exe $c[0] -Arguments $probeArgs -Quiet
		if ($r.Code -eq 0 -and $r.Out) {
			$exe = (@($r.Out)[-1]).ToString().Trim()
			if (Test-Path $exe) { return $exe }
		}
	}
	return $null
}

function Test-Pefile([string]$Python) {
	return (Invoke-Native -Exe $Python -Arguments @('-c', 'import pefile') -Quiet).Code -eq 0
}

# Python with pefile: the repo .venv, else a system Python that has it, else a new .venv with pefile installed.
function Get-PatcherPython {
	$venvPython = Join-Path $Repo '.venv\Scripts\python.exe'
	if ((Test-Path $venvPython) -and (Test-Pefile $venvPython)) { return $venvPython }
	$base = Find-BasePython
	if (-not $base) {
		throw ('Python 3.8 or newer was not found. Install it (for example: winget install Python.Python.3.12, ' +
			'or from https://www.python.org with "Add python.exe to PATH"), then run this script again.')
	}
	if (Test-Pefile $base) { return $base }
	if (-not (Test-Path $venvPython)) {
		Write-Host "Creating a private Python environment in $(Join-Path $Repo '.venv')..."
		$r = Invoke-Native -Exe $base -Arguments @('-m', 'venv', (Join-Path $Repo '.venv'))
		if ($r.Code -ne 0 -or -not (Test-Path $venvPython)) { throw "Could not create the .venv with $base." }
	}
	Write-Host 'Installing the "pefile" package into .venv...'
	$r = Invoke-Native -Exe $venvPython -Arguments @('-m', 'pip', 'install', '--disable-pip-version-check', '--quiet', 'pefile')
	if ($r.Code -ne 0 -or -not (Test-Pefile $venvPython)) {
		throw "Installing pefile failed. Try manually: `"$venvPython`" -m pip install pefile"
	}
	return $venvPython
}

function Test-BuildNeeded {
	if ($Rebuild -or -not (Test-Path $Dll)) { return $true }
	$dllTime = (Get-Item $Dll).LastWriteTimeUtc
	$newer = Get-ChildItem -Path (Join-Path $Repo 'hsphysopt') -Recurse -File -Include '*.cpp', '*.c', '*.h', '*.cmd' |
		Where-Object { $_.LastWriteTimeUtc -gt $dllTime } | Select-Object -First 1
	return [bool]$newer
}

# --- game ---
if (-not $GameDir) { $GameDir = Find-GameDir }
if ($GameDir) { $GameDir = [System.IO.Path]::GetFullPath(($GameDir -replace '\\{2,}', '\')) }
if (-not $GameDir -or -not (Test-Path (Join-Path $GameDir "$ExeRel\$SourceExe"))) {
	throw 'Half Sword was not found in any Steam library. Pass the folder: .\patch.ps1 -GameDir "<library>\steamapps\common\Half Sword"'
}
$BinDir = Join-Path $GameDir $ExeRel
Write-Host "Game: $GameDir"

$python = Get-PatcherPython
Write-Host "Python: $python"

if ($VerifyOnly) {
	$r = Invoke-Native -Exe $python -Arguments @((Join-Path $Repo 'patcher\make_physopt.py'), '--verify-only', (Join-Path $BinDir $OutExe), '--source', (Join-Path $BinDir $SourceExe))
	exit $r.Code
}

if (Get-Process -Name ($OutExe -replace '\.exe$', '') -ErrorAction SilentlyContinue) {
	throw 'The PhysOpt game is running (its DLL is locked). Close it and run this script again.'
}

# --- build ---
if ($SkipBuild) {
	if (-not (Test-Path $Dll)) { throw "-SkipBuild was given but $Dll does not exist." }
	Write-Host 'Build skipped (-SkipBuild).'
} elseif (Test-BuildNeeded) {
	Write-Host 'Building HSPhysOpt.dll...'
	$r = Invoke-Native -Exe (Join-Path $Repo 'hsphysopt\build.cmd') -Arguments @('dll')
	if ($r.Code -ne 0) {
		$hint = ''
		if ($r.Code -eq 2) {
			$hint = (' Install the free Visual Studio Build Tools with the "Desktop development with C++" workload, e.g.:' +
				"`n  winget install Microsoft.VisualStudio.2022.BuildTools --override `"--passive --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended`"")
		}
		if (Test-Path $Dll) {
			Write-Warning "Build failed; using the existing (possibly outdated) $Dll.$hint"
		} else {
			throw "Building HSPhysOpt.dll failed and no build\HSPhysOpt.dll exists.$hint"
		}
	}
} else {
	Write-Host 'HSPhysOpt.dll is up to date (use -Rebuild to force a build).'
}

# --- install ---
$gameIni = Join-Path $BinDir 'HSPhysOpt.ini'
if ($ResetIni -and (Test-Path $gameIni)) {
	$backup = "$gameIni.$(Get-Date -Format yyyyMMdd-HHmmss).bak"
	Move-Item $gameIni $backup
	Write-Host "Old ini backed up to $backup"
}

$r = Invoke-Native -Exe $python -Arguments @((Join-Path $Repo 'patcher\make_physopt.py'), '--game-dir', $GameDir, '--dll', $Dll, '--ini', (Join-Path $Repo 'profiles\HSPhysOpt.ini'))
if ($r.Code -ne 0) { throw "make_physopt.py failed ($($r.Code))." }

if (Test-Path $gameIni) {
	$extra = Select-String -Path $gameIni -Pattern '^\s*ExtraCommandLine\s*=\s*(.+)$'
	if ($extra -and $extra.Matches[0].Groups[1].Value.Trim()) {
		Write-Warning "HSPhysOpt.ini has ExtraCommandLine=$($extra.Matches[0].Groups[1].Value.Trim()) (test leftovers can move the window off-screen; clear it or use -ResetIni)."
	}
}

Write-Host ''
Write-Host "Done. Play with: $(Join-Path $BinDir $OutExe)"
Write-Host 'Raise the in-game Frame Rate option above 30 to see the gains; after the first start check HSPhysOpt.log (every patch line must say it patched).'
