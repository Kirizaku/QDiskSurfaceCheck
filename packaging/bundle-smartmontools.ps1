param(
    [Parameter(Mandatory)]
    [ValidateSet('x86', 'x64')]
    [string] $Architecture,

    [Parameter(Mandatory)]
    [string] $Stage
)

$ErrorActionPreference = 'Stop'
$version = '7.5'
$release = 'https://github.com/smartmontools/smartmontools/releases/download/RELEASE_7_5'
$installerName = "smartmontools-$version.win32-setup.exe"
$sourceName = "smartmontools-$version.tar.gz"

function Get-VerifiedDownload {
    param([string] $Name, [string] $Checksum)

    $file = Join-Path $work $Name
    Invoke-WebRequest -Uri "$release/$Name" -OutFile $file
    if ((Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $Checksum) {
        throw "SHA-256 verification failed for $Name"
    }
    return $file
}

$work = Join-Path ([System.IO.Path]::GetTempPath()) "qdisk-smartmontools-$([guid]::NewGuid())"
New-Item -ItemType Directory -Path $work | Out-Null
try {
    $installer = Get-VerifiedDownload $installerName '896337fcc253220614cf8cdbd5cf2321c5aa326a37a04160a672a281e6104c70'
    $source = Get-VerifiedDownload $sourceName '690b83ca331378da9ea0d9d61008c4b22dde391387b9bbad7f29387f2595f76e'
    $output = Join-Path $work 'extracted'
    $executable = if ($Architecture -eq 'x86') { 'bin32/smartctl.exe' } else { 'bin/smartctl.exe' }
    $sevenZip = Join-Path $env:ProgramFiles '7-Zip/7z.exe'
    & $sevenZip x -y "-o$output" $installer $executable 'bin/drivedb.h' 'doc/COPYING.txt' 'doc/AUTHORS.txt'
    if ($LASTEXITCODE -ne 0) { throw "7-Zip extraction failed: $LASTEXITCODE" }

    $notices = Join-Path $Stage 'licenses/smartmontools'
    New-Item -ItemType Directory -Force -Path $notices | Out-Null
    Copy-Item -LiteralPath (Join-Path $output $executable) -Destination (Join-Path $Stage 'smartctl.exe')
    Copy-Item -LiteralPath (Join-Path $output 'bin/drivedb.h') -Destination $Stage
    Copy-Item -LiteralPath (Join-Path $output 'doc/COPYING.txt'), (Join-Path $output 'doc/AUTHORS.txt'), $source -Destination $notices

    & (Join-Path $Stage 'smartctl.exe') --version
    if ($LASTEXITCODE -ne 0) { throw "Bundled smartctl failed to start: $LASTEXITCODE" }
}
finally {
    Remove-Item -LiteralPath $work -Recurse -Force
}
