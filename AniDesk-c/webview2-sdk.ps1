[CmdletBinding()]
param([Parameter(Mandatory)][string]$BuildDirectory)

$ErrorActionPreference = 'Stop'
$version = '1.0.3650.58'
$hash = '911A472128C82AC8BAA0C486C23342CC9DD6E7DC50D754E676726642CA065C60'
$package = Join-Path $BuildDirectory "webview2-sdk-$version.nupkg"

if (!(Test-Path -LiteralPath $package -PathType Leaf)) {
    $download = Join-Path $BuildDirectory ('webview2-' + [guid]::NewGuid().ToString('N') + '.tmp')
    $uri = "https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/$version/microsoft.web.webview2.$version.nupkg"
    try {
        Invoke-WebRequest -UseBasicParsing -Uri $uri -OutFile $download -TimeoutSec 60
        if ((Get-FileHash -LiteralPath $download -Algorithm SHA256).Hash -ne $hash) {
            throw 'The WebView2 SDK download did not match the pinned checksum.'
        }
        [IO.File]::Move($download, $package)
    } finally {
        if (Test-Path -LiteralPath $download -PathType Leaf) { Remove-Item -LiteralPath $download -Force }
    }
}
if ((Get-FileHash -LiteralPath $package -Algorithm SHA256).Hash -ne $hash) {
    throw "Invalid cached WebView2 SDK: $package"
}

$sdk = Join-Path $BuildDirectory 'webview2-sdk'
$null = [IO.Directory]::CreateDirectory($sdk)
$archive = [IO.Compression.ZipFile]::OpenRead($package)
try {
    foreach ($resource in @('build/native/include/WebView2.h','build/native/x64/WebView2Loader.dll','LICENSE.txt')) {
        $entry = $archive.GetEntry($resource)
        if (!$entry) { throw "WebView2 SDK is missing $resource." }
        [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, (Join-Path $sdk $entry.Name), $true)
    }
} finally {
    $archive.Dispose()
}
Copy-Item -LiteralPath (Join-Path $sdk 'LICENSE.txt') -Destination (Join-Path $BuildDirectory 'WebView2-ThirdPartyNotice.txt')
Write-Output $sdk
