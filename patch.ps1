<#
.SYNOPSIS
Installs the PhysOpt build of Half Sword next to the original exe (finds the game, builds if needed, patches).

.DESCRIPTION
1. Finds Half Sword in Steam (registry, default folders, every library in libraryfolders.vdf, the manifest of
   app 2397300) and in the Epic Games Store (launcher install lists, Epic uninstall entries, default folder).
   The demo is never patched. When the game is installed in both stores you are asked which one to patch
   (or pass --store / -s). With -Path no store is searched at all.
2. Builds build\HSPhysOpt.dll with Visual Studio / Build Tools (found by vswhere) when it is missing or older
   than the sources in hsphysopt\. --rebuild forces a build, --skip-build (-sb) never builds.
3. Finds Python with the "pefile" package. Anything missing (Python, pefile, the C++ compiler) is installed
   by setup.ps1, which this script runs by itself (it asks before the large Build Tools install).
4. Runs patcher\make_physopt.py: writes HalfSwordUE5-Win64-Shipping-PhysOpt.exe next to the original exe
   (original sections verified byte-identical), copies HSPhysOpt.dll, and copies profiles\HSPhysOpt.ini only
   if none exists. The original exe and the game data are never modified. Run it again after every game update.

.PARAMETER Path
The game exe to patch (...\HalfSwordUE5\Binaries\Win64\HalfSwordUE5-Win64-Shipping.exe), or the game folder.
Needed when the game is not found in any store; when given, no store is searched. Aliases: --path, -p, -GameDir.

.PARAMETER Store
Steam or Epic: which install to patch when the game is in both stores. Aliases: --store, -s.

.PARAMETER ListInstalls
Show every Half Sword install found (demo included) and exit. Aliases: --list-installs, -l.

.PARAMETER Help
Show a short usage summary and exit. Aliases: --help, -h.

.EXAMPLE
.\patch.ps1
.\patch.ps1 --path "D:\Games\Half Sword\HalfSwordUE5\Binaries\Win64\HalfSwordUE5-Win64-Shipping.exe"
.\patch.ps1 --store Epic   # installed in both stores: patch the Epic copy without asking (-s Epic)
.\patch.ps1 --list-installs  # show every Half Sword install found (demo included) and exit (-l)
.\patch.ps1 --rebuild      # always recompile HSPhysOpt.dll
.\patch.ps1 --reset-ini    # replace the game's HSPhysOpt.ini with the profile (old one backed up)
.\patch.ps1 --verify-only  # re-check an existing PhysOpt exe against the original
#>
[CmdletBinding()]
param(
	[Alias('p', 'GameDir')]
	[string]$Path,
	[Alias('s')]
	[ValidateSet('Steam', 'Epic')]
	[string]$Store,
	[Alias('l', 'list-installs')]
	[switch]$ListInstalls,
	[Alias('sb', 'skip-build')]
	[switch]$SkipBuild,
	[switch]$Rebuild,
	[Alias('reset-ini')]
	[switch]$ResetIni,
	[Alias('verify-only')]
	[switch]$VerifyOnly,
	[Alias('y')]
	[switch]$Yes,
	[Alias('h')]
	[switch]$Help,
	[Parameter(ValueFromRemainingArguments = $true)]
	[string[]]$Rest
)

$ErrorActionPreference = 'Stop'
$Repo = $PSScriptRoot
$SteamAppId = '2397300'
$ExeRel = 'HalfSwordUE5\Binaries\Win64'
$SourceExe = 'HalfSwordUE5-Win64-Shipping.exe'
$OutExe = 'HalfSwordUE5-Win64-Shipping-PhysOpt.exe'
$Dll = Join-Path $Repo 'build\HSPhysOpt.dll'
. (Join-Path $Repo 'scripts\deps.ps1')   # Invoke-Native, Find-PatcherPython, Find-BuildTools
$Setup = Join-Path $Repo 'setup.ps1'
# Epic catalog ids of the free demo (same exe layout as the full game, but not supported).
$EpicDemoIds = @('ee9361e42e7b4c97a83bacad821c78d3', 'fb682f3b899f4be29a4512e65c830d99')

$Usage = @'
Half Sword PhysOpt installer: finds the game, builds HSPhysOpt.dll if needed, writes the PhysOpt exe
next to the original exe. The original exe and the game data are never modified.

Usage: patch.cmd [options]          (or: .\patch.ps1 [options])

  -p,  --path <exe|folder>   Game exe to patch (...\HalfSwordUE5\Binaries\Win64\HalfSwordUE5-Win64-Shipping.exe)
                             or the game folder. No store is searched. Needed when the game is not found.
  -s,  --store Steam|Epic    Game installed in both stores: patch this one without asking.
  -l,  --list-installs       Show every Half Sword install found (demo included) and exit.
       --rebuild             Always recompile HSPhysOpt.dll.
  -sb, --skip-build          Never compile; use the existing build\HSPhysOpt.dll.
       --reset-ini           Back up the game's HSPhysOpt.ini and replace it with the default profile.
       --verify-only         Re-check an existing PhysOpt exe against the original and exit.
  -y,  --yes             Install missing dependencies (setup.cmd) without asking.
  -h,  --help                Show this help.

Examples:
  patch.cmd
  patch.cmd --store Epic
  patch.cmd -p "D:\Games\Half Sword\HalfSwordUE5\Binaries\Win64\HalfSwordUE5-Win64-Shipping.exe"
'@
if ($Help -or $Path -in '/?', '-?' -or ($Rest | Where-Object { $_ -in '--help', '-h', '/?', '-?' })) {
	Write-Host $Usage
	exit 0
}

# "--path=X" style arguments (PowerShell itself already accepts "--path X" and "--rebuild").
for ($i = 0; $Rest -and $i -lt $Rest.Count; $i++) {
	$m = [regex]::Match($Rest[$i], '^--?([A-Za-z-]+)=(.*)$')
	if ($m.Success -and $m.Groups[1].Value -in 'path', 'p', 'gamedir') { $Path = $m.Groups[2].Value; continue }
	if ($m.Success -and $m.Groups[1].Value -eq 'store') { $Store = $m.Groups[2].Value; continue }
	throw "Unknown argument '$($Rest[$i])'. See: patch.cmd --help"
}
if ($Store -and $Store -notin 'Steam', 'Epic') { throw "--store must be Steam or Epic." }

function Get-FullPath([string]$p) {
	return [System.IO.Path]::GetFullPath(($p.Trim().Trim('"') -replace '/', '\' -replace '(?<!^)\\{2,}', '\')).TrimEnd('\')
}

# The game exe inside a folder: the game root, its Win64 folder, or the exe itself.
function Resolve-GameExe([string]$p) {
	if (-not $p) { return $null }
	$full = Get-FullPath $p
	if (Test-Path -LiteralPath $full -PathType Leaf) { return $full }
	foreach ($rel in "$ExeRel\$SourceExe", $SourceExe) {
		$candidate = Join-Path $full $rel
		if (Test-Path -LiteralPath $candidate -PathType Leaf) { return $candidate }
	}
	return $null
}

function New-Install([string]$StoreName, [string]$Name, [string]$Dir, [bool]$IsDemo) {
	$exe = Resolve-GameExe $Dir
	if (-not $exe) { return $null }
	return [pscustomobject]@{ Store = $StoreName; Name = $Name; Dir = (Get-FullPath $Dir); Exe = $exe; IsDemo = $IsDemo }
}

# --- Steam ---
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
	return $libraries | Where-Object { $_ -and (Test-Path $_) } | ForEach-Object { Get-FullPath $_ } | Select-Object -Unique
}

function Find-SteamInstalls {
	foreach ($lib in Find-SteamLibraries) {
		$folders = @('Half Sword')
		$manifest = Join-Path $lib "steamapps\appmanifest_$SteamAppId.acf"
		if (Test-Path $manifest) {
			$m = [regex]::Match((Get-Content $manifest -Raw), '"installdir"\s+"([^"]+)"')
			if ($m.Success) { $folders = @($m.Groups[1].Value) + $folders }
		}
		foreach ($folder in $folders | Select-Object -Unique) {
			$install = New-Install 'Steam' 'Half Sword' (Join-Path $lib "steamapps\common\$folder") $false
			if ($install) { return $install }
		}
	}
}

# --- Epic Games Store ---
# Candidate folders from every place the Epic launcher records installs; each is confirmed by the game exe.
function Find-EpicInstalls {
	$found = @{}
	function Add-Candidate([string]$Dir, [string]$Name, [string[]]$Ids) {
		if (-not $Dir) { return }
		$install = New-Install 'Epic' $Name $Dir $false
		if (-not $install) { return }
		$demo = ($Name -match 'demo') -or ((Split-Path $install.Dir -Leaf) -match 'demo') -or
			[bool]($Ids | Where-Object { $_ -and ($EpicDemoIds -contains $_.ToLower()) })
		$key = $install.Dir.ToLower()
		if ($found.ContainsKey($key)) {
			$found[$key].IsDemo = $found[$key].IsDemo -or $demo
			if ($Name -and $found[$key].Name -eq 'Half Sword (Epic)') { $found[$key].Name = $Name }
		} else {
			$install.IsDemo = $demo
			if (-not $Name) { $install.Name = 'Half Sword (Epic)' }
			$found[$key] = $install
		}
	}

	# New launcher (com.epicgames.eglv2): append-only JSON lines; a snapshot line holds "entries".
	$jsonl = Join-Path $env:LOCALAPPDATA 'com.epicgames.eglv2\installations.jsonl'
	if (Test-Path $jsonl) {
		$latest = @{}
		foreach ($line in Get-Content $jsonl) {
			if (-not $line.Trim()) { continue }
			try { $o = $line | ConvertFrom-Json } catch { continue }
			$records = if ($o.PSObject.Properties.Name -contains 'entries') { @($o.entries) } else { @($o) }
			foreach ($r in $records) {
				if ($r.installationId) { $latest[$r.installationId] = $r }
			}
		}
		foreach ($r in $latest.Values) { Add-Candidate $r.dir '' @($r.itemId, $r.artifactId) }
	}

	# Classic launcher: one .item JSON per install, plus LauncherInstalled.dat.
	$programData = if ($env:ProgramData) { $env:ProgramData } else { 'C:\ProgramData' }
	$manifests = Join-Path $programData 'Epic\EpicGamesLauncher\Data\Manifests'
	if (Test-Path $manifests) {
		foreach ($file in Get-ChildItem $manifests -Filter *.item -ErrorAction SilentlyContinue) {
			try { $o = Get-Content $file.FullName -Raw | ConvertFrom-Json } catch { continue }
			Add-Candidate $o.InstallLocation $o.DisplayName @($o.CatalogItemId, $o.AppName, $o.MainGameAppName)
		}
	}
	$dat = Join-Path $programData 'Epic\UnrealEngineLauncher\LauncherInstalled.dat'
	if (Test-Path $dat) {
		try {
			foreach ($r in (Get-Content $dat -Raw | ConvertFrom-Json).InstallationList) {
				Add-Candidate $r.InstallLocation '' @($r.ItemId, $r.AppName)
			}
		} catch {}
	}

	# Epic uninstall entries (EpicGames-<artifactId>), with display names.
	$uninstallKeys = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\*',
		'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*',
		'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*'
	foreach ($e in Get-ItemProperty $uninstallKeys -ErrorAction SilentlyContinue) {
		if ($e.PSChildName -like 'EpicGames-*' -or $e.EpicAppId) {
			$ids = @($e.PSChildName -replace '^EpicGames-', '') + @("$($e.EpicAppId)" -split ':')
			Add-Candidate $e.InstallLocation $e.DisplayName $ids
		}
	}

	# Default library folder.
	foreach ($base in $env:ProgramFiles, ${env:ProgramFiles(x86)}) {
		$lib = if ($base) { Join-Path $base 'Epic Games' } else { $null }
		if ($lib -and (Test-Path $lib)) {
			foreach ($d in Get-ChildItem $lib -Directory -ErrorAction SilentlyContinue) { Add-Candidate $d.FullName '' @() }
		}
	}
	return $found.Values | Sort-Object Dir
}

function Select-Install($installs) {
	$installs = @($installs)
	if ($Store) {
		$installs = @($installs | Where-Object { $_.Store -eq $Store })
		if (-not $installs) { throw "Half Sword was not found in $Store. Run without --store, or pass the exe with --path." }
	}
	if ($installs.Count -eq 1) { return $installs[0] }
	Write-Host 'Half Sword is installed in more than one place:'
	for ($i = 0; $i -lt $installs.Count; $i++) {
		Write-Host ("  [{0}] {1,-5}  {2}" -f ($i + 1), $installs[$i].Store, $installs[$i].Dir)
	}
	if ([Console]::IsInputRedirected) {
		throw 'Choose one with --store Steam or --store Epic (or pass the exe with --path).'
	}
	while ($true) {
		$answer = Read-Host "Which one should be patched? [1-$($installs.Count)]"
		$n = 0
		if ([int]::TryParse($answer, [ref]$n) -and $n -ge 1 -and $n -le $installs.Count) { return $installs[$n - 1] }
		$byStore = @($installs | Where-Object { $_.Store -eq $answer.Trim() })
		if ($byStore.Count -eq 1) { return $byStore[0] }
	}
}

function Test-BuildNeeded {
	if ($Rebuild -or -not (Test-Path $Dll)) { return $true }
	$dllTime = (Get-Item $Dll).LastWriteTimeUtc
	$newer = Get-ChildItem -Path (Join-Path $Repo 'hsphysopt') -Recurse -File -Include '*.cpp', '*.c', '*.h', '*.cmd' |
		Where-Object { $_.LastWriteTimeUtc -gt $dllTime } | Select-Object -First 1
	return [bool]$newer
}

# --- game ---
if ($ListInstalls) {
	$all = @(Find-SteamInstalls) + @(Find-EpicInstalls) | Where-Object { $_ }
	if (-not $all) { Write-Host 'No Half Sword install found in Steam or the Epic Games Store.' }
	foreach ($g in $all) {
		$tag = if ($g.IsDemo) { '  (demo: not supported)' } else { '' }
		Write-Host ("{0,-5}  {1}  ->  {2}{3}" -f $g.Store, $g.Name, $g.Exe, $tag)
	}
	exit 0
}

if ($Path) {
	$GameExe = Resolve-GameExe $Path
	if (-not $GameExe) {
		throw "No game exe at '$Path'. Pass --path with the full path of $SourceExe (in <game folder>\$ExeRel)."
	}
	if ((Split-Path $GameExe -Leaf) -ieq $OutExe) { throw "That is the PhysOpt exe; pass the original $SourceExe." }
	Write-Host "Game exe (from --path): $GameExe"
} else {
	$steam = @(Find-SteamInstalls) | Where-Object { $_ }
	$epicAll = @(Find-EpicInstalls) | Where-Object { $_ }
	$epic = @($epicAll | Where-Object { -not $_.IsDemo })
	$installs = @($steam) + @($epic) | Where-Object { $_ }
	if (-not $installs) {
		$demoNote = ''
		if (@($epicAll | Where-Object { $_.IsDemo })) { $demoNote = ' (only the demo was found; it is not supported)' }
		throw ("Half Sword was not found in Steam or the Epic Games Store$demoNote. Pass the game exe:`n" +
			"  patch.cmd --path `"<game folder>\$ExeRel\$SourceExe`"")
	}
	$chosen = Select-Install $installs
	$GameExe = $chosen.Exe
	Write-Host "Game: $($chosen.Store) - $($chosen.Dir)"
}
$BinDir = Split-Path $GameExe -Parent

$python = Find-PatcherPython
if (-not $python) {
	Write-Host 'Python with pefile is missing: running setup.ps1 --python...'
	& $Setup -Python -Yes:$Yes
	$python = Find-PatcherPython
	if (-not $python) { throw 'Python setup failed (see above). Fix it and run this script again, or run setup.cmd.' }
}
Write-Host "Python: $python"

if ($VerifyOnly) {
	$r = Invoke-Native -Exe $python -Arguments @((Join-Path $Repo 'patcher\make_physopt.py'), '--verify-only', (Join-Path $BinDir $OutExe), '--source', $GameExe)
	exit $r.Code
}

if (Get-Process -Name ($OutExe -replace '\.exe$', '') -ErrorAction SilentlyContinue) {
	throw 'The PhysOpt game is running (its DLL is locked). Close it and run this script again.'
}

# --- build ---
if ($SkipBuild) {
	if (-not (Test-Path $Dll)) { throw "--skip-build was given but $Dll does not exist." }
	Write-Host 'Build skipped (--skip-build).'
} elseif (Test-BuildNeeded) {
	$built = $false
	if (-not (Find-BuildTools)) {
		Write-Host 'The C++ compiler (Visual Studio Build Tools) is missing: running setup.ps1 --build-tools...'
		try { & $Setup -BuildTools -Yes:$Yes } catch { Write-Warning $_.Exception.Message }
	}
	if (Find-BuildTools) {
		Write-Host 'Building HSPhysOpt.dll...'
		$built = (Invoke-Native -Exe (Join-Path $Repo 'hsphysopt\build.cmd') -Arguments @('dll')).Code -eq 0
	}
	if (-not $built) {
		if (Test-Path $Dll) {
			Write-Warning "HSPhysOpt.dll was not rebuilt; using the existing (possibly outdated) $Dll."
		} else {
			throw 'HSPhysOpt.dll could not be built (no C++ compiler, or the build failed: see above). Run setup.cmd, then this script again.'
		}
	}
} else {
	Write-Host 'HSPhysOpt.dll is up to date (use --rebuild to force a build).'
}

# --- install ---
$gameIni = Join-Path $BinDir 'HSPhysOpt.ini'
if ($ResetIni -and (Test-Path $gameIni)) {
	$backup = "$gameIni.$(Get-Date -Format yyyyMMdd-HHmmss).bak"
	Move-Item $gameIni $backup
	Write-Host "Old ini backed up to $backup"
}

$r = Invoke-Native -Exe $python -Arguments @((Join-Path $Repo 'patcher\make_physopt.py'), '--exe', $GameExe, '--dll', $Dll, '--ini', (Join-Path $Repo 'profiles\HSPhysOpt.ini'))
if ($r.Code -ne 0) { throw "make_physopt.py failed ($($r.Code))." }

if (Test-Path $gameIni) {
	$extra = Select-String -Path $gameIni -Pattern '^\s*ExtraCommandLine\s*=\s*(.+)$'
	if ($extra -and $extra.Matches[0].Groups[1].Value.Trim()) {
		Write-Warning "HSPhysOpt.ini has ExtraCommandLine=$($extra.Matches[0].Groups[1].Value.Trim()) (test leftovers can move the window off-screen; clear it or use --reset-ini)."
	}
}

Write-Host ''
Write-Host "Done. Play with: $(Join-Path $BinDir $OutExe)"
Write-Host 'Raise the in-game Frame Rate option above 30 to see the gains; after the first start check HSPhysOpt.log (every patch line must say it patched).'
