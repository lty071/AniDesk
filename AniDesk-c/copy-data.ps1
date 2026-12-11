[CmdletBinding()]
param([Parameter(Mandatory)][string]$Database)

$ErrorActionPreference = 'Stop'
$source = (Get-Item -LiteralPath $Database).FullName
$data = Join-Path $PSScriptRoot 'build\data-c'
$destination = Join-Path $data 'anidesk.db'
if ([string]::Equals($source, $destination, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Select a database outside the C preview data folder.'
}

$inputStream = [IO.File]::Open($source, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
$staged = Join-Path $data ([guid]::NewGuid().ToString('N') + '.tmp')
$destinationGuard = $null
try {
    foreach ($suffix in @('-wal', '-journal')) {
        $journal = Get-Item -LiteralPath ($source + $suffix) -ErrorAction SilentlyContinue
        if ($journal -and $journal.Length -gt 0) {
            throw 'The source has a pending journal. Exit the source application before copying its database.'
        }
    }

    $header = [byte[]]::new(16)
    if ($inputStream.Read($header, 0, $header.Length) -ne $header.Length -or
        [Text.Encoding]::ASCII.GetString($header) -cne "SQLite format 3`0") {
        throw 'Select an SQLite database file (.db).'
    }
    $inputStream.Position = 0

    $null = [IO.Directory]::CreateDirectory($data)
    $outputStream = [IO.File]::Open($staged, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write)
    try {
        $inputStream.CopyTo($outputStream)
    } finally {
        $outputStream.Dispose()
    }

    if ([IO.File]::Exists($destination)) {
        # Hold a handle that permits the atomic rename while denying active SQLite writers.
        $share = [IO.FileShare]::Read -bor [IO.FileShare]::Delete
        $destinationGuard = [IO.File]::Open($destination, [IO.FileMode]::Open, [IO.FileAccess]::Read, $share)
        foreach ($suffix in @('-wal', '-journal')) {
            $journal = Get-Item -LiteralPath ($destination + $suffix) -ErrorAction SilentlyContinue
            if ($journal -and $journal.Length -gt 0) {
                throw 'Exit AniDesk C from the tray before replacing a database with a pending journal.'
            }
        }
        [IO.File]::Replace($staged, $destination, [NullString]::Value)
    } else {
        [IO.File]::Move($staged, $destination)
    }
    Write-Output $destination
} finally {
    if ($destinationGuard) { $destinationGuard.Dispose() }
    $inputStream.Dispose()
    if ([IO.File]::Exists($staged)) { [IO.File]::Delete($staged) }
}
