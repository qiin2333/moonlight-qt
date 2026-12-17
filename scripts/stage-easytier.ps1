param([Parameter(Mandatory)][string]$Destination, [string]$Archive)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$temporary = Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid().ToString() + '.zip')
try {
    if (!$Archive) {
        $Archive = $temporary
        Invoke-WebRequest -UseBasicParsing -Uri 'https://github.com/AlkaidLab/EasyTier/releases/download/easytier-strict-v1-r8/strict-easytier-windows-x64.zip' -OutFile $Archive
    }
    if ((Get-FileHash -LiteralPath $Archive).Hash -ne '19CCBDF9EE6B362C11DE12BB1FEE7595C352AC61454F556054BA92EBDFBF1A80') {
        throw 'EasyTier archive SHA-256 mismatch'
    }
    Expand-Archive -LiteralPath $Archive -DestinationPath $Destination -Force
} finally {
    if (Test-Path -LiteralPath $temporary) { Remove-Item -LiteralPath $temporary }
}
