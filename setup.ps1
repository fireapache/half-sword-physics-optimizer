<#
.SYNOPSIS
Installs what patch.ps1 needs that is missing: Python with "pefile", and the MSVC C++ compiler.

.DESCRIPTION
Python (no admin rights, nothing changed system-wide):
  - a system Python 3.8+ exists: creates .venv in this folder and installs pefile there;
  - otherwise: downloads the official embeddable Python from python.org into .deps\python (its python.exe must
    carry a valid Python Software Foundation signature) and the pefile wheel from PyPI (SHA-256 pinned).
C++ compiler (only needed to compile HSPhysOpt.dll):
  - downloads Microsoft's Visual Studio Build Tools bootstrapper (must carry a valid Microsoft signature) and
    installs only the MSVC x64 compiler and the Windows SDK (a few GB, one administrator prompt). Asks first.
Everything already present is left alone. patch.ps1 runs this script by itself when something is missing.

.EXAMPLE
.\setup.ps1                 # check both, install what is missing
.\setup.ps1 --dry-run       # only report
.\setup.ps1 --python        # only Python
.\setup.ps1 --build-tools --yes
#>
[CmdletBinding()]
param(
	[switch]$Python,
	[Alias('build-tools')]
	[switch]$BuildTools,
	[Alias('y')]
	[switch]$Yes,
	[Alias('n', 'dry-run')]
	[switch]$DryRun,
	[Alias('h')]
	[switch]$Help,
	[Parameter(ValueFromRemainingArguments = $true)]
	[string[]]$Rest
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'   # Invoke-WebRequest is very slow with the progress bar on 5.1
$Repo = $PSScriptRoot
. (Join-Path $Repo 'scripts\deps.ps1')

$Usage = @'
Half Sword PhysOpt setup: installs what patch.cmd needs that is missing (Python + pefile, MSVC compiler).

Usage: setup.cmd [options]          (or: .\setup.ps1 [options])

       --python          Only check/install Python with pefile (no admin rights needed).
       --build-tools     Only check/install the Visual Studio Build Tools C++ compiler (administrator prompt).
  -y,  --yes             Do not ask before installing the Build Tools.
  -n,  --dry-run         Only report what is present and what would be installed.
  -h,  --help            Show this help.
Without --python / --build-tools both are checked.
'@
if ($Help -or ($Rest | Where-Object { $_ -in '--help', '-h', '/?', '-?' })) {
	Write-Host $Usage
	exit 0
}
if ($Rest) { throw "Unknown argument '$($Rest[0])'. See: setup.cmd --help" }
if (-not $Python -and -not $BuildTools) { $Python = $true; $BuildTools = $true }

$PythonVersion = '3.14.10'
$PythonZipUrl = "https://www.python.org/ftp/python/$PythonVersion/python-$PythonVersion-embed-amd64.zip"
$PefileWheel = "pefile-$PefileVersion-py3-none-any.whl"
$PefileUrl = "https://files.pythonhosted.org/packages/py3/p/pefile/$PefileWheel"
$PefileSha256 = '76f8b485dcd3b1bb8166f1128d395fa3d87af26360c2358fb75b80019b957c6f'
$VsBootstrapperUrl = 'https://aka.ms/vs/17/release/vs_BuildTools.exe'
$VsComponents = @('Microsoft.VisualStudio.Workload.VCTools', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
	'Microsoft.VisualStudio.Component.Windows11SDK.22621')
$Downloads = Join-Path ([System.IO.Path]::GetTempPath()) 'hsphysopt-setup'

function Get-Download([string]$Url, [string]$Name) {
	New-Item -ItemType Directory -Force -Path $Downloads | Out-Null
	$target = Join-Path $Downloads $Name
	Write-Host "  downloading $Url"
	[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
	Invoke-WebRequest -Uri $Url -OutFile $target -UseBasicParsing
	return $target
}

function Assert-Signed([string]$File, [string]$Publisher) {
	$sig = Get-AuthenticodeSignature -FilePath $File
	if ($sig.Status -ne 'Valid' -or -not $sig.SignerCertificate -or $sig.SignerCertificate.Subject -notlike "*O=$Publisher*") {
		throw "$File is not validly signed by $Publisher (status $($sig.Status)); not running it."
	}
}

function Confirm-Step([string]$Question) {
	if ($Yes) { return $true }
	if ([Console]::IsInputRedirected) { return $false }
	$answer = Read-Host "$Question [y/N]"
	return $answer -match '^(y|yes)$'
}

function Install-Python {
	$base = Find-BasePython
	if ($base) {
		Write-Host "Python: using $base for a private .venv with pefile $PefileVersion"
		if ($DryRun) { return }
		if (-not (Test-Path $VenvPython)) {
			$r = Invoke-Native -Exe $base -Arguments @('-m', 'venv', (Join-Path $Repo '.venv'))
			if ($r.Code -ne 0 -or -not (Test-Path $VenvPython)) { throw "Could not create .venv with $base." }
		}
		$r = Invoke-Native -Exe $VenvPython -Arguments @('-m', 'pip', 'install', '--disable-pip-version-check', '--quiet', "pefile==$PefileVersion")
		if ($r.Code -eq 0 -and (Test-Pefile $VenvPython)) { return }
		Write-Warning 'Installing pefile into .venv failed; falling back to the embeddable Python.'
	}
	Write-Host "Python: installing the embeddable Python $PythonVersion and pefile $PefileVersion into $DepsDir\python"
	if ($DryRun) { return }
	$zip = Get-Download $PythonZipUrl "python-$PythonVersion-embed-amd64.zip"
	$wheel = Get-Download $PefileUrl $PefileWheel
	if ((Get-FileHash -Algorithm SHA256 $wheel).Hash -ne $PefileSha256) { throw "$PefileWheel does not match its pinned SHA-256." }
	$staging = Join-Path $DepsDir 'python.new'
	if (Test-Path $staging) { Remove-Item -Recurse -Force $staging }
	Add-Type -AssemblyName System.IO.Compression.FileSystem
	[System.IO.Compression.ZipFile]::ExtractToDirectory($zip, $staging)
	Assert-Signed (Join-Path $staging 'python.exe') 'Python Software Foundation'
	# The embeddable Python puts its own folder on sys.path: pefile (pure Python) goes right next to it.
	[System.IO.Compression.ZipFile]::ExtractToDirectory($wheel, $staging)
	$final = Join-Path $DepsDir 'python'
	if (Test-Path $final) { Remove-Item -Recurse -Force $final }
	Move-Item $staging $final
	if (-not (Test-Pefile $EmbeddedPython)) { throw "The embeddable Python in $final cannot import pefile." }
}

function Install-BuildTools {
	Write-Host ('C++ compiler: Visual Studio Build Tools with ' + ($VsComponents -join ', '))
	Write-Host '  (a few GB download; Windows asks for administrator rights once)'
	if ($DryRun) { return }
	if (-not (Confirm-Step 'Install the Visual Studio Build Tools now?')) {
		Write-Host 'Skipped. Run setup.cmd again (or pass --yes) to install them.'
		exit 2
	}
	$bootstrapper = Get-Download $VsBootstrapperUrl 'vs_BuildTools.exe'
	Assert-Signed $bootstrapper 'Microsoft Corporation'
	$vsArgs = @('--passive', '--wait', '--norestart', '--nocache') + ($VsComponents | ForEach-Object { '--add', $_ })
	Write-Host '  running the Visual Studio installer (progress window; this takes a while)...'
	$process = Start-Process -FilePath $bootstrapper -ArgumentList $vsArgs -Verb RunAs -Wait -PassThru
	if ($process.ExitCode -notin 0, 3010) { throw "The Visual Studio installer failed (exit code $($process.ExitCode))." }
	if ($process.ExitCode -eq 3010) { Write-Warning 'The Build Tools ask for a restart; building works in most cases without one.' }
	if (-not (Find-BuildTools)) { throw 'The Build Tools were installed but the MSVC x64 compiler is still not found.' }
}

$status = 0
if ($Python) {
	$found = Find-PatcherPython
	if ($found) { Write-Host "Python with pefile: $found" } else { Install-Python }
	if (-not $DryRun -and -not $found) { Write-Host "Python with pefile: $(Find-PatcherPython)" }
}
if ($BuildTools) {
	$found = Find-BuildTools
	if ($found) { Write-Host "C++ compiler: $found" } else { Install-BuildTools }
	if (-not $DryRun -and -not $found) { Write-Host "C++ compiler: $(Find-BuildTools)" }
}
if ($DryRun) { Write-Host 'Dry run: nothing was installed.' }
exit $status
