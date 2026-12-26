[CmdletBinding()]
param(
    [switch]$Installer,
    [switch]$TestWidget,
    [switch]$TestViewer,
    [switch]$TestVirtual,
    [ValidateRange(0,3600)][int]$SoakSeconds = 0,
    [string]$UiChecks,
    [string]$OutputDirectory
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$dist = if ($OutputDirectory) { [IO.Path]::GetFullPath($OutputDirectory) } else { Join-Path $root 'dist\native' }
$bin = Join-Path $dist 'win-x64'
$exe = Join-Path $bin 'MultiAudioNouva.exe'
$checks = @{
    Test = $true; OutputDirectory = $bin; TestWidget = $TestWidget; TestViewer = $TestViewer
    TestVirtual = $TestVirtual; SoakSeconds = $SoakSeconds; UiChecks = $UiChecks
}
$art = Join-Path ([IO.Path]::GetTempPath()) ("Nouva-art-" + [guid]::NewGuid().ToString('N'))
if ($Installer) { $checks.InstallerAssets = $art }
try {
    & (Join-Path $PSScriptRoot 'build-native.ps1') @checks
    $version = (Get-Item -LiteralPath $exe).VersionInfo.ProductVersion
    if ($version -notmatch '^\d+\.\d+\.\d+$') { throw 'Unexpected resource version.' }
    $zip = Join-Path $dist "MultiAudioNouva-$version-win-x64-portable.zip"
    $staging = Join-Path $dist ("nouva-" + [guid]::NewGuid().ToString('N') + '.tmp')
    Add-Type -AssemblyName System.IO.Compression
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    try {
        $archive = [IO.Compression.ZipFile]::Open($staging, [IO.Compression.ZipArchiveMode]::Create)
        try {
            [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive,$exe,'MultiAudioNouva.exe') | Out-Null
        } finally { $archive.Dispose() }
        $verify = [IO.Compression.ZipFile]::OpenRead($staging)
        try {
            if ($verify.Entries.Count -ne 1 -or $verify.Entries[0].FullName -cne 'MultiAudioNouva.exe') {
                throw 'Unexpected native ZIP contents.'
            }
            $entry = $verify.Entries[0].Open()
            try { $stored = (Get-FileHash -Algorithm SHA256 -InputStream $entry).Hash }
            finally { $entry.Dispose() }
            if ($stored -ne (Get-FileHash -Algorithm SHA256 -LiteralPath $exe).Hash) {
                throw 'Archived executable differs from the built executable.'
            }
        } finally { $verify.Dispose() }
        if (Test-Path -LiteralPath $zip) {
            # A PowerShell $null becomes the empty backup filename on this overload.
            [IO.File]::Replace($staging,$zip,[System.Management.Automation.Language.NullString]::Value)
        }
        else { [IO.File]::Move($staging,$zip) }
    } finally {
        if (Test-Path -LiteralPath $staging -PathType Leaf) { Remove-Item -LiteralPath $staging -Force }
    }
    Write-Host "Verified portable archive $zip"
    $files = @($zip)
    if ($Installer) {
        $compiler = Get-Command ISCC.exe -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty Source
        if (-not $compiler) {
            $compiler = @(
                (Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Inno Setup 6\ISCC.exe'),
                (Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe')
            ) | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
        }
        if (-not $compiler) { throw 'Inno Setup 6 is only needed for -Installer. The portable app is ready.' }
        & $compiler '/Q' "/DAppVersion=$version" "/DBinary=$exe" "/DArt=$art" "/DOutFolder=$dist" (Join-Path $root 'packaging\NouvaNative.iss')
        if ($LASTEXITCODE) { throw 'Native installer compilation failed.' }
        $setup = Join-Path $dist "MultiAudioNouva-$version-win-x64-setup.exe"
        if (-not (Test-Path -LiteralPath $setup -PathType Leaf)) { throw 'Installer binary missing.' }
        Write-Host "Built $setup"
        $files += $setup
    }
    $sums = foreach ($file in $files) {
        (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant() + '  ' + [IO.Path]::GetFileName($file)
    }
    $manifest = Join-Path $dist "MultiAudioNouva-$version-SHA256SUMS.txt"
    [IO.File]::WriteAllLines($manifest,[string[]]$sums,[Text.Encoding]::ASCII)
    Write-Host "Checksums $manifest"
} finally {
    if ($Installer -and (Test-Path -LiteralPath $art -PathType Container)) {
        $dir = Get-Item -LiteralPath $art
        if ($dir.FullName -eq $art -and $dir.Name -match '^Nouva-art-[0-9a-f]{32}$' -and
            -not $dir.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint)) {
            foreach ($name in 'mark.bmp','setup.bmp','nouva.ico') {
                $item = Join-Path $art $name
                if (Test-Path -LiteralPath $item -PathType Leaf) { Remove-Item -LiteralPath $item -Force }
            }
            if (-not (Get-ChildItem -LiteralPath $art -Force)) { Remove-Item -LiteralPath $art }
        }
    }
}
