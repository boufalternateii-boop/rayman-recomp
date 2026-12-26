# Builds Rayman for Windows from your own disc image.
#   powershell -ExecutionPolicy Bypass -File build.ps1 -Disc "D:\Rayman (USA)\Rayman (USA).cue"
# Everything is written inside this folder. Needs git and Python 3.11 or newer.
param(
    [Parameter(Mandatory = $true)][string]$Disc,
    [int]$Jobs = [Math]::Max(1, [int]([Environment]::ProcessorCount / 2)),
    [string]$Toolchain = ''      # an unpacked PSXRecomp toolchain; downloaded when left out
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
# Everything started from here inherits this, so the PC stays usable meanwhile.
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'

function Invoke-Step([string]$What, [scriptblock]$Command) {
    Write-Host "== $What"
    & $Command
    if ($LASTEXITCODE -ne 0) { throw "$What failed (exit code $LASTEXITCODE)." }
}

function Get-Source([string]$Name, [string]$Url, [string]$Commit, [object[]]$Patches) {
    $dir = Join-Path $root $Name
    $stamp = Join-Path $dir '.rayman-patched'
    if (Test-Path $stamp) { return }
    if (Test-Path $dir) { throw "$dir was not made by this script. Move it away and run this again." }
    # Worked on under another name, so an interrupted run simply starts over.
    $final = $dir
    $dir = "$final.partial"
    if (Test-Path $dir) { Remove-Item -Recurse -Force $dir }
    Invoke-Step "Fetch $Name" { git -c core.autocrlf=false clone --config core.autocrlf=false $Url $dir }
    Invoke-Step "Select $Name $Commit" { git -C $dir checkout --quiet $Commit }
    Invoke-Step "Fetch the parts of $Name" { git -c core.autocrlf=false -C $dir submodule update --init --recursive }
    foreach ($p in $Patches) {
        $file = Join-Path $root "patches\$($p[0])"
        $target = if ($p[1]) { Join-Path $dir $p[1] } else { $dir }
        Invoke-Step "Apply $($p[0])" { git -C $target apply --whitespace=nowarn $file }
    }
    Set-Content -Path (Join-Path $dir '.rayman-patched') -Value $Commit -Encoding ASCII
    Rename-Item $dir $final
}

if (-not (Test-Path -LiteralPath $Disc)) { throw "Disc image not found: $Disc" }
$Disc = (Resolve-Path -LiteralPath $Disc).ProviderPath
foreach ($tool in 'git', 'python') {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) { throw "$tool was not found. Install it and run this again." }
}
& python -c 'import sys; sys.exit(sys.version_info < (3, 11))'
if ($LASTEXITCODE -ne 0) { throw 'Python 3.11 or newer is needed.' }

Get-Source 'psxrecomp' 'https://github.com/mstan/psxrecomp.git' 'fa5e969a2f0c2feee98af96784bbccd3e8a1886d' @(
    @('psxrecomp.patch', ''),
    @('recomp-image-core.patch', 'external\shared-cores\recomp-image-core'))
Get-Source 'recomp-ui' 'https://github.com/RetroPortingToolKit/recomp-ui.git' '298a4c5e7d5f553407e976cb085a89aef685003a' @(
    , @('recomp-ui.patch', ''))

$tools = Join-Path $root 'tools'
$temp = Join-Path $tools 'tmp'
New-Item -ItemType Directory -Force $temp | Out-Null
if (-not $Toolchain) {
    $Toolchain = Join-Path $tools 'toolchain'
    if (-not (Test-Path (Join-Path $Toolchain 'bin\cmake.exe'))) {
        $zip = Join-Path $tools 'toolchain.zip'
        Write-Host '== Download the compiler'
        [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
        $ProgressPreference = 'SilentlyContinue'
        Invoke-WebRequest -UseBasicParsing -OutFile $zip 'https://github.com/RetroPortingToolKit/RetroPorting-Toolchains/releases/latest/download/cmake-clang-v1-windows-x64.zip'
        Expand-Archive -Force $zip $Toolchain
        Remove-Item $zip
        # Some versions of the archive hold everything in one top folder.
        $cmake = Get-ChildItem $Toolchain -Recurse -Filter cmake.exe | Select-Object -First 1
        if (-not $cmake) { throw 'The compiler download has no cmake.exe.' }
        $Toolchain = Split-Path (Split-Path $cmake.FullName)
    }
}
$Toolchain = (Resolve-Path $Toolchain).ProviderPath
$cmakeExe = Join-Path $Toolchain 'bin\cmake.exe'

# Keep tools, caches and temporary files inside this folder.
$env:PATH = (Join-Path $Toolchain 'bin') + ';' + $env:PATH
$env:PSXRECOMP_TOOLCHAIN_DIR = $env:RETCOMM_TOOLCHAIN_DIR = $Toolchain
$env:RETCOMM_TOOLCHAIN_CACHE = Join-Path $tools 'cache'
$env:RETCOMM_DATA_HOME = Join-Path $tools 'data'
$env:CCACHE_DIR = Join-Path $tools 'ccache'
$env:TEMP = $env:TMP = $temp

Invoke-Step 'Build the game (this takes a while)' {
    python (Join-Path $root 'psxrecomp\tools\title.py') build --project-root $root --disc $Disc `
        --cmake $cmakeExe --jobs $Jobs --mode release --cmake-arg=-DPSXRECOMP_BIOS_STEMS=OpenBIOS
}

$built = Join-Path $root 'build\release'
$game = Join-Path $root 'game'
New-Item -ItemType Directory -Force (Join-Path $game 'mods'), (Join-Path $game 'saves') | Out-Null
Copy-Item (Join-Path $built 'Rayman.exe'), (Join-Path $built 'Rayman.execution.json'), (Join-Path $built 'game.toml') $game -Force
Copy-Item (Join-Path $built 'assets'), (Join-Path $built 'bios') $game -Recurse -Force
Copy-Item (Join-Path $built 'mods\bundled') (Join-Path $game 'mods') -Recurse -Force
$discFile = Join-Path $game 'disc.cfg'
if (-not (Test-Path $discFile)) { [IO.File]::WriteAllText($discFile, $Disc.Replace('\', '/') + "`n") }
Write-Host ''
Write-Host "Done. Start $(Join-Path $game 'Rayman.exe')"
Write-Host 'The built game contains code from your disc: keep it for yourself.'
