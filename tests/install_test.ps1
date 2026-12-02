# Runs install.ps1 against this build's files, packaged as a release, then
# uninstalls. For CI: it changes the current user's Run key, Start menu and
# installed apps list, so do not run it on a machine with BarTab installed.
#   powershell -File tests\install_test.ps1 [bin folder]
param([string]$Bin = (Join-Path (Split-Path $PSScriptRoot) 'bin'))
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$work = Join-Path ([IO.Path]::GetTempPath()) ("bartab-install-test-" + [guid]::NewGuid())
$release = Join-Path $work 'release'
$package = Join-Path $work 'BarTab-windows-x64'
$directory = Join-Path $work 'installed folder'
$exe = Join-Path $directory 'BarTab.exe'
$run = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
$uninstallKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\BarTab'
$shortcut = Join-Path ([Environment]::GetFolderPath('Programs')) 'BarTab.lnk'
$failures = 0
function Check([bool]$Ok, [string]$What) {
    if (-not $Ok) { Write-Host "FAILED: $What"; $script:failures++ }
}
function Get-RunCommand { (Get-ItemProperty -Path $run -Name BarTab -ErrorAction SilentlyContinue).BarTab }

# The release's layout: a zip holding one folder, and the script beside it.
New-Item -ItemType Directory -Path $release, $package | Out-Null
Copy-Item (Join-Path $Bin 'BarTab.exe'), (Join-Path $Bin 'BarTabDashboard.exe') $package
Copy-Item (Join-Path $Bin 'licenses') $package -Recurse
Compress-Archive -Path $package -DestinationPath (Join-Path $release 'BarTab-windows-x64.zip')
Copy-Item (Join-Path $root 'install.ps1') $release
$env:BARTAB_DOWNLOAD_BASE = $release
$env:BARTAB_INSTALL_DIR = $directory
$env:BARTAB_NO_LAUNCH = '1'
try {
    # The documented one-liner pipes the script text into Invoke-Expression.
    Get-Content (Join-Path $root 'install.ps1') -Raw | Invoke-Expression
    Check (Test-Path $exe) 'BarTab.exe is installed'
    Check (Test-Path (Join-Path $directory 'BarTabDashboard.exe')) 'the dashboard is installed'
    Check (Test-Path (Join-Path $directory 'licenses')) 'the licenses are installed'
    Check ((Get-RunCommand) -eq "`"$exe`"") 'it starts at login from the install folder'
    Check (Test-Path $shortcut) 'the Start menu shortcut exists'
    $entry = Get-ItemProperty -Path $uninstallKey -ErrorAction SilentlyContinue
    Check ($entry -and $entry.UninstallString -like '*install.ps1*-Uninstall*') 'Settings > Apps can uninstall it'

    # Older copies elsewhere: an unzipped release that is running and starts at
    # sign-in, and a UsageTracker that still starts at sign-in. The install
    # stops them and takes over their login entries; their files stay.
    $old = Join-Path $work 'old copy'
    $older = Join-Path $work 'UsageTracker'
    New-Item -ItemType Directory -Path $old, $older | Out-Null
    # A stand-in that runs until stopped, under BarTab's process name.
    Copy-Item (Join-Path $env:SystemRoot 'System32\cmd.exe') (Join-Path $old 'BarTab.exe')
    Copy-Item (Join-Path $Bin 'BarTab.exe') (Join-Path $older 'UsageTracker.exe')
    Set-ItemProperty -Path $run -Name BarTab -Value "`"$old\BarTab.exe`""
    Set-ItemProperty -Path $run -Name UsageTracker -Value "`"$older\UsageTracker.exe`""
    $stand_in = Start-Process -FilePath (Join-Path $old 'BarTab.exe') -ArgumentList '/c', 'ping -n 120 127.0.0.1 >nul' -PassThru -WindowStyle Hidden
    $output = & { Get-Content (Join-Path $root 'install.ps1') -Raw | Invoke-Expression } 6>&1 | Out-String -Width 4096
    Check ($stand_in.WaitForExit(5000)) 'a running older copy is stopped'
    Check ((Get-RunCommand) -eq "`"$exe`"") 'the login entry moves to the new install'
    Check ($null -eq (Get-ItemProperty -Path $run -Name UsageTracker -ErrorAction SilentlyContinue)) 'the UsageTracker login entry is removed'
    Check ($output.Contains($old) -and $output.Contains($older)) 'the older copies are reported'
    Check ((Test-Path (Join-Path $old 'BarTab.exe')) -and (Test-Path (Join-Path $older 'UsageTracker.exe'))) 'their files stay'

    # Again over the top, with start at login off, through the script-block form.
    $env:BARTAB_INSTALL_DIR = $null
    & ([scriptblock]::Create((Get-Content (Join-Path $root 'install.ps1') -Raw))) -NoStartAtLogin -InstallDir $directory
    Check (Test-Path $exe) 'reinstalling keeps BarTab.exe'
    Check ($null -eq (Get-RunCommand)) '-NoStartAtLogin removes the login entry'

    # What Settings > Apps runs, without the environment the install had.
    $env:BARTAB_DOWNLOAD_BASE = $null
    Set-ItemProperty -Path $run -Name BarTab -Value "`"$exe`""
    $command = (Get-ItemProperty -Path $uninstallKey).UninstallString
    $process = Start-Process -FilePath cmd.exe -ArgumentList '/c', $command -Wait -PassThru -WindowStyle Hidden
    Check ($process.ExitCode -eq 0) 'the uninstall command succeeds'
    Check (-not (Test-Path $directory)) 'the install folder is removed'
    Check ($null -eq (Get-RunCommand)) 'the login entry is removed'
    Check (-not (Test-Path $shortcut)) 'the shortcut is removed'
    Check (-not (Test-Path $uninstallKey)) 'the Settings > Apps entry is removed'
} finally {
    Remove-Item -Path $work -Recurse -Force -ErrorAction SilentlyContinue
}
if ($failures) { Write-Host "Install test failed"; exit 1 }
Write-Host 'Installs, reinstalls and uninstalls from a release layout'
