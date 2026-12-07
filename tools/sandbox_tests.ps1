# Runs the foreground-stealing desktop tests (desktop_flow, live_flow) inside Windows Sandbox,
# so their injected keys and focus changes stay off the host desktop.
# Usage (host): pwsh tools/sandbox_tests.ps1     Needs the Windows Sandbox feature and Python with websockets.
param([switch]$Inside)
$tests = 'desktop_flow', 'live_flow'

if ($Inside) {
    # Runs in the sandbox via LogonCommand; Windows PowerShell 5.1 there.
    $env:PYTHONUTF8 = '1'
    foreach ($t in $tests) {
        & C:\Python\python.exe -u "C:\pv\tests\$t.py" C:\pv\build-desktop\Release\VoiceFixture.exe *> "C:\pv-out\$t.log"
        Set-Content "C:\pv-out\$t.code" $LASTEXITCODE
    }
    Set-Content C:\pv-out\done ''
    shutdown /s /t 0
    return
}

$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot
$build = Join-Path $repo 'build-desktop'
if (Get-Process WindowsSandbox* -ErrorAction SilentlyContinue) { throw 'Windows Sandbox is already running; only one instance is allowed.' }
cmake -S $repo -B $build -A x64 -DPAPERVOICE_DESKTOP_TEST=ON | Out-Null
if ($LASTEXITCODE) { throw 'CMake configure failed.' }
cmake --build $build --config Release --target VoiceFixture --parallel
if ($LASTEXITCODE) { throw 'Building VoiceFixture failed.' }
$python = python -c "import sys, websockets; print(sys.base_prefix)"
if ($LASTEXITCODE) { throw 'Host Python with the websockets package is required.' }

$out = Join-Path $build 'sandbox-out'
Remove-Item -Recurse -Force $out -ErrorAction SilentlyContinue
New-Item -ItemType Directory $out | Out-Null
$map = { param($hostDir, $dir, $ro) "<MappedFolder><HostFolder>$hostDir</HostFolder><SandboxFolder>$dir</SandboxFolder><ReadOnly>$ro</ReadOnly></MappedFolder>" }
$wsb = Join-Path $build 'desktop-tests.wsb'
@"
<Configuration>
  <MappedFolders>
    $(& $map $repo 'C:\pv' 'true')
    $(& $map $python 'C:\Python' 'true')
    $(& $map $out 'C:\pv-out' 'false')
  </MappedFolders>
  <LogonCommand><Command>powershell -NoProfile -ExecutionPolicy Bypass -File C:\pv\tools\sandbox_tests.ps1 -Inside</Command></LogonCommand>
</Configuration>
"@ | Set-Content $wsb -Encoding UTF8

Write-Host 'Starting Windows Sandbox; keep its window open (it can stay in the background).'
Start-Process $wsb
$deadline = (Get-Date).AddMinutes(5)
while (-not (Test-Path (Join-Path $out 'done')) -and (Get-Date) -lt $deadline) { Start-Sleep 2 }
$finished = Test-Path (Join-Path $out 'done')
if (-not $finished) { Get-Process WindowsSandbox* -ErrorAction SilentlyContinue | Stop-Process -Force }

$failed = -not $finished
foreach ($t in $tests) {
    $codeFile = Join-Path $out "$t.code"
    $code = if (Test-Path $codeFile) { [int](Get-Content $codeFile) } else { -1 }
    $status = if ($code -eq 0) { 'Passed' } elseif ($code -eq 77) { 'Skipped' } else { $failed = $true; "Failed ($code)" }
    Write-Host "${t}: $status"
    if ($code -ne 0 -and (Test-Path (Join-Path $out "$t.log"))) { Get-Content (Join-Path $out "$t.log") -Encoding UTF8 }
}
if (-not $finished) { Write-Host 'Timed out waiting for the sandbox.' }
exit [int]$failed
