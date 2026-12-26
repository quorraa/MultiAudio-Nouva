[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Setup,
    [Parameter(Mandatory)][string]$Portable,
    [string]$PreviousSetup
)
$ErrorActionPreference = 'Stop'
$setupFile = (Resolve-Path -LiteralPath $Setup).ProviderPath
$zipFile = (Resolve-Path -LiteralPath $Portable).ProviderPath
$key = 'Microsoft\Windows\CurrentVersion\Uninstall\{2054D29F-CA6F-42A2-860B-4BFAFEA5FB52}_is1'
$hives = 'HKCU:\Software','HKLM:\Software','HKCU:\Software\WOW6432Node','HKLM:\Software\WOW6432Node'
function Get-NouvaRegistrations {
    foreach ($hive in $hives) {
        if (Test-Path -LiteralPath "$hive\$key") { Get-ItemProperty -LiteralPath "$hive\$key" }
    }
}
if (Get-NouvaRegistrations) { throw 'Use a Windows account without an existing native installation.' }
$temp = [IO.Path]::GetTempPath().TrimEnd('\')
$group = 'Nouva-install-' + [guid]::NewGuid().ToString('N')
$folder = Join-Path $temp $group
# With the program-group page disabled, Inno always uses DefaultGroupName.
# Require the normal group to be absent before creating any shortcut.
$links = Join-Path ([Environment]::GetFolderPath('Programs')) 'MultiAudio Nouva'
$oldLink = Join-Path ([Environment]::GetFolderPath('Programs')) 'MultiAudio Nouva Native.lnk'
if ($PreviousSetup) {
    $previousFile = (Resolve-Path -LiteralPath $PreviousSetup).ProviderPath
    if (Test-Path -LiteralPath $oldLink) { throw 'Existing native shortcut. Run the upgrade check in a clean Windows account.' }
}
$install = Join-Path $folder 'Program files'
$exe = Join-Path $install 'MultiAudioNouva.exe'
$config = Join-Path $folder 'profile\settings.json'
$extracted = Join-Path $folder 'Extracted'
$uninstaller = Join-Path $install 'unins000.exe'
$root = Split-Path -Parent $PSScriptRoot
if ((Test-Path -LiteralPath $folder) -or (Test-Path -LiteralPath $links)) { throw 'Test directory already exists.' }
[IO.Directory]::CreateDirectory($folder) | Out-Null

function Invoke-NouvaInstaller([string]$Program,[string]$Arguments) {
    $process = Start-Process -FilePath $Program -ArgumentList $Arguments -WindowStyle Hidden -PassThru
    if (-not $process.WaitForExit(90000) -or $process.ExitCode -ne 0) {
        throw "Installer failed or timed out. Inspect logs in $folder"
    }
}
function Test-NouvaLaunch([string]$Program,[string]$Profile) {
    $instance = Start-Process -FilePath $Program -ArgumentList "--tray --config ""$Profile""" -WindowStyle Hidden -PassThru
    try {
        for ($n=0; $n -lt 150 -and -not $instance.HasExited; $n++) {
            if ((Test-Path -LiteralPath $Profile -PathType Leaf) -and (Test-Path -LiteralPath "$Profile.session.log")) { break }
            Start-Sleep -Milliseconds 100
        }
        if ($instance.HasExited -or -not (Test-Path -LiteralPath $Profile) -or
            -not (Get-Content -Raw -LiteralPath $Profile | ConvertFrom-Json).SetupPending) {
            throw 'Fresh launch did not enter the setup flow.'
        }
    } finally {
        if (-not $instance.HasExited) { Invoke-NouvaInstaller $Program "--quit --config ""$Profile""" }
        if (-not $instance.WaitForExit(7000)) { throw "Disposable tray process still running. Inspect $folder" }
    }
    $log = Get-Content -Raw -LiteralPath "$Profile.session.log"
    if ($log -notmatch 'Quit\.' -or $log -match 'Playback requested\.') { throw 'Unexpected first-launch activity.' }
}
function Assert-NouvaInstall {
    $records = @(Get-NouvaRegistrations)
    if ($records.Count -ne 1 -or $records[0].InstallLocation.TrimEnd('\') -ne $install -or
        -not (Test-Path -LiteralPath $uninstaller -PathType Leaf)) { throw "Unexpected registered installation. Inspect $folder" }
    foreach ($target in $install,$folder,$uninstaller) {
        $item = Get-Item -LiteralPath $target
        if ($item.FullName -ne $target -or $item.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint)) {
            throw "Unexpected installation path $target"
        }
    }
}
$options = '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP- /TASKS="" /MERGETASKS="!startup,!desktopicon"'
$argsForSetup = "$options /DIR=""$install"""
$clean = $false
try {
    Expand-Archive -LiteralPath $zipFile -DestinationPath $extracted
    $single = Join-Path $extracted 'MultiAudioNouva.exe'
    if (@(Get-ChildItem -LiteralPath $extracted -Force).Count -ne 1 -or -not (Test-Path -LiteralPath $single)) {
        throw 'Expected exactly one portable executable.'
    }
    Test-NouvaLaunch $single (Join-Path $folder 'portable profile\settings.json')
    Write-Host 'PASS Extracted portable app, pending setup, no autoplay and clean shutdown'
    if ($PreviousSetup) {
        Invoke-NouvaInstaller $previousFile "$argsForSetup /LOG=""$folder\previous.log"""
        Assert-NouvaInstall
        $priorVersion = (Get-Item -LiteralPath $exe).VersionInfo.ProductVersion
        if ([version]$priorVersion -ge [version](Get-Item -LiteralPath $single).VersionInfo.ProductVersion) {
            throw 'Expected a previous native version.'
        }
        if ([version]$priorVersion -lt [version]'1.1.0') {
            if (-not (Test-Path -LiteralPath $oldLink)) { throw 'Previous shortcut missing.' }
        } else {
            if (-not (Test-Path -LiteralPath "$links\MultiAudio Nouva.lnk")) { throw 'Previous Start menu group missing.' }
            Test-NouvaLaunch $exe $config
            $priorSettings = (Get-FileHash -LiteralPath $config).Hash
        }
    }
    foreach ($pass in 'install','upgrade') {
        Invoke-NouvaInstaller $setupFile "$argsForSetup /LOG=""$folder\$pass.log"""
        Assert-NouvaInstall
        if ((Get-FileHash -LiteralPath $exe).Hash -ne (Get-FileHash -LiteralPath $single).Hash -or
            (Get-FileHash -LiteralPath "$install\FirstSteps.html").Hash -ne
                (Get-FileHash -LiteralPath "$root\packaging\FirstSteps.html").Hash) { throw 'Installed file mismatch.' }
        $shell = New-Object -ComObject WScript.Shell
        foreach ($name in 'MultiAudio Nouva','Nouva setup guide','Nouva first steps') {
            $link = Join-Path $links "$name.lnk"
            if (-not (Test-Path -LiteralPath $link -PathType Leaf)) { throw "Missing $name shortcut" }
            $shortcut = $shell.CreateShortcut($link)
            $expected = if ($name -eq 'Nouva first steps') { "$install\FirstSteps.html" } else { $exe }
            if ($shortcut.TargetPath -ne $expected -or
                ($name -eq 'Nouva setup guide' -and $shortcut.Arguments -ne '--setup')) { throw "Incorrect $name shortcut" }
        }
        if ($pass -eq 'install') {
            if ($PreviousSetup) {
                if (Test-Path -LiteralPath $oldLink) { throw 'Previous Start menu shortcut was not migrated.' }
                if ([version]$priorVersion -ge [version]'1.1.0' -and
                    (Get-FileHash -LiteralPath $config).Hash -ne $priorSettings) { throw 'Update modified the previous profile.' }
                Write-Host "PASS In-place update from $priorVersion and Start menu migration"
            }
            Test-NouvaLaunch $exe $config
            $saved = (Get-FileHash -LiteralPath $config).Hash
        } elseif ((Get-FileHash -LiteralPath $config).Hash -ne $saved) { throw 'Upgrade modified the profile.' }
        Write-Host "PASS $pass with matching executable, offline guide, three Start shortcuts and isolated profile"
    }
    $clean = $true
} finally {
    if ((Test-Path -LiteralPath $uninstaller -PathType Leaf) -and (Get-NouvaRegistrations)) {
        Assert-NouvaInstall
        Invoke-NouvaInstaller $uninstaller "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /LOG=""$folder\uninstall.log"""
        # Inno's temporary helper finishes cleanup after the original uninstaller exits.
        for ($n=0; $n -lt 100; $n++) {
            if (-not (Test-Path -LiteralPath $uninstaller)) {
                try {
                    $log = [IO.File]::Open("$folder\uninstall.log",'Open','Read','None')
                    $log.Dispose()
                    break
                } catch [IO.IOException] { }
            }
            Start-Sleep -Milliseconds 100
        }
        if ($n -eq 100) { throw "Uninstaller is still cleaning up. Inspect $folder" }
        if ((Get-NouvaRegistrations) -or (Test-Path -LiteralPath $exe) -or
            (Test-Path -LiteralPath "$install\FirstSteps.html") -or (Test-Path -LiteralPath $links)) {
            throw "Uninstall left registered files or links. Inspect $folder"
        }
    }
    if ($clean) {
        if ((Get-FileHash -LiteralPath $config).Hash -ne $saved) { throw 'Uninstall modified the profile.' }
        Write-Host 'PASS Uninstall removed program, guide, Start menu and registration, keeping profile intact'
        $dir = Get-Item -LiteralPath $folder
        if ($dir.Parent.FullName -ne $temp -or $dir.FullName -ne $folder -or $group -notmatch '^Nouva-install-[a-f0-9]{32}$' -or
            $dir.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint) -or
            (Get-ChildItem -LiteralPath $folder -Force -Recurse -Attributes ReparsePoint)) { throw 'Unexpected scratch tree.' }
        Remove-Item -LiteralPath $dir.FullName -Recurse -Force
    } else { Write-Warning "Inspect test logs in $folder" }
}
