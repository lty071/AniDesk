[CmdletBinding()]
param([switch]$SkipBuild, [switch]$SmokeTest)

$ErrorActionPreference = 'Stop'
$build = Join-Path $PSScriptRoot 'build'
$tools = Join-Path $build 'pack-tools'
$null = [IO.Directory]::CreateDirectory($tools)

function Get-SetupAsset([string]$Name, [string]$Url, [string]$Hash, [string]$Publisher) {
    $path = Join-Path $tools $Name
    if (!(Test-Path -LiteralPath $path -PathType Leaf)) {
        $pending = Join-Path $tools ("download-" + [guid]::NewGuid().ToString('N') + '-' + $Name)
        Invoke-WebRequest -Uri $Url -OutFile $pending -UseBasicParsing -TimeoutSec 120
        $path = $pending
    }
    if ($Hash -and (Get-FileHash -LiteralPath $path).Hash -ne $Hash) { throw "Invalid checksum: $Name" }
    if ($Publisher) {
        $signature = Get-AuthenticodeSignature -LiteralPath $path
        if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Subject -notlike "CN=$Publisher,*") {
            throw "Invalid publisher signature: $Name"
        }
    }
    $dest = Join-Path $tools $Name
    if ($path -ne $dest) { [IO.File]::Move($path, $dest) }
    return $dest
}

if (!$SkipBuild) { & (Join-Path $PSScriptRoot 'build.ps1') -Installed -Test }
$inno = Join-Path $tools 'inno'
$compiler = Join-Path $inno 'ISCC.exe'
if (!(Test-Path -LiteralPath $compiler)) {
    $setup = Get-SetupAsset 'inno.exe' 'https://github.com/jrsoftware/issrc/releases/download/is-6_7_4/innosetup-6.7.4.exe' 'A549929319F9120716677C685535CA4671E4B937B5FDC87E2585F32D8EB30E8C' 'Pyrsys B.V.'
    $process = Start-Process -FilePath $setup -WindowStyle Hidden -PassThru -Wait -ArgumentList @(
        '/PORTABLE=1','/CURRENTUSER','/VERYSILENT','/SP-','/NOICONS','/NORESTART','/SUPPRESSMSGBOXES',('/DIR="' + $inno + '"'))
    if ($process.ExitCode -ne 0) { throw 'Inno Setup portable extraction failed.' }
}
$null = Get-SetupAsset 'ChineseSimplified.isl' 'https://raw.githubusercontent.com/jrsoftware/issrc/is-6_7_4/Files/Languages/Unofficial/ChineseSimplified.isl' '7D544B9BB1D142CFA11F2E5D3CC8ABE2E55F8E066C5124E3772675AA236E1278' ''
$null = Get-SetupAsset 'MicrosoftEdgeWebview2Setup.exe' 'https://go.microsoft.com/fwlink/p/?LinkId=2124703' '' 'Microsoft Corporation'
$script = Join-Path $PSScriptRoot 'installer\AniDesk.iss'
Add-Type -AssemblyName System.Drawing
$icon = [Drawing.Icon]::new((Join-Path $PSScriptRoot 'src\anidesk.ico'), 64, 64)
$bitmap = $icon.ToBitmap()
try { $bitmap.Save((Join-Path $tools 'logo.png'), [Drawing.Imaging.ImageFormat]::Png) }
finally { $bitmap.Dispose(); $icon.Dispose() }
& $compiler /Q $script
if ($LASTEXITCODE -ne 0) { throw 'Installer compilation failed.' }
Get-FileHash -LiteralPath (Join-Path $build 'AniDesk-Setup-x64.exe') | Format-List
if ($SmokeTest) {
    & (Join-Path $PSScriptRoot 'build.ps1') -Installed -InstallerFixture
    & $compiler /Q /DSmokeTest $script
    if ($LASTEXITCODE -ne 0) { throw 'Test installer compilation failed.' }
    & (Join-Path $PSScriptRoot 'tests\installer_test.ps1')
}
