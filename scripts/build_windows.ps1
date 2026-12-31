# Builds and tests with Visual Studio on Windows.
#
#   powershell -ExecutionPolicy Bypass -File scripts\build_windows.ps1 [-Studio 2022|2026] [-Configuration Release|Debug] [-Clips DIR] [-Package]
#
#   -Clips    folder with the clips of tests\make_media.sh (made on Linux or with Git Bash): runs the tests
#   -Package  collects the finished program in dist\XvMediaEditor-win64 and as a .zip
param([string]$Studio = '2022', [string]$Configuration = 'Release', [string]$Clips = '', [switch]$Package, [switch]$SkipBuild)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$root = Split-Path -Parent $PSScriptRoot
$range = if ($Studio -eq '2026') { '[18.0,19.0)' } else { '[17.0,18.0)' }
$out = "$root\out\vs$Studio\$Configuration"

if (-not $SkipBuild) {
    $msbuild = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -version $range -products * -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\amd64\MSBuild.exe' | Select-Object -First 1
    if (-not $msbuild) { throw "Visual Studio $Studio was not found" }
    & $msbuild "$root\XvMediaEditor_vs$Studio.sln" /m /nologo /v:minimal /p:Configuration=$Configuration /p:Platform=x64
    if ($LASTEXITCODE) { exit 1 }
}

$failed = @()
if ($Clips) {
    $env:QT_QPA_PLATFORM = 'offscreen'
    $env:XV_TEST_MEDIA = $Clips
    $cases = @(& "$out\test_media.exe") | ForEach-Object { , @('test_media', $_) }
    $cases += 'loading', 'archive', 'crop', 'editAndConvert', 'merging', 'formats', 'ownPresets', 'encodings', 'rawVideo', 'recording', 'listening', 'capturing', 'stopping' | ForEach-Object { , @('test_app', $_) }
    $logs = "$out\test-logs"
    New-Item -ItemType Directory -Force $logs | Out-Null
    $waiting = [Collections.Queue]::new($cases)
    $running = @()
    while ($waiting.Count -or $running.Count) {
        while ($waiting.Count -and $running.Count -lt 5) {
            $exe, $case = $waiting.Dequeue()
            $arguments = if ($exe -eq 'test_media') { @($case, "`"$Clips`"") } else { @($case) }
            $p = Start-Process "$out\$exe.exe" $arguments -PassThru -NoNewWindow -RedirectStandardOutput "$logs\$exe-$case.txt" -RedirectStandardError "$logs\$exe-$case.err.txt"
            $null = $p.Handle # otherwise the exit code is lost
            $running += [pscustomobject]@{ Process = $p; Name = "$exe $case"; Log = "$logs\$exe-$case.txt"; Start = Get-Date }
        }
        Start-Sleep -Milliseconds 200
        foreach ($r in @($running)) {
            if (-not $r.Process.HasExited) {
                if (((Get-Date) - $r.Start).TotalSeconds -lt 240) { continue }
                $r.Process.Kill(); $r.Process.WaitForExit()
            }
            $running = @($running | Where-Object { $_ -ne $r })
            $seconds = [int]((Get-Date) - $r.Start).TotalSeconds
            if ($r.Process.ExitCode -eq 0) { "passed  $($r.Name)  ${seconds}s" }
            else { "FAILED  $($r.Name)  ${seconds}s  ($($r.Process.ExitCode))"; $failed += $r.Name; Get-Content $r.Log | Select-String 'test_media.cpp|FAIL|Loc:|Actual|Expected' | Select-Object -First 12 }
        }
    }
    if ($failed) { "$($failed.Count) tests failed" } else { 'All tests passed' }
}

if ($Package -and -not $failed) {
    $dist = "$root\dist\XvMediaEditor-win64"
    if (Test-Path $dist) { Remove-Item -Recurse -Force $dist }
    New-Item -ItemType Directory -Force $dist | Out-Null
    # Without the tests and what only they need
    robocopy $out $dist /E /XF *.pdb *.lib *.exp *.ilk test_*.exe *.recipe qoffscreen*.dll Qt6Test.dll Qt6Network.dll /XD test-logs generic networkinformation tls /NFL /NDL /NJH /NJS | Out-Null
    # The runtime of Visual C++, so that nothing has to be installed
    $redist = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -version $range -products * -find 'VC\Redist\MSVC\*\x64\Microsoft.VC*.CRT' | Select-Object -Last 1
    if ($redist) { Copy-Item "$redist\*.dll" $dist } else { 'The Visual C++ runtime was not found: the other PC needs it' }
    Compress-Archive -Path $dist -DestinationPath "$dist.zip" -Force
    "Ready: $dist.zip ($([int]((Get-Item "$dist.zip").Length / 1MB)) MB)"
}
exit $failed.Count
