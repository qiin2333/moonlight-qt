param([Parameter(Mandatory)][string]$Destination, [string]$Archive)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$temporary = Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid().ToString() + '.zip')
try {
    if (!$Archive) {
        $Archive = $temporary
        Invoke-WebRequest -UseBasicParsing -Uri 'https://github.com/AlkaidLab/EasyTier/releases/download/easytier-strict-v1-r4/strict-easytier-windows-x64.zip' -OutFile $Archive
    }
    if ((Get-FileHash -LiteralPath $Archive).Hash -ne '8BA0BC392C00EBBA2A2CAD3DABAFC8AD13CF0B9410B1F3802B7DD56513D55441') {
        throw 'EasyTier archive SHA-256 mismatch'
    }
    Expand-Archive -LiteralPath $Archive -DestinationPath $Destination -Force
} finally {
    if (Test-Path -LiteralPath $temporary) { Remove-Item -LiteralPath $temporary }
}
