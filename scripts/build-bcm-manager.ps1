[CmdletBinding(SupportsShouldProcess = $true)]
param(
    [string]$Ndk = $env:BB10_NDK,
    [Parameter(Mandatory = $true)][string]$ReleasePublicKey,
    [string]$OutputDirectory,
    [string]$JavaHome = $env:JAVA_HOME,
    [ValidateRange(0,65535)][int]$BuildNumber,
    [switch]$NextBuild,
    [switch]$Deploy,
    [Alias('Host')][ValidatePattern('^[A-Za-z0-9][A-Za-z0-9.:-]*$')][string]$DeviceHost,
    [string]$Identity = $env:BB10_SSH_IDENTITY,
    [ValidateRange(1,65535)][int]$Port = 22
)
$ErrorActionPreference = 'Stop'
if (-not $Ndk) { throw 'Set BB10_NDK or pass -Ndk with the BB10 10.3.1 NDK.' }
$repository = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if (-not $OutputDirectory) { $OutputDirectory = Join-Path $repository 'dist/bcm-manager' }
$source = Join-Path $repository 'src/native/bcm-manager'
$output = [IO.Path]::GetFullPath($OutputDirectory)
[xml]$descriptor = [IO.File]::ReadAllText((Join-Path $source 'bar-descriptor.xml'))
if ($NextBuild -and $PSBoundParameters.ContainsKey('BuildNumber')) { throw 'Choose either -NextBuild or -BuildNumber.' }
if ($Deploy -and (-not $DeviceHost -or -not $Identity -or -not (Test-Path -LiteralPath $Identity -PathType Leaf))) { throw '-Deploy requires -DeviceHost and an existing -Identity (or BB10_SSH_IDENTITY).' }
if ($NextBuild) {
    $highest = [int]$descriptor.qnx.buildId
    $prefix = [regex]::Escape([string]$descriptor.qnx.versionNumber)
    if (Test-Path -LiteralPath $output) {
        Get-ChildItem -LiteralPath $output -File | ForEach-Object {
            if ($_.Name -match "^(?:bc-manager-(?:bootstrap-)?|build-receipt-)$prefix\.([0-9]+)\.(?:bar|zip|json)$") { $highest = [Math]::Max($highest, [int]$Matches[1]) }
        }
    }
    if ($highest -ge 65535) { throw 'Build IDs are exhausted for this version; increment versionNumber.' }
    $descriptor.qnx.buildId = [string]($highest + 1)
}
if ($PSBoundParameters.ContainsKey('BuildNumber')) { $descriptor.qnx.buildId = [string]$BuildNumber }
$fullVersion = [string]$descriptor.qnx.versionNumber + '.' + [string]$descriptor.qnx.buildId
$bar = Join-Path $output ("bc-manager-$fullVersion.bar")
$bootstrap = Join-Path $output ("bc-manager-bootstrap-$fullVersion.zip")
$versionReceipt = Join-Path $output ("build-receipt-$fullVersion.json")
foreach ($releasePath in @($bar, $bootstrap, $versionReceipt)) {
    if (Test-Path -LiteralPath $releasePath) { throw "Build $fullVersion already exists. Increment -BuildNumber or use a new output directory; published builds are immutable." }
}
if (-not $PSCmdlet.ShouldProcess($output, "Build BC Manager $fullVersion")) { return }
$env:QNX_HOST = Join-Path $Ndk 'host_10_3_1_12/win32/x86'
$env:QNX_TARGET = Join-Path $Ndk 'target_10_3_1_995/qnx6'
$qcc = Join-Path $env:QNX_HOST 'usr/bin/qcc.exe'
$moc = Join-Path $env:QNX_HOST 'usr/bin/moc.exe'
$packager = Join-Path $env:QNX_HOST 'usr/bin/blackberry-nativepackager.bat'
$readelf = Join-Path $env:QNX_HOST 'usr/bin/ntoarm-readelf.exe'
foreach ($tool in @($qcc, $moc, $packager, $readelf)) { if (-not (Test-Path -LiteralPath $tool)) { throw "Missing build tool: $tool" } }
$publicKey = [IO.File]::ReadAllText((Resolve-Path -LiteralPath $ReleasePublicKey))
if (-not $publicKey.Contains('-----BEGIN PUBLIC KEY-----') -or $publicKey.Contains('PRIVATE KEY')) { throw 'Supply only an RSA public release verification key, never a signing/private key.' }
New-Item -ItemType Directory -Path $output -Force | Out-Null
$staging = Join-Path $output ('build-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path (Join-Path $staging 'config') -Force | Out-Null
Copy-Item -LiteralPath (Join-Path $source 'assets') -Destination $staging -Recurse
$descriptor.Save((Join-Path $staging 'bar-descriptor.xml'))
[IO.File]::WriteAllText((Join-Path $staging 'config/release-key.pem'), $publicKey, [Text.UTF8Encoding]::new($false))
Copy-Item -LiteralPath (Join-Path $repository 'scripts/package-verify.sh') -Destination (Join-Path $staging 'config/package-verify.sh')
Copy-Item -LiteralPath (Join-Path $repository 'assets/isrgrootx1.pem') -Destination (Join-Path $staging 'config/tls-ca.pem')
# Reuse the exact QNX Go toolchain already pinned for neo-bridge. No mutable tags.
$goImage = 'ghcr.io/xiazy/go-qnx:1.27.2@sha256:1915ce0568acda8de04c82be016a47fa267858aef4b7c7b77402363770c04669'
$goBuild = @'
set -eu
CGO_ENABLED=1 go test -race -count=1 ./...
go vet ./...
GOOS=qnx GOARCH=arm GOARM=7 CGO_ENABLED=0 go build -trimpath -ldflags='-s -w -buildid=' -o /output/bcm-fetch .
'@
$goBuild = $goBuild.Replace("`r`n", "`n")
& docker run --rm --network none --entrypoint /bin/sh `
    --mount "type=bind,source=$source/fetch,target=/source,readonly" `
    --mount "type=bind,source=$staging,target=/output" `
    --mount type=volume,source=bcm-manager-go-cache,target=/go-cache `
    --workdir /source -e GOCACHE=/go-cache $goImage -c $goBuild
if ($LASTEXITCODE -ne 0) { throw 'Go HTTPS downloader tests/build failed.' }
$qt = Join-Path $env:QNX_TARGET 'usr/include/qt4'
$qtLibraries = Join-Path $env:QNX_TARGET 'armle-v7/usr/lib/qt4/lib'
$flags = @('-V4.8.3,gcc_ntoarmv7le', '-lang-c++', '-Wc,-std=gnu++98', '-O2', '-Wall', '-Wextra', '-Wc,-Werror',
    '-I', $qt, '-I', (Join-Path $qt 'QtCore'), '-I', (Join-Path $qt 'QtNetwork'), '-I', $source,
    '-L', $qtLibraries, "-Wl,-rpath-link,$qtLibraries")
$cjson = Join-Path $staging 'cJSON.o'
& $qcc '-V4.8.3,gcc_ntoarmv7le' '-Wc,-std=gnu99' -DCJSON_NESTING_LIMIT=16 -O2 -c (Join-Path $repository 'src/native/vendor/cJSON.c') -o $cjson
if ($LASTEXITCODE -ne 0) { throw 'cJSON compilation failed.' }
$catalog = Join-Path $staging 'catalog.o'
& $qcc @flags -c (Join-Path $source 'catalog.cpp') -o $catalog
if ($LASTEXITCODE -ne 0) { throw 'Catalog compilation failed.' }
$generated = Join-Path $staging 'moc_applicationui.cpp'
& $moc (Join-Path $source 'applicationui.hpp') -o $generated
if ($LASTEXITCODE -ne 0) { throw 'Qt metaobject compilation failed.' }
$startupGenerated = Join-Path $staging 'moc_startupgate.cpp'
& $moc (Join-Path $source 'startupgate.hpp') -o $startupGenerated
if ($LASTEXITCODE -ne 0) { throw 'Startup gate metaobject compilation failed.' }
$libraries = @('-lQtCore', '-lcrypto', '-larchive', '-lsocket', '-lz', '-lbz2', '-lm')
& $qcc @flags (Join-Path $source 'worker.cpp') (Join-Path $source 'qnx-compat.cpp') $catalog $cjson @libraries -o (Join-Path $staging 'bcm-worker.exe')
if ($LASTEXITCODE -ne 0) { throw 'Root worker compilation failed.' }
Move-Item -LiteralPath (Join-Path $staging 'bcm-worker.exe') -Destination (Join-Path $staging 'bcm-worker')
& python -B (Join-Path $PSScriptRoot 'make-bcm-self-bootstrap.py') --stage $staging
if ($LASTEXITCODE -ne 0) { throw 'Embedded worker setup packaging failed.' }
& $qcc @flags (Join-Path $source 'main.cpp') (Join-Path $source 'applicationui.cpp') (Join-Path $source 'startupgate.cpp') (Join-Path $source 'qnx-compat.cpp') $generated $startupGenerated $catalog $cjson @libraries -lQtNetwork -lQtDeclarative -lbbcascades -lbb -lbbdevice -o (Join-Path $staging 'bcm-manager.exe')
if ($LASTEXITCODE -ne 0) { throw 'Cascades application compilation failed.' }
Move-Item -LiteralPath (Join-Path $staging 'bcm-manager.exe') -Destination (Join-Path $staging 'bcm-manager')
$artifacts = @()
foreach ($binary in @('bcm-worker', 'bcm-manager', 'bcm-fetch')) {
    $path = Join-Path $staging $binary
    $header = & $readelf -h $path
    if ($LASTEXITCODE -ne 0 -or -not ($header -match 'Machine:\s+ARM') -or -not ($header -match 'Class:\s+ELF32')) { throw "Unexpected executable ABI: $binary" }
    $dependencies = & $readelf -d $path
    if ($LASTEXITCODE -ne 0) { throw "Cannot inspect dependencies: $binary" }
    $artifacts += @{ name = $binary; sha256 = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant(); dependencies = @($dependencies | Select-String '\(NEEDED\)' | ForEach-Object { $_.Line.Trim() }) }
}
if ($JavaHome) { $env:PATH = (Join-Path $JavaHome 'bin') + ';' + $env:PATH }
if (-not (Get-Command java -ErrorAction SilentlyContinue)) { throw 'Java is required for the BAR packager; pass -JavaHome. Compiled binaries are retained in the build folder.' }
$temporaryBar = Join-Path $staging 'bcm-manager.bar'
Push-Location $staging
try {
    & $packager -package $temporaryBar bar-descriptor.xml
    if ($LASTEXITCODE -ne 0) { throw 'BAR packaging failed.' }
} finally { Pop-Location }
Move-Item -LiteralPath $temporaryBar -Destination $bar
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$temporaryBootstrap = Join-Path $staging 'bootstrap.zip'
$zipStream = [IO.File]::Open($temporaryBootstrap, [IO.FileMode]::CreateNew)
$zip = [IO.Compression.ZipArchive]::new($zipStream, [IO.Compression.ZipArchiveMode]::Create, $false)
try {
    $payloads = @{
        'MANIFEST' = [Text.Encoding]::ASCII.GetBytes("Package-Id: bcm-manager`n")
        'pkg.bar' = [IO.File]::ReadAllBytes($bar)
        'init/bcm-worker' = [IO.File]::ReadAllBytes((Join-Path $staging 'bcm-worker'))
        'init/config/package-verify.sh' = [IO.File]::ReadAllBytes((Join-Path $staging 'config/package-verify.sh'))
        'init/config/release-key.pem' = [IO.File]::ReadAllBytes((Join-Path $staging 'config/release-key.pem'))
        'init/trusted' = [Text.Encoding]::ASCII.GetBytes("bcm-worker`nconfig/package-verify.sh`n")
        'init/perms' = [Text.Encoding]::ASCII.GetBytes("bcm-worker:0:0:755`nconfig/package-verify.sh:0:0:755`nconfig/release-key.pem:0:0:644`ntrusted:0:0:600`nperms:0:0:600`n")
    }
    foreach ($name in @('MANIFEST', 'pkg.bar', 'init/bcm-worker', 'init/config/package-verify.sh', 'init/config/release-key.pem', 'init/trusted', 'init/perms')) {
        $entry = $zip.CreateEntry($name, [IO.Compression.CompressionLevel]::Optimal)
        $entry.ExternalAttributes = 0x8180 -shl 16
        $entry.LastWriteTime = [DateTimeOffset]::new(2000,1,1,0,0,0,[TimeSpan]::Zero)
        $destination = $entry.Open()
        try { $destination.Write($payloads[$name], 0, $payloads[$name].Length) } finally { $destination.Dispose() }
    }
} finally { $zip.Dispose(); $zipStream.Dispose() }
Move-Item -LiteralPath $temporaryBootstrap -Destination $bootstrap
$inputs = @{}
Get-ChildItem -LiteralPath $source -Recurse -File | ForEach-Object { $inputs[$_.FullName.Substring($source.Length + 1).Replace('\','/')] = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant() }
$receipt = @{ artifacts=$artifacts; sources=$inputs; goToolchain=$goImage; tlsCaSha256=(Get-FileHash -LiteralPath (Join-Path $staging 'config/tls-ca.pem') -Algorithm SHA256).Hash.ToLowerInvariant(); compilerSha256=(Get-FileHash -LiteralPath $qcc -Algorithm SHA256).Hash.ToLowerInvariant(); publicKeySha256=(Get-FileHash -LiteralPath (Join-Path $staging 'config/release-key.pem') -Algorithm SHA256).Hash.ToLowerInvariant(); vendorJsonSha256=(Get-FileHash -LiteralPath (Join-Path $repository 'src/native/vendor/cJSON.c') -Algorithm SHA256).Hash.ToLowerInvariant(); verifierSha256=(Get-FileHash -LiteralPath (Join-Path $repository 'scripts/package-verify.sh') -Algorithm SHA256).Hash.ToLowerInvariant(); barSha256=(Get-FileHash -LiteralPath $bar -Algorithm SHA256).Hash.ToLowerInvariant(); bootstrapSha256=(Get-FileHash -LiteralPath $bootstrap -Algorithm SHA256).Hash.ToLowerInvariant(); signing='Unsigned BAR for rooted-device installation; catalog signature is separate.' }
$receipt['version'] = $fullVersion
$receipt['barFile'] = [IO.Path]::GetFileName($bar)
$receipt['bootstrapFile'] = [IO.Path]::GetFileName($bootstrap)
$receiptJson = ($receipt | ConvertTo-Json -Depth 8) + "`n"
[IO.File]::WriteAllText($versionReceipt, $receiptJson, [Text.UTF8Encoding]::new($false))
if ($IsWindows -or $env:OS -eq 'Windows_NT') { & py -3 -B (Join-Path $PSScriptRoot 'verify-bcm-build.py') --receipt $versionReceipt --check-source }
else { & python3 -B (Join-Path $PSScriptRoot 'verify-bcm-build.py') --receipt $versionReceipt --check-source }
if ($LASTEXITCODE -ne 0) { throw 'Built artifacts failed final verification; latest-build pointer was not changed.' }
[IO.File]::WriteAllText((Join-Path $output 'build-receipt.json'), $receiptJson, [Text.UTF8Encoding]::new($false))
Write-Output "BAR: $bar"
Write-Output "Initial-install ZIP: $bootstrap"
Write-Output "Build files retained: $staging"
if ($Deploy) { & (Join-Path $PSScriptRoot 'deploy-bcm-manager.ps1') -DeviceHost $DeviceHost -Identity $Identity -Port $Port -Receipt $versionReceipt }
