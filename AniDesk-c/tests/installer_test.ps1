param([switch]$CrossDrive)
$ErrorActionPreference = 'Stop'
$build = Join-Path (Split-Path -Parent $PSScriptRoot) 'build'
$base = if ($CrossDrive) { (Resolve-Path $env:TEMP).Path } else { (Resolve-Path $build).Path }
$tag = 'installer-test-' + [guid]::NewGuid().ToString('N')
$fixture = Join-Path $base $tag
$app = Join-Path $fixture 'Program Files\AniDesk'
$setup = Join-Path $build 'pack-tools\AniDesk-Smoke.exe'
$product = 'AniDesk Installer Smoke'
$key = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\AniDesk.C.$($product)_is1"
$desktop = Join-Path ([Environment]::GetFolderPath('DesktopDirectory')) "$product.lnk"
$start = Join-Path ([Environment]::GetFolderPath('Programs')) "$product.lnk"
$startup = Join-Path ([Environment]::GetFolderPath('Startup')) "$product.lnk"
$uninstaller = Join-Path $app 'unins000.exe'
$program = Join-Path $app 'App'
if ($CrossDrive) { $program = $app }
$binary = Join-Path $program 'AniDesk.exe'
$default = Join-Path $app 'Data'
$custom = Join-Path $fixture '个人数据 02'
if ($CrossDrive) {
    if (!$base.StartsWith('C:\') -or !(Test-Path 'E:\')) { throw 'Need a C: temp folder and E: drive.' }
    $default = Join-Path $app 'legacy-test'
    $custom = Join-Path 'E:\' $tag
    if (Test-Path -LiteralPath $custom) { throw 'Test path exists.' }
}
$config = Join-Path $program 'data-location.txt'
foreach ($path in @($key, $desktop, $start, $startup, $fixture)) {
    if (Test-Path -LiteralPath $path) { throw "Existing test path, refusing to replace: $path" }
}

function Invoke-InstallerCheck([string]$Program, [string]$Options) {
    $process = Start-Process -WindowStyle Hidden -FilePath $Program -ArgumentList $Options -Wait -PassThru
    if ($process.ExitCode -ne 0) { throw "$Program failed with exit code $($process.ExitCode)." }
}

$silent = '/VERYSILENT /SP- /SUPPRESSMSGBOXES /NORESTART'
$null = [IO.Directory]::CreateDirectory($fixture)
if ($CrossDrive) {
    $null = [IO.Directory]::CreateDirectory($default)
    Copy-Item -LiteralPath (Join-Path $build 'installed\Fixture.exe') -Destination $binary
    Invoke-InstallerCheck $binary '--prepare-data'
    Set-Content -LiteralPath (Join-Path $default 'settings.ini') -Value '[appearance]' -Encoding ascii
}
try {
    foreach ($step in @('install','relocate','upgrade')) {
        $extra = if ($step -eq 'relocate') { ' /DATADIR="' + $custom + '"' } else { '' }
        Invoke-InstallerCheck $setup ($silent + ' /DIR="' + $app + '" /LOG="' + $fixture + '\' + $step + '.log"' + $extra)
        foreach ($path in @($binary, $key, $desktop, $start, $uninstaller, $config, (Join-Path $program 'browser-extension-c\manifest.json'))) {
            if (!(Test-Path -LiteralPath $path)) { throw "Missing after $step - $path" }
        }
        if ((Test-Path -LiteralPath $startup) -or (Test-Path -LiteralPath (Join-Path $app 'data-c'))) {
            throw 'Unexpected startup shortcut or private data shipped.'
        }
        if ((Get-FileHash $binary).Hash -ne (Get-FileHash (Join-Path $build 'installed\Fixture.exe')).Hash) {
            throw 'Installed payload mismatch.'
        }
        $expected = if ($step -eq 'install') { $default } else { $custom }
        if ([IO.File]::ReadAllText($config) -ne $expected) { throw "Wrong directory after $step" }
        if ($step -eq 'install' -and !$CrossDrive) {
            Invoke-InstallerCheck $binary '--prepare-data'
            Set-Content -LiteralPath (Join-Path $default 'settings.ini') -Value '[appearance]' -Encoding ascii
        }
        foreach ($name in @('anidesk.db','settings.ini')) {
            if (!(Test-Path -LiteralPath (Join-Path $expected $name))) { throw "Lost $name after $step" }
        }
        Invoke-InstallerCheck $binary ('--preview soda "' + $fixture + '\' + $step + '.png" calendar')
        Write-Output "$step passed (registry, shortcuts, payload, preview)."
    }
    $target = Join-Path $fixture 'Settings migration'
    Invoke-InstallerCheck $binary ('--test-move "' + $target + '"')
    if ([IO.File]::ReadAllText($config) -ne $target -or !(Test-Path -LiteralPath (Join-Path $target 'anidesk.db'))) {
        throw 'Settings relocation failed.'
    }
    Write-Output 'Settings migration worker and progress dialog passed.'
} finally {
    if (Test-Path -LiteralPath $uninstaller) { Invoke-InstallerCheck $uninstaller $silent }
}
foreach ($path in @($binary, $key, $desktop, $start, $startup)) {
    if (Test-Path -LiteralPath $path) { throw "Unexpected leftover: $path" }
}
foreach ($folder in @($default,$custom,$target)) {
    if (!(Test-Path -LiteralPath (Join-Path $folder 'anidesk.db'))) { throw "Lost data during uninstall" }
}
Write-Output 'Uninstall passed (all databases retained).'
$resolved = (Resolve-Path -LiteralPath $fixture).Path
if ((Split-Path -Parent $resolved) -eq $base -and (Split-Path -Leaf $resolved) -eq $tag -and
    $tag -match '^installer-test-[a-f0-9]{32}$') {
    Remove-Item -LiteralPath $resolved -Recurse -Force
}
if ($CrossDrive) {
    $resolved = (Resolve-Path -LiteralPath $custom).Path
    if ($resolved -eq "E:\$tag" -and $tag -match '^installer-test-[a-f0-9]{32}$') {
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
