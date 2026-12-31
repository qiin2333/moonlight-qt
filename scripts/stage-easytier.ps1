param([Parameter(Mandatory)][string]$Destination, [string]$Archive)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$temporary = Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid().ToString() + '.zip')
try {
    if (!$Archive) {
        $Archive = $temporary
        Invoke-WebRequest -UseBasicParsing -Uri 'https://github.com/AlkaidLab/EasyTier/releases/download/easytier-strict-v1-r13/strict-easytier-windows-x64.zip' -OutFile $Archive
    }
    if ((Get-FileHash -LiteralPath $Archive).Hash -ne '6CDDAA434C75ACE3AD47DD38ED6F204986446E7E4DE60EAC7855F7323531E64A') {
        throw 'EasyTier archive SHA-256 mismatch'
    }
    Expand-Archive -LiteralPath $Archive -DestinationPath $Destination -Force
} finally {
    if (Test-Path -LiteralPath $temporary) { Remove-Item -LiteralPath $temporary }
}
