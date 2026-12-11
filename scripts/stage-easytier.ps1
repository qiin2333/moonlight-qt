param([Parameter(Mandatory)][string]$Destination, [string]$Archive)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$temporary = Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid().ToString() + '.zip')
try {
    if (!$Archive) {
        $Archive = $temporary
        Invoke-WebRequest -UseBasicParsing -Uri 'https://github.com/AlkaidLab/EasyTier/releases/download/easytier-strict-v1-r5/strict-easytier-windows-x64.zip' -OutFile $Archive
    }
    if ((Get-FileHash -LiteralPath $Archive).Hash -ne 'A6C75B2CC825D8BAFCFA9A28974E73E6886FDF66745E61DF1A6732F61ED662EE') {
        throw 'EasyTier archive SHA-256 mismatch'
    }
    Expand-Archive -LiteralPath $Archive -DestinationPath $Destination -Force
} finally {
    if (Test-Path -LiteralPath $temporary) { Remove-Item -LiteralPath $temporary }
}
