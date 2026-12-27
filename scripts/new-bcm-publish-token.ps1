param([Parameter(Mandatory = $true)][string]$Directory)
$ErrorActionPreference = 'Stop'
if (Test-Path -LiteralPath $Directory) { throw 'Choose a new private directory; publishing credentials are never overwritten.' }
$path = [IO.Path]::GetFullPath($Directory)
New-Item -ItemType Directory -Path $path | Out-Null
$identity = [Security.Principal.WindowsIdentity]::GetCurrent().Name
& icacls.exe $path /inheritance:r /grant:r "${identity}:(OI)(CI)F" | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'Cannot restrict publisher credentials directory permissions.' }
$bytes = New-Object byte[] 32
$random = [Security.Cryptography.RandomNumberGenerator]::Create()
try { $random.GetBytes($bytes) } finally { $random.Dispose() }
$token = [Convert]::ToBase64String($bytes).TrimEnd('=').Replace('+','-').Replace('/','_')
$file = Join-Path $path 'publish-token.txt'
[IO.File]::WriteAllText($file, $token + "`n", [Text.Encoding]::ASCII)
Write-Output "Private publisher token saved: $file"
