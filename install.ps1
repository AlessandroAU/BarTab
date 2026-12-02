# Installs the latest BarTab release for the current user, or removes it.
#
#   irm https://github.com/AlessandroAU/BarTab/releases/latest/download/install.ps1 | iex
#
# To pass options, run it as a script block:
#
#   & ([scriptblock]::Create((irm https://github.com/AlessandroAU/BarTab/releases/latest/download/install.ps1))) -Uninstall
#
# or set the matching environment variable first ($env:BARTAB_UNINSTALL = 1).
#
#   -Uninstall        BARTAB_UNINSTALL=1         Remove BarTab; settings are kept.
#   -NoStartAtLogin   BARTAB_NO_START_AT_LOGIN=1 Do not start BarTab when you sign in.
#   -NoLaunch         BARTAB_NO_LAUNCH=1         Do not start BarTab after installing.
#   -Version 0.4.0    BARTAB_VERSION=0.4.0       Install that release, not the latest.
#   -InstallDir PATH  BARTAB_INSTALL_DIR         Install there, not %LOCALAPPDATA%\Programs\BarTab.
#                     BARTAB_DOWNLOAD_BASE       Fetch the release files from this URL or folder.
#
# Everything runs inside one function called on the last line, so a download
# cut short runs nothing, and nothing it sets leaks into your session.
param(
    [switch]$Uninstall,
    [switch]$NoStartAtLogin,
    [switch]$NoLaunch,
    [string]$Version,
    [string]$InstallDir
)

function Invoke-BarTabInstaller {
    param([bool]$Uninstall, [bool]$NoStartAtLogin, [bool]$NoLaunch, [string]$Version, [string]$InstallDir)
    $ErrorActionPreference = 'Stop'
    # Windows PowerShell's progress bar slows downloads to a crawl.
    $ProgressPreference = 'SilentlyContinue'

    $repository = 'https://github.com/AlessandroAU/BarTab'
    $asset = 'BarTab-windows-x64'
    $directory = if ($InstallDir) { $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($InstallDir).TrimEnd('\') }
                 else { Join-Path $env:LOCALAPPDATA 'Programs\BarTab' }
    $exe = Join-Path $directory 'BarTab.exe'
    $shortcut = Join-Path ([Environment]::GetFolderPath('Programs')) 'BarTab.lnk'
    $uninstallKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\BarTab'
    $runKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'

    function Test-Installed([string]$Path) {
        $Path -and $Path.StartsWith("$directory\", [StringComparison]::OrdinalIgnoreCase)
    }
    # What runs from the install folder, which cannot be replaced or removed
    # while it runs. -Anywhere adds a BarTab started from elsewhere, or an old
    # UsageTracker, since only one can run at a time. -Grace first gives a copy
    # that is quitting (after its menu's Uninstall) a moment to finish.
    function Stop-BarTab([switch]$Anywhere, [switch]$Grace) {
        $running = @(Get-Process -Name BarTab, BarTabDashboard, UsageTracker -ErrorAction SilentlyContinue |
                     Where-Object { (Test-Installed $_.Path) -or ($Anywhere -and $_.ProcessName -ne 'BarTabDashboard') })
        if ($running.Count -eq 0) { return }
        if ($Grace) { $running | Wait-Process -Timeout 5 -ErrorAction SilentlyContinue }
        $running = @($running | Where-Object { -not $_.HasExited })
        if ($running.Count -eq 0) { return }
        Write-Host 'Stopping the running BarTab...'
        $running | Stop-Process -Force -ErrorAction SilentlyContinue
        $running | Wait-Process -Timeout 10 -ErrorAction SilentlyContinue
    }
    # Folders holding another copy: an unzipped release, or one from when the
    # app was called UsageTracker, found by its login entry or because it runs.
    # The install stops them and takes over the login entry; their files stay.
    function Get-OtherCopies {
        $paths = @(Get-Process -Name BarTab, UsageTracker -ErrorAction SilentlyContinue | ForEach-Object { $_.Path })
        foreach ($name in 'BarTab', 'UsageTracker') {
            $command = (Get-ItemProperty -Path $runKey -Name $name -ErrorAction SilentlyContinue).$name
            if ($command -match '^\s*"([^"]+)"') { $paths += $Matches[1] } elseif ($command) { $paths += $command.Trim() }
        }
        @($paths | Where-Object { $_ -and -not (Test-Installed $_) -and (Test-Path -LiteralPath $_ -PathType Leaf) } |
          ForEach-Object { Split-Path -Parent ([IO.Path]::GetFullPath($_)) } | Sort-Object -Unique)
    }
    # Runs BarTab with one argument; its exit code. A release from before the
    # argument existed would start the app instead, so it gets 15 seconds.
    function Invoke-BarTab([string]$Argument) {
        $process = Start-Process -FilePath $exe -ArgumentList $Argument -PassThru
        if ($process.WaitForExit(15000)) { return $process.ExitCode }
        $process | Stop-Process -Force -ErrorAction SilentlyContinue
        return -1
    }

    if ($Uninstall) {
        Stop-BarTab -Grace
        $removed = $false
        if (Test-Path $exe) { $removed = (Invoke-BarTab '--no-start-at-login') -eq 0 }
        if (-not $removed) {
            # No working executable to ask: remove what it would have.
            Remove-ItemProperty -Path $runKey -Name BarTab -ErrorAction SilentlyContinue
            Remove-ItemProperty -Path 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run' -Name BarTab -ErrorAction SilentlyContinue
        }
        Remove-Item -Path $shortcut -Force -ErrorAction SilentlyContinue
        Remove-Item -Path $uninstallKey -Recurse -Force -ErrorAction SilentlyContinue
        if (Test-Path $directory) {
            # This script may be running from there; leave the folder first.
            if ((Test-Installed "$((Get-Location).Path)\")) { Set-Location $env:TEMP }
            # Files can stay locked for a moment after their process exits.
            for ($try = 1; Test-Path $directory; $try++) {
                try { Remove-Item -Path $directory -Recurse -Force }
                catch { if ($try -ge 10) { throw "Could not remove $directory`: $_" }; Start-Sleep -Milliseconds 500 }
            }
        }
        Write-Host 'BarTab is uninstalled.'
        $settings = Join-Path $env:LOCALAPPDATA 'BarTab'
        if (Test-Path $settings) { Write-Host "Your settings are still in $settings; delete that folder to remove them too." }
        return
    }

    # x64 only; Windows on Arm runs it under emulation.
    $architecture = if ($env:PROCESSOR_ARCHITEW6432) { $env:PROCESSOR_ARCHITEW6432 } else { $env:PROCESSOR_ARCHITECTURE }
    if ($architecture -notin 'AMD64', 'ARM64') { throw "BarTab needs 64-bit Windows; this is $architecture." }

    $base = if ($env:BARTAB_DOWNLOAD_BASE) { $env:BARTAB_DOWNLOAD_BASE.TrimEnd('/', '\') }
            elseif ($Version) { "$repository/releases/download/v$($Version.TrimStart('v'))" }
            else { "$repository/releases/latest/download" }
    # Older Windows PowerShell offers only TLS 1.0 and 1.1 unless asked, and GitHub requires 1.2.
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
    function Get-ReleaseFile([string]$Name, [string]$Destination) {
        if (Test-Path -LiteralPath $base -PathType Container) { Copy-Item -LiteralPath (Join-Path $base $Name) -Destination $Destination }
        else { Invoke-WebRequest -Uri "$base/$Name" -OutFile $Destination -UseBasicParsing }
    }

    $temporary = Join-Path ([IO.Path]::GetTempPath()) ("BarTab-install-" + [guid]::NewGuid())
    New-Item -ItemType Directory -Path $temporary | Out-Null
    try {
        Write-Host "Downloading BarTab from $base..."
        $archive = Join-Path $temporary "$asset.zip"
        Get-ReleaseFile "$asset.zip" $archive
        Expand-Archive -LiteralPath $archive -DestinationPath $temporary
        $source = Join-Path $temporary $asset
        if (-not (Test-Path (Join-Path $source 'BarTab.exe'))) { throw "The download did not contain BarTab.exe." }

        $others = Get-OtherCopies
        Stop-BarTab -Anywhere
        New-Item -ItemType Directory -Path $directory -Force | Out-Null
        Copy-Item -Path (Join-Path $source '*') -Destination $directory -Recurse -Force
        # Left behind by a self-update the running copy had applied.
        Remove-Item -Path "$exe.old" -Force -ErrorAction SilentlyContinue
        # A copy of this script, so Settings > Apps can uninstall without a download.
        $uninstaller = Join-Path $directory 'install.ps1'
        try { Get-ReleaseFile 'install.ps1' $uninstaller } catch { $uninstaller = $null }
    } finally {
        Remove-Item -Path $temporary -Recurse -Force -ErrorAction SilentlyContinue
    }

    $shell = New-Object -ComObject WScript.Shell
    $link = $shell.CreateShortcut($shortcut)
    $link.TargetPath = $exe
    $link.WorkingDirectory = $directory
    $link.Description = 'Codex and Claude usage in the taskbar'
    $link.Save()

    if ($uninstaller) {
        $command = "powershell.exe -NoProfile -ExecutionPolicy Bypass -File `"$uninstaller`" -Uninstall -InstallDir `"$directory`""
        New-Item -Path $uninstallKey -Force | Out-Null
        $values = @{
            DisplayName = 'BarTab'; Publisher = 'BarTab'; DisplayIcon = $exe; InstallLocation = $directory
            URLInfoAbout = $repository; UninstallString = $command; QuietUninstallString = $command
        }
        foreach ($name in $values.Keys) { Set-ItemProperty -Path $uninstallKey -Name $name -Value $values[$name] }
        foreach ($name in 'NoModify', 'NoRepair') {
            New-ItemProperty -Path $uninstallKey -Name $name -Value 1 -PropertyType DWord -Force | Out-Null
        }
        $size = (Get-ChildItem -Path $directory -Recurse -File | Measure-Object -Property Length -Sum).Sum
        New-ItemProperty -Path $uninstallKey -Name EstimatedSize -Value ([int]($size / 1KB)) -PropertyType DWord -Force | Out-Null
    }

    $startup = if ($NoStartAtLogin) { '--no-start-at-login' } else { '--start-at-login' }
    if ((Invoke-BarTab $startup) -ne 0) {
        Write-Warning "Could not change Start at login; see $env:LOCALAPPDATA\BarTab\bartab.log. Right-click the widget to set it."
    }
    if (-not $NoLaunch) { Start-Process -FilePath $exe -WorkingDirectory $directory }

    Write-Host "BarTab is installed in $directory."
    if (-not $NoStartAtLogin) { Write-Host 'It starts when you sign in; right-click the widget to change that.' }
    Write-Host 'To uninstall, use Settings > Apps, or run this installer with -Uninstall.'
    foreach ($other in $others) {
        Write-Host "Another copy of BarTab is in $other. It was stopped and no longer starts at sign-in; delete it if you don't need it."
    }
}

function Test-BarTabFlag([bool]$Switch, [string]$Variable) {
    $Switch -or ([Environment]::GetEnvironmentVariable($Variable) -in '1', 'true', 'yes')
}
Invoke-BarTabInstaller -Uninstall (Test-BarTabFlag $Uninstall 'BARTAB_UNINSTALL') `
    -NoStartAtLogin (Test-BarTabFlag $NoStartAtLogin 'BARTAB_NO_START_AT_LOGIN') `
    -NoLaunch (Test-BarTabFlag $NoLaunch 'BARTAB_NO_LAUNCH') `
    -Version $(if ($Version) { $Version } else { $env:BARTAB_VERSION }) `
    -InstallDir $(if ($InstallDir) { $InstallDir } else { $env:BARTAB_INSTALL_DIR })
