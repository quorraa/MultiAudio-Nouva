[CmdletBinding()]
param(
    [switch]$Test,
    [switch]$TestsOnly,
    [switch]$TestVirtual,
    [ValidateRange(0,3600)][int]$SoakSeconds = 0,
    [string]$SpeakerLoadProfile,
    [ValidateRange(10,120)][int]$LoadStageSeconds = 45,
    [switch]$TestViewer,
    [switch]$TestWidget,
    [string]$UiChecks,
    [string]$InstallerAssets,
    [switch]$DebugBuild,
    [string]$OutputDirectory
)
$ErrorActionPreference = 'Stop'
if ($SoakSeconds -and -not $TestVirtual) { throw 'Specify -TestVirtual to run a muted virtual playback soak.' }
if ($TestsOnly -and $TestWidget) { throw 'The tray test needs an application build. Omit -TestsOnly.' }
if ($SpeakerLoadProfile) {
    $SpeakerLoadProfile = (Resolve-Path -LiteralPath $SpeakerLoadProfile).ProviderPath
    if (-not (Test-Path -LiteralPath $SpeakerLoadProfile -PathType Leaf)) { throw 'Specify a saved Nouva profile.' }
} elseif ($PSBoundParameters.ContainsKey('LoadStageSeconds')) {
    throw 'Supply -SpeakerLoadProfile for a load test.'
}
$root = Split-Path -Parent $PSScriptRoot
$src = Join-Path $root 'native\src'
if (-not $OutputDirectory) { $OutputDirectory = Join-Path $root 'dist\native\win-x64' }
$dest = [IO.Path]::GetFullPath($OutputDirectory)
$work = Join-Path ([IO.Path]::GetTempPath()) ('Nouva-build-' + [guid]::NewGuid().ToString('N'))
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere)) { throw 'Install Visual Studio C++ Build Tools with the Desktop development with C++ workload.' }
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'MSVC x64 tools were not found.' }
$version = (Get-Content -LiteralPath (Join-Path $vs 'VC\Auxiliary\Build\Microsoft.VCToolsVersion.default.txt') -Raw).Trim()
$vc = Join-Path $vs "VC\Tools\MSVC\$version"
$compiler = Join-Path $vc 'bin\Hostx64\x64'
$kits = (Get-ItemProperty -Path 'HKLM:\SOFTWARE\Microsoft\Windows Kits\Installed Roots').KitsRoot10
$sdk = Get-ChildItem -LiteralPath (Join-Path $kits 'Include') -Directory |
    Where-Object { $_.Name -like '10.*' -and (Test-Path -LiteralPath (Join-Path $_.FullName 'cppwinrt\winrt\Windows.Graphics.Capture.h')) } |
    Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
if (-not $sdk -or [version]$sdk.Name -lt [version]'10.0.19041.0') { throw 'Windows SDK 10.0.19041 or later with C++/WinRT headers is required.' }
$sdkBin = Join-Path $kits "bin\$($sdk.Name)\x64"
$sdkLib = Join-Path $kits "Lib\$($sdk.Name)"
$original = @{ INCLUDE = $env:INCLUDE; LIB = $env:LIB; PATH = $env:PATH }
[IO.Directory]::CreateDirectory($work) | Out-Null
[IO.Directory]::CreateDirectory($dest) | Out-Null
Push-Location -LiteralPath $work
try {
    $env:INCLUDE = (Join-Path $vc 'include') + ';' + (('ucrt','shared','um','winrt','cppwinrt' | ForEach-Object { Join-Path $sdk.FullName $_ }) -join ';')
    $env:LIB = "$vc\lib\x64;$sdkLib\ucrt\x64;$sdkLib\um\x64"
    $env:PATH = "$compiler;$sdkBin;$env:PATH"
    $flags = @('/nologo','/std:c++20','/permissive-','/Zc:__cplusplus','/utf-8','/EHsc','/MT','/W4',
        '/external:anglebrackets','/external:W0','/MP4','/DUNICODE','/D_UNICODE','/D_WIN32_WINNT=0x0A00',
        '/DWIN32_LEAN_AND_MEAN','/DNOMINMAX',"/I$src",'/guard:cf')
    if ($DebugBuild) { $flags += @('/Od','/Zi') } else { $flags += @('/O2','/DNDEBUG','/Gy') }
    $libs = @('ole32.lib','user32.lib','kernel32.lib','gdi32.lib','shell32.lib','uuid.lib',
        'windowsapp.lib','avrt.lib','propsys.lib','d2d1.lib','dwrite.lib','dwmapi.lib','oleaut32.lib','shcore.lib',
        'd3d11.lib','dxgi.lib','windowscodecs.lib','comctl32.lib','oleacc.lib')
    $link = @('/link','/INCREMENTAL:NO','/OPT:REF','/OPT:ICF','/DYNAMICBASE','/NXCOMPAT','/GUARD:CF')
    if ($DebugBuild) { $link += '/DEBUG' }
    $shared = @("$src\dsp.cpp","$src\settings.cpp","$src\audio.cpp")
    if (-not $TestsOnly) { $shared += "$src\viewer.cpp" }
    if (-not $TestsOnly -or $UiChecks) { $shared += "$src\surface.cpp" }
    if (-not $TestsOnly) { $shared += "$src\widget.cpp" }
    & "$compiler\cl.exe" @flags /c @shared
    if ($LASTEXITCODE) { throw 'Native compilation failed.' }
    if ($Test -or $TestsOnly -or $TestVirtual) {
        & "$compiler\cl.exe" @flags "$root\native\tests\tests.cpp" dsp.obj settings.obj audio.obj @libs '/Fe:tests.exe' @link '/SUBSYSTEM:CONSOLE'
        if ($LASTEXITCODE) { throw 'Test compilation failed.' }
        if ($TestVirtual) { & .\tests.exe --virtual $SoakSeconds } else { & .\tests.exe }
        if ($LASTEXITCODE) { throw 'Native tests failed.' }
    }
    if ($SpeakerLoadProfile) {
        & "$compiler\cl.exe" @flags "$root\native\tests\speaker-load.cpp" dsp.obj settings.obj audio.obj @libs '/Fe:speaker-load.exe' @link '/SUBSYSTEM:CONSOLE'
        if ($LASTEXITCODE) { throw 'Speaker load test compilation failed.' }
        & .\speaker-load.exe $SpeakerLoadProfile $LoadStageSeconds
        if ($LASTEXITCODE) { throw 'Speaker load test failed. Check the per-stage readings.' }
    }
    if ($UiChecks) {
        & "$compiler\cl.exe" @flags "$root\native\tests\surfaces.cpp" dsp.obj settings.obj surface.obj @libs '/Fe:surface-test.exe' @link '/SUBSYSTEM:CONSOLE'
        if ($LASTEXITCODE) { throw 'Widget test compilation failed.' }
        & .\surface-test.exe $UiChecks
        if ($LASTEXITCODE) { throw 'Widget tests failed.' }
    }
    if ($TestViewer) {
        & "$compiler\cl.exe" @flags '/DNOUVA_VIEWER_TEST' /c "$src\viewer.cpp" '/Fo:viewer-test.obj'
        if ($LASTEXITCODE) { throw 'Test viewer compilation failed.' }
        & "$compiler\cl.exe" @flags '/DNOUVA_VIEWER_TEST' "$root\native\tests\video.cpp" dsp.obj settings.obj viewer-test.obj @libs '/Fe:video-test.exe' @link '/SUBSYSTEM:CONSOLE'
        if ($LASTEXITCODE) { throw 'Viewer test compilation failed.' }
        & .\video-test.exe
        if ($LASTEXITCODE) { throw 'Viewer capture test failed.' }
    }
    if (-not $TestsOnly) {
        & "$compiler\cl.exe" @flags "$root\native\tools\icon.cpp" '/Fe:icon.exe'
        if ($LASTEXITCODE) { throw 'Icon builder compilation failed.' }
        if ($InstallerAssets) {
            if (-not [IO.Path]::IsPathRooted($InstallerAssets)) { throw 'Use an absolute installer staging directory.' }
            & .\icon.exe --installer
            if ($LASTEXITCODE) { throw 'Installer artwork generation failed.' }
            [IO.Directory]::CreateDirectory($InstallerAssets) | Out-Null
            Copy-Item -LiteralPath .\nouva.ico,.\mark.bmp,.\setup.bmp -Destination $InstallerAssets
        } else { & .\icon.exe }
        if ($LASTEXITCODE) { throw 'Icon generation failed.' }
        & "$sdkBin\rc.exe" /nologo "/I$src" /fo app.res "$src\app.rc"
        if ($LASTEXITCODE) { throw 'Resource compilation failed.' }
        & "$compiler\cl.exe" @flags "$src\main.cpp" dsp.obj settings.obj audio.obj widget.obj surface.obj viewer.obj app.res @libs '/Fe:MultiAudioNouva.exe' @link '/SUBSYSTEM:WINDOWS' '/MANIFEST:NO'
        if ($LASTEXITCODE) { throw 'App link failed.' }
        $deps = (& "$compiler\dumpbin.exe" /nologo /dependents .\MultiAudioNouva.exe) -join [Environment]::NewLine
        $imports = @([regex]::Matches($deps,'(?im)^\s*([^\s]+\.dll)\s*$') |
            ForEach-Object { $_.Groups[1].Value })
        $system = '^(?:(?:api|ext)-ms-win-(?:core|shcore|shell|rtcore)-[\w-]+|ole32|oleaut32|oleacc|combase|comctl32|user32|kernel32|gdi32|shell32|d2d1|dwrite|d3d11|dxgi|avrt|dwmapi|shcore|propsys|windowscodecs|advapi32|ntdll)\.dll$'
        $unexpected = @($imports | Where-Object { $_ -notmatch $system })
        if ($LASTEXITCODE -or -not $imports -or $unexpected) { throw "Check native Windows imports. $deps" }
        Write-Host "Verified $($imports.Count) Windows DLL imports."
        if ($TestWidget) {
            & "$compiler\cl.exe" @flags "$root\native\tests\widget.cpp" dsp.obj settings.obj @libs '/Fo:widget-test.obj' '/Fe:widget-test.exe' @link '/SUBSYSTEM:CONSOLE'
            if ($LASTEXITCODE) { throw 'Tray test compilation failed.' }
            & .\widget-test.exe (Join-Path $work 'MultiAudioNouva.exe')
            if ($LASTEXITCODE) { throw 'Tray interaction test failed.' }
        }
        Copy-Item -LiteralPath .\MultiAudioNouva.exe -Destination $dest -Force
        if ($DebugBuild) { Copy-Item -LiteralPath .\MultiAudioNouva.pdb -Destination $dest -Force }
        Write-Host "Built $dest\MultiAudioNouva.exe"
    }
} finally {
    Pop-Location
    $env:INCLUDE = $original.INCLUDE
    $env:LIB = $original.LIB
    $env:PATH = $original.PATH
    $resolved = (Resolve-Path -LiteralPath $work).Path
    if ((Split-Path -Parent $resolved) -eq [IO.Path]::GetTempPath().TrimEnd('\') -and
        (Split-Path -Leaf $resolved) -match '^Nouva-build-[0-9a-f]{32}$' -and
        -not (Get-Item -LiteralPath $resolved).Attributes.HasFlag([IO.FileAttributes]::ReparsePoint)) {
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
