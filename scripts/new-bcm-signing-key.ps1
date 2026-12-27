param([Parameter(Mandatory = $true)][string]$Directory)
$ErrorActionPreference = 'Stop'
if (Test-Path -LiteralPath $Directory) { throw 'Choose a new directory; signing identities are never overwritten.' }
$path = [IO.Path]::GetFullPath($Directory)
New-Item -ItemType Directory -Path $path | Out-Null
$identity = [Security.Principal.WindowsIdentity]::GetCurrent().Name
& icacls.exe $path /inheritance:r /grant:r "${identity}:(OI)(CI)F" | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'Cannot restrict publisher directory permissions.' }
$private = Join-Path $path 'release-signing-key.pem'
$public = Join-Path $path 'release-key.pem'
& openssl genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:3072 -out $private 2>$null
if ($LASTEXITCODE -ne 0) { throw 'RSA key generation failed.' }
& openssl pkey -in $private -pubout -out $public
if ($LASTEXITCODE -ne 0) { throw 'Public key export failed.' }
Write-Output "Private signing identity (keep offline and back up securely): $private"
Write-Output "Public verification key (embed in BCM Manager): $public"
