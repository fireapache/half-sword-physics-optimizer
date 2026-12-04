# Dependency detection shared by patch.ps1 and setup.ps1 (dot-sourced; defines functions only).
# Needs $Repo (the repository root) in the caller's scope.

$PefileVersion = '2024.8.26'
$DepsDir = Join-Path $Repo '.deps'
$EmbeddedPython = Join-Path $DepsDir 'python\python.exe'
$VenvPython = Join-Path $Repo '.venv\Scripts\python.exe'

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

# Visual Studio / Build Tools with the MSVC x64 compiler (what hsphysopt\build.cmd needs), or $null.
function Find-BuildTools {
	if (Get-Command 'cl.exe' -ErrorAction SilentlyContinue) { return 'cl.exe on PATH' }
	$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
	if (-not (Test-Path $vswhere)) { return $null }
	$r = Invoke-Native -Exe $vswhere -Arguments @('-latest', '-products', '*', '-requires',
		'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', '-property', 'installationPath') -Quiet
	if ($r.Code -ne 0 -or -not $r.Out) { return $null }
	$dir = (@($r.Out)[0]).ToString().Trim()
	if ($dir -and (Test-Path (Join-Path $dir 'VC\Auxiliary\Build\vcvars64.bat'))) { return $dir }
	return $null
}

# A system Python 3.8+ interpreter path, or $null. Skips the Microsoft Store "python" stub (it fails to run).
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
	if (-not $Python -or -not (Test-Path $Python)) { return $false }
	return (Invoke-Native -Exe $Python -Arguments @('-c', 'import pefile') -Quiet).Code -eq 0
}

# A Python that can run the patcher (has pefile): the repo .venv, the private .deps\python, or a system
# Python that already has pefile. $null when setup.ps1 has to provide one.
function Find-PatcherPython {
	foreach ($candidate in $VenvPython, $EmbeddedPython) {
		if (Test-Pefile $candidate) { return $candidate }
	}
	$base = Find-BasePython
	if ($base -and (Test-Pefile $base)) { return $base }
	return $null
}
