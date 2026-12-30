$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$testDir = Join-Path $root 'build\tests'
$unit = Join-Path $testDir 'FrameUnlockTests.exe'
$smoke = Join-Path $testDir 'InjectSmokeTest.exe'

if (-not (Test-Path -LiteralPath $unit) -or -not (Test-Path -LiteralPath $smoke)) {
    throw 'Test binaries are missing. Run build.bat first.'
}

Write-Host '=== Unit tests and installed-game signature verification ==='
$runtimeTestDir = Join-Path $testDir 'runtime-path-test'
if (Test-Path -LiteralPath $runtimeTestDir) {
    Remove-Item -LiteralPath $runtimeTestDir -Recurse -Force
}
& $unit
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host ''
Write-Host '=== Offline injection + hook lifecycle test (fog suppression enabled) ==='
$config = "[Frame]`r`nFps=144`r`nDisableVSync=1`r`n`r`n[Visual]`r`nDisableFog=1`r`n"
Set-Content -LiteralPath (Join-Path $testDir 'FrameUnlock.ini') -Value $config -Encoding ascii
Remove-Item -LiteralPath (Join-Path $testDir 'FrameUnlock.log') -ErrorAction SilentlyContinue
$result = Join-Path $testDir 'result.txt'

& $smoke (Join-Path $testDir 'TestTarget.exe') (Join-Path $testDir 'FrameUnlockCoreTest.dll') $testDir $result
$smokeCode = $LASTEXITCODE

Write-Host ''
Write-Host '=== Test DLL log ==='
$logPath = Join-Path $testDir 'FrameUnlock.log'
if (Test-Path -LiteralPath $logPath) {
    Get-Content -LiteralPath $logPath -Encoding utf8
} else {
    Write-Host '(no log produced)'
}

if ($smokeCode -ne 0) { exit $smokeCode }

Write-Host ''
Write-Host '=== Offline injection + hook lifecycle test (fog suppression disabled) ==='
$config = "[Frame]`r`nFps=144`r`nDisableVSync=1`r`n`r`n[Visual]`r`nDisableFog=0`r`n"
Set-Content -LiteralPath (Join-Path $testDir 'FrameUnlock.ini') -Value $config -Encoding ascii
Remove-Item -LiteralPath (Join-Path $testDir 'FrameUnlock.log') -ErrorAction SilentlyContinue
& $smoke (Join-Path $testDir 'TestTarget.exe') (Join-Path $testDir 'FrameUnlockCoreTest.dll') $testDir $result --fog-off
$smokeOffCode = $LASTEXITCODE

Write-Host ''
Write-Host '=== Test DLL log (fog-off run) ==='
if (Test-Path -LiteralPath $logPath) {
    Get-Content -LiteralPath $logPath -Encoding utf8
} else {
    Write-Host '(no log produced)'
}
exit $smokeOffCode
