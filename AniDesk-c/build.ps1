[CmdletBinding()]
param([switch]$Test, [switch]$Preview, [switch]$TestBrowser, [switch]$Installed, [switch]$InstallerFixture)

$ErrorActionPreference = 'Stop'

function Invoke-BuildTool {
    param([string]$Program, [string[]]$ToolArguments)
    & $Program @ToolArguments
    if ($LASTEXITCODE -ne 0) {
        throw "$(Split-Path -Leaf $Program) failed with exit code $LASTEXITCODE."
    }
}

$compiler = (Get-Command gcc.exe -CommandType Application -ErrorAction Stop).Source
$target = (& $compiler -dumpmachine)
if ($LASTEXITCODE -ne 0 -or $target -ne 'x86_64-w64-mingw32') {
    throw 'Use a 64-bit MinGW-w64 GCC, such as MSYS2 UCRT64.'
}
$compilerDirectory = Split-Path -Parent $compiler
$windres = Join-Path $compilerDirectory 'windres.exe'
$libraryDirectory = Join-Path (Split-Path -Parent $compilerDirectory) 'lib'
$sqlite = Join-Path $libraryDirectory 'libsqlite3.a'
if (-not [IO.File]::Exists($sqlite)) {
    throw 'The MinGW-w64 toolchain must provide the static SQLite library and headers.'
}

$source = Join-Path $PSScriptRoot 'src'
$build = Join-Path $PSScriptRoot 'build'
$null = [IO.Directory]::CreateDirectory($build)
$webviewSdk = & (Join-Path $PSScriptRoot 'webview2-sdk.ps1') -BuildDirectory $build
$job = [guid]::NewGuid().ToString('N').Substring(0, 10)
$resource = Join-Path $build "$job.res.o"
$pending = Join-Path $build "$job.exe"
$testProgram = Join-Path $build "$job-test.exe"
$pageTest = Join-Path $build "$job-page-test.exe"
$dataTest = Join-Path $build "$job-data-test.exe"
$libraryTest = Join-Path $build "$job-library-test.exe"
$dataFixture = Join-Path $build "$job-data-fixture"
$libraryFixture = Join-Path $build "$job-library-fixture"
$fixture = Join-Path $build "$job-test#%.db"
$executable = Join-Path $build 'AniDesk-C.exe'
if ($Installed) {
    $null = [IO.Directory]::CreateDirectory((Join-Path $build 'installed'))
    $executable = Join-Path $build 'installed\AniDesk.exe'
}
$common = @('-std=c17', '-DUNICODE', '-D_UNICODE', '-DCOBJMACROS', '-DLIBARCHIVE_STATIC', '-D_WIN32_WINNT=0x0A00',
            '-Wall', '-Wextra', '-Wpedantic', '-Os', '-ffunction-sections', '-fdata-sections',
            '-municode', '-Wl,--gc-sections')
if ($Installed) { $common += '-DANIDESK_INSTALLED' }
if ($InstallerFixture) {
    if (!$Installed) { throw 'InstallerFixture requires -Installed' }
    $common += '-DANIDESK_INSTALLER_FIXTURE'
    $executable = Join-Path $build 'installed\Fixture.exe'
}
$pageFiles = @('following_page.c', 'library_view.c', 'library.c', 'network.c', 'graphics.c', 'schedule.c', 'storage.c', $resource, $sqlite,
               '-ld2d1', '-ldwrite', '-lwindowscodecs', '-lole32', '-lbcrypt', '-lwinhttp', '-lcrypt32')
$archiveLibraries = @('archive','crypto','regex','expat','zstd','lz4','b2','bz2','z','iconv','lzma') | ForEach-Object {
    $library = Join-Path $libraryDirectory "lib$_.a"
    if (-not [IO.File]::Exists($library)) { throw "MSYS2 UCRT64 static library required: lib$_.a" }
    $library
}
$dataFiles = @('sync.c', 'backup.c')
$dataLibraries = @('-Wl,--start-group') + $archiveLibraries + @('-Wl,--end-group', '-lbcrypt', '-lnormaliz', '-lcrypt32', '-lws2_32', '-ladvapi32')

Push-Location -LiteralPath $source
try {
    Invoke-BuildTool $windres @('--codepage=65001', '-i', 'app.rc', '-O', 'coff', '-o', $resource)
    Invoke-BuildTool $compiler ($common + @('-mwindows', '-s', '-isystem', $webviewSdk,
        'window.c', 'data_location.c', 'catalog.c', 'browser_bridge.c', 'library_dialogs.c', 'note.c', 'player.c', 'player_ui.c',
        'reminder_window.c', 'reminder_appearance.c', 'age_source.c') +
        $dataFiles + $pageFiles + $dataLibraries + @('-lcomdlg32', '-lcomctl32', '-lshell32', '-lshlwapi', '-lgdi32', '-luuid', '-o', $pending))

    if ($Test -or $TestBrowser) {
        Invoke-BuildTool $compiler ($common + @('-I.', '../tests/schedule_test.c', 'schedule.c', 'storage.c',
            $sqlite, '-lbcrypt', '-lwinhttp', '-o', $testProgram))
        Invoke-BuildTool $testProgram @($fixture)
        Invoke-BuildTool $compiler ($common + @('-I.', '../tests/following_page_test.c') + $pageFiles + @('-o', $pageTest))
        $pageArguments = @()
        if ($Preview) {
            $null = [IO.Directory]::CreateDirectory((Join-Path $build 'preview'))
            $pageArguments += Join-Path $build 'preview\controls.png'
        }
        Invoke-BuildTool $pageTest $pageArguments
        Invoke-BuildTool $compiler ($common + @('-I.', '../tests/data_phase_test.c', 'schedule.c','storage.c','network.c','data_location.c') + $dataFiles +
            @($resource, $sqlite, '-lwinhttp','-lshell32','-lshlwapi') + $dataLibraries + @('-o', $dataTest))
        Invoke-BuildTool $dataTest @($dataFixture)
        $null = [IO.Directory]::CreateDirectory($libraryFixture)
        Invoke-BuildTool $compiler ($common + @('-I.', '../tests/library_test.c', 'library.c', 'catalog.c', 'browser_bridge.c', 'age_source.c',
            'schedule.c', 'storage.c', 'network.c', $resource, $sqlite, '-lwinhttp', '-lbcrypt', '-lcrypt32', '-lole32', '-lws2_32',
            '-lnormaliz', '-o', $libraryTest))
        $libraryArguments = @($libraryFixture)
        if ($TestBrowser) { $libraryArguments += '--bridge' }
        Invoke-BuildTool $libraryTest $libraryArguments
    }

    $extensionSource = Join-Path $PSScriptRoot 'browser-extension'
    $extensionBuild = Join-Path $build 'browser-extension-c'
    $null = [IO.Directory]::CreateDirectory($extensionBuild)
    foreach ($asset in @('manifest.json','background.js','content.js','core.js','launch.js',
                         'popup.css','popup.html','popup.js','setup.html','setup.js','widget.js')) {
        Copy-Item -LiteralPath (Join-Path $extensionSource $asset) -Destination (Join-Path $extensionBuild $asset)
    }

    if ([IO.File]::Exists($executable)) {
        [IO.File]::Replace($pending, $executable, [NullString]::Value)
    } else {
        [IO.File]::Move($pending, $executable)
    }

    if ($Preview) {
        $previewDirectory = Join-Path $build 'preview'
        $null = [IO.Directory]::CreateDirectory($previewDirectory)
        foreach ($renderTarget in @('soda/calendar', 'starlight/calendar', 'sakura/calendar', 'soda/compact', 'soda/list', 'soda/settings',
                                    'soda/season', 'soda/season-list', 'soda/backlog', 'soda/archive',
                                    'soda/player', 'soda/player-compact', 'soda/player-fullscreen',
                                    'soda/reminder', 'soda/reminder-list', 'soda/reminder-cinema')) {
            $theme, $layout = $renderTarget.Split('/')
            $image = Join-Path $previewDirectory "$theme-$layout.png"
            $info = [Diagnostics.ProcessStartInfo]::new($executable, "--preview $theme `"$image`" $layout")
            $info.UseShellExecute = $false
            $renderer = [Diagnostics.Process]::Start($info)
            if (-not $renderer.WaitForExit(15000)) {
                $renderer.Kill()
                $renderer.WaitForExit()
                throw "Preview rendering timed out for $theme/$layout."
            }
            if ($renderer.ExitCode -ne 0) { throw "Preview rendering failed for $theme/$layout." }
        }
    }
    Write-Output $executable
} finally {
    Pop-Location
    Remove-Item -LiteralPath @($resource, $pending, $testProgram, $pageTest, $dataTest, $libraryTest, $fixture, "$fixture-wal", "$fixture-shm") `
        -Force -ErrorAction SilentlyContinue
    foreach ($testDirectory in @($dataFixture, $libraryFixture)) {
        if (!(Test-Path -LiteralPath $testDirectory)) { continue }
        $actualFixture = (Resolve-Path -LiteralPath $testDirectory).Path
        $actualBuild = (Resolve-Path -LiteralPath $build).Path
        if ((Split-Path -Parent $actualFixture) -eq $actualBuild -and
            (Split-Path -Leaf $actualFixture) -in @("$job-data-fixture", "$job-library-fixture")) {
            Remove-Item -LiteralPath $actualFixture -Recurse -Force
        }
    }
}
