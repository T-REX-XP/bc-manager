# Install addon ZIPs with the handset's own installer.
#
#   scp dist/<name>.zip root@<device>:/var/tmp/<name>.zip
#   ssh root@<device> /var/rootdata/installer /var/tmp/<name>.zip
#
# That is the whole model. Two rules sit on top of it:
#   * an installed package whose MANIFEST and shipped files already match is
#     left alone;
#   * a package that attaches its files through an adapter is detached before
#     the update and attached again straight away, so no update needs a reboot
#     and nobody has to type device commands.
[CmdletBinding(PositionalBinding = $false)]
param(
    [Parameter(Mandatory = $true)]
    [Alias('Host')]
    [ValidatePattern('^[A-Za-z0-9][A-Za-z0-9.:-]*$')]
    [string]$DeviceHost,

    [string]$Identity = $env:BB10_SSH_IDENTITY,

    [ValidateRange(1, 65535)]
    [int]$Port = 22,

    [Parameter(Position = 0, ValueFromRemainingArguments = $true)]
    [string[]]$Names
)

$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
$Dist = Join-Path $Root 'dist'

if ([string]::IsNullOrWhiteSpace($Identity)) {
    throw 'Supply -Identity <client-private-key> or set BB10_SSH_IDENTITY.'
}
if (-not (Test-Path -LiteralPath $Identity -PathType Leaf)) {
    throw "Client private key does not exist: $Identity"
}
# Do not inspect, print, copy or alter the private key.
$IdentityPath = (Resolve-Path -LiteralPath $Identity).ProviderPath

$Bundle = @(Get-ChildItem -LiteralPath $Dist -Filter '*.zip' -File -ErrorAction SilentlyContinue |
    Sort-Object Name)
if (-not $Names) { $Names = @($Bundle | ForEach-Object { $_.BaseName }) }
if (-not $Names) { throw 'Select at least one package.' }

$Ssh = Get-Command ssh -ErrorAction Stop
$Scp = Get-Command scp -ErrorAction Stop
$Options = @(
    '-i', $IdentityPath,
    '-o', 'BatchMode=yes',
    '-o', 'IdentitiesOnly=yes',
    '-o', 'ConnectTimeout=10',
    '-o', 'StrictHostKeyChecking=accept-new',
    '-o', 'HostKeyAlgorithms=+ssh-rsa',
    '-o', 'PubkeyAcceptedAlgorithms=+ssh-rsa',
    '-o', 'MACs=+hmac-sha1',
    '-o', 'Ciphers=aes128-ctr',
    # OpenSSH 10+ warns about post-quantum key exchange on stderr; keep it out
    # of the captured installer output.
    '-o', 'LogLevel=ERROR'
)
$SshOptions = @('-n', '-T', '-p', "$Port") + $Options
$ScpOptions = @('-O', '-P', "$Port") + $Options
$Destination = "root@$DeviceHost"
$ScpHost = if ($DeviceHost.Contains(':')) { "[$DeviceHost]" } else { $DeviceHost }

function Invoke-Remote {
    param([string]$Command)    $remote = $Command
    # Legacy Windows native argument passing drops embedded shell quotes.
    if ($Ssh.CommandType -eq 'Application' -and $env:OS -eq 'Windows_NT' -and
        ($PSVersionTable.PSVersion -lt [version]'7.3' -or $PSNativeCommandArgumentPassing -eq 'Legacy')) {
        $remote = $Command.Replace('"', '\"')
    }
    $previous = $ErrorActionPreference
    try {
        $ErrorActionPreference = 'Continue'
        $output = @(& $Ssh @SshOptions $Destination $remote 2>&1)
        $result = $LASTEXITCODE
    }
    finally { $ErrorActionPreference = $previous }
    if ($result -ne 0) { throw "Device command failed (exit $result): $Command`n$($output -join "`n")" }
    $output | ForEach-Object { $_ }
}

Add-Type -AssemblyName System.IO.Compression.FileSystem
function Reset-MappedTargets {
    # The installer copies a stock file before patching it. When that path is
    # still a link into an addon, the copy would read the addon's own output and
    # fail (or truncate it); put the same bytes back as a real file first. An
    # adapter re-maps its files after the install, so nothing is lost.
    param($Package, [string]$Name)
    if ($Package.Targets.Count -eq 0) { return }
    $list = ($Package.Targets -join ' ')
    $staged = "/var/tmp/$Name-target"
    # Legacy Windows argument passing mangles embedded double quotes, so the
    # remote loop is built without any: these paths never contain a space.
    $command = "for t in $list; do " +
        "if test -L `$t && ls -l `$t 2>/dev/null | grep -q -e '-> /var/addons/'; then " +
        "cp -p `$t $staged && rm -f `$t && cp -p $staged `$t && rm -f $staged; fi; done"
    try { Invoke-Remote $command | Out-Null }
    catch { throw "$Name : a patched file could not be written back as a real file.`n$($_.Exception.Message)" }
}
function Read-ZipText {
    param($Archive, [string]$Name)
    $entry = $Archive.GetEntry($Name)
    if ($null -eq $entry) { return $null }
    $reader = [IO.StreamReader]::new($entry.Open())
    try { $reader.ReadToEnd() } finally { $reader.Dispose() }
}

function Get-PackageInfo {
    param([string]$Archive)
    if (-not (Test-Path -LiteralPath $Archive -PathType Leaf)) { throw "Missing package archive: $Archive" }
    $zip = [IO.Compression.ZipFile]::OpenRead($Archive)
    try {
        $manifest = Read-ZipText $zip 'MANIFEST'
        if (-not $manifest) { $manifest = Read-ZipText $zip 'MANIFEST.MF' }
        if (-not $manifest) { throw "Package has no MANIFEST: $Archive" }
        $id = @([regex]::Matches($manifest, '(?m)^Package-Id:([^\r\n]*)\r?$'))
        if ($id.Count -ne 1 -or $id[0].Groups[1].Value -cnotmatch '^ [A-Za-z0-9][A-Za-z0-9._-]*$') {
            throw "MANIFEST must contain one safe Package-Id: $Archive"
        }
        $links = 0
        $targets = @()
        foreach ($stage in @('data', 'init')) {
            $declared = Read-ZipText $zip "$stage/links"
            if ($declared) { $links += @($declared -split "\n?\n" | Where-Object { $_ -cmatch '^ln:' }).Count }
            $patch = Read-ZipText $zip "$stage/patch"
            if ($patch) {
                foreach ($line in ($patch -split "\n")) {
                    if ($line -cmatch '^!?(/[A-Za-z0-9_./+-]*)\r?$') { $targets += $Matches[1] }
                }
            }
        }
        # The release that built this package: an install without it is older.
        # The handset installer copies data/ verbatim, so the release marker that
        # reaches the device is data/RELEASE; RELEASE alone never leaves the ZIP.
        $release = Read-ZipText $zip 'data/RELEASE'
        if (-not $release) { $release = Read-ZipText $zip 'RELEASE' }
        if ($release) { $release = ($release -replace "`r", '').Trim() } else { $release = '' }

        # An adapter package attaches its files from init/<name>-adapter.
        $adapter = ''
        foreach ($entry in $zip.Entries) {
            if ($entry.FullName -cmatch '^init/[A-Za-z0-9._-]+-adapter$') { $adapter = $entry.FullName }
        }
        [PSCustomObject]@{
            Path     = $Archive
            Id       = $id[0].Groups[1].Value.Substring(1)
            Adapter  = $adapter
            Release  = $release
            Targets  = $targets
            Manifest = ($manifest -replace "`r`n", "`n").Trim()
            # Packages that register no mapping have no links file when healthy.
            Maps     = ($targets.Count -gt 0 -or $links -gt 0)
        }
    }
    finally { $zip.Dispose() }
}

function Get-PackageState {
    param($Package)
    # Single-quoted shell text: nothing here may be evaluated by PowerShell.
    $mapped = ''
    if ($Package.Targets.Count -gt 0) {
        $list = ($Package.Targets -join ' ')
        $mapped = "for t in $list; do if test -L `$t; then " +
            "if ls -l `$t 2>/dev/null | grep -q -e '-> /var/addons/'; then echo mapped=yes; break; fi; fi; done; "
    }
    $probe = "d=/var/addons/$($Package.Id); " +
        'if test -d $d; then echo dir=yes; else echo dir=no; fi; ' +
        'if test -e $d/data/links -o -e $d/init/links; then echo links=yes; else echo links=no; fi; ' +
        'echo release=`cat $d/data/RELEASE 2>/dev/null || cat $d/RELEASE 2>/dev/null`; ' +
        $mapped +
        'cat $d/MANIFEST 2>/dev/null; echo; echo MANIFEST-END'
    $output = @(Invoke-Remote $probe)
    $state = @{ dir = 'no'; links = 'no'; release = ''; mapped = $false }
    $manifest = @()
    foreach ($line in $output) {
        if ($line -ceq 'MANIFEST-END') { continue }
        if ($line -match '^(dir|links)=(yes|no)$') { $state[$Matches[1]] = $Matches[2]; continue }
        if ($line -match '^release=(.*)$') { $state.release = $Matches[1].Trim(); continue }
        if ($line -ceq 'mapped=yes') { $state.mapped = $true; continue }
        $manifest += "$line"
    }
    [PSCustomObject]@{
        Directory = $state.dir -eq 'yes'
        Links     = $state.links -eq 'yes'
        Release   = $state.release
        Mapped    = $state.mapped
        Manifest  = ($manifest -join "`n").Trim()
    }
}

# One line per addon, so the banner says what this bundle actually changes.
$About = @{
    appworld         = 'App World browsing and downloads through the bridge'
    bbid             = 'BlackBerry ID sign-in repair'
    geolocation      = 'Location fix requests through the bridge'
    maps             = 'Maps tiles and guidance through the bridge'
    'neo-bridge'     = 'Local TLS bridge and hostname interception'
    uds_register     = 'BlackBerry Hub account registration tool'
    'vpn-profile-sync' = 'VPN profiles stay in sync with the bridge'
    weather          = 'Weather data through the bridge'
}
$Version = ''
$versionFile = Join-Path $Root 'VERSION'
if (Test-Path -LiteralPath $versionFile -PathType Leaf) {
    $Version = ((Get-Content -LiteralPath $versionFile -TotalCount 1) -replace "`r", '').Trim()
}
# The berry cluster is plain ASCII so any terminal and any handset prints it.
$Title = if ($Version) { "BB10 Patcher4 addons $Version" } else { 'BB10 Patcher4 addons' }
Write-Output "  o o   $Title"
Write-Output ' o @ o  by BlackCurrant'
Write-Output '  o o'
Write-Output ''
Write-Output "Addon bundle for BlackBerry 10 ($($Bundle.Count) packages)"
Write-Output ''
foreach ($archive in $Bundle) {
    $text = if ($About.ContainsKey($archive.BaseName)) { $About[$archive.BaseName] } else { 'addon package' }
    Write-Output ('  {0,-17} {1}' -f $archive.BaseName, $text)
}
Write-Output ''

# These packages need the staged AutoRoot v4 installer (cksum crc:size).
Write-Output "Handset $DeviceHost : connecting"
try {
    Invoke-Remote ('set -- $(cksum /var/rootdata/installer); ' +
        "test `"`$1:`$2`" = 179555522:35156 || { echo 'Native installer mismatch: staged AutoRoot v4 (35156 bytes) is required' >&2; exit 1; }; " +
        'test -x /var/rootdata/installer -a -d /var/tmp -a -d /var/addons') | Out-Null
}
catch {
    # The connect failure is the message; the raw ssh command is noise here.
    [Console]::Error.WriteLine(
        "Cannot reach $DeviceHost over SSH. Check the address, that the handset is on" +
        [Environment]::NewLine + 'the network, and -Identity.')
    exit 1
}

Write-Output "Handset $DeviceHost : installer verified"
Write-Output ("Packages: " + ($Names -join ' '))
Write-Output ''

function Get-PrefixMappings {
    # The adapter reports success even when it leaves one of its declared
    # prefixes unattached, and an app whose config is not mapped fails on
    # launch. Count what is really attached so a broken overlay is visible and
    # can be repaired instead of being reported as up to date.
    param($Package)
    $zip = [IO.Compression.ZipFile]::OpenRead($Package.Path)
    try { $text = Read-ZipText $zip 'data/prefixes' } finally { $zip.Dispose() }
    if (-not $text) { return $null }
    $declared = @($text -split '\r?\n' | Where-Object { $_ -cmatch '^ln:[^:]+:.+' })
    $total = $declared.Count
    if ($total -eq 0) { return $null }
    $destinations = @($declared | ForEach-Object { ($_ -split ':')[-1] })
    $list = ($destinations -join ' ')
    $ok = 0
    try {
        $answer = @(Invoke-Remote ("ok=0; for d in $list; do " +
            "if test -L `$d && ls -l `$d 2>/dev/null | grep -q -e '-> /var/addons/'; then ok=`$((ok+1)); fi; done; echo `$ok"))
        $ok = [int]($answer[-1])
    }
    catch { $ok = 0 }
    [PSCustomObject]@{ Ok = $ok; Total = $total }
}

function Get-RecipeBlocks {
    # A stage's patch file names one source per block, followed by the byte
    # pairs that take it from the stock build to this release's build.
    param($Package, [string]$Stage)
    $zip = [IO.Compression.ZipFile]::OpenRead($Package.Path)
    try { $text = Read-ZipText $zip "$Stage/patch" } finally { $zip.Dispose() }
    if (-not $text) { return @() }
    $blocks = New-Object System.Collections.Generic.List[object]
    $current = $null
    foreach ($line in ($text -split '\r?\n')) {
        if ($line -cmatch '^!?(/[A-Za-z0-9_./+-]*)\r?$') {
            $current = [PSCustomObject]@{
                Source  = $Matches[1]
                Entries = New-Object System.Collections.Generic.List[object]
            }
            $blocks.Add($current)
            continue
        }
        if ($null -eq $current) { continue }
        if ($line -cmatch '^0x([0-9A-Fa-f]+):\s*0x([0-9A-Fa-f]+)\s+0x([0-9A-Fa-f]+)\s*$') {
            $current.Entries.Add([PSCustomObject]@{
                Offset  = [Convert]::ToInt32($Matches[1], 16)
                Expected = [Convert]::ToByte($Matches[2], 16)
                Desired  = [Convert]::ToByte($Matches[3], 16)
            })
        }
    }
    $blocks
}

function Get-PrefixMembers {
    # The addon members an adapter maps over the stock app, with the
    # destinations they are attached to.
    param($Package)
    $zip = [IO.Compression.ZipFile]::OpenRead($Package.Path)
    try { $text = Read-ZipText $zip 'data/prefixes' } finally { $zip.Dispose() }
    if (-not $text) { return @() }
    @($text -split '\r?\n' | Where-Object { $_ -cmatch '^ln:[^:]+:.+' } | ForEach-Object {
        $parts = $_ -csplit ':', 3
        [PSCustomObject]@{ Member = $parts[1]; Destination = $parts[2] }
    })
}

function Test-AdapterOutputs {
    # An adapter maps the files its recipe patched over the stock app. Those
    # bytes are this release's only if they were rebuilt from the stock file; a
    # phone migrated from an older pack can carry that pack's patched files
    # instead, mapped and current looking, while the app runs them. Verify what
    # the app reads; a recipe source with no mapped member has nothing to check.
    param($Package, $Blocks, [string]$Work)
    $members = Get-PrefixMembers $Package
    $checked = 0
    foreach ($block in $Blocks) {
        $member = $null
        $base = [IO.Path]::GetFileName($block.Source)
        foreach ($entry in $members) {
            if ([IO.Path]::GetFileName($entry.Member) -ceq $base) { $member = $entry.Member }
        }
        if (-not $member) { continue }
        $local = Join-Path $Work ("recipe-" + $Package.Id + "-" + $base)
        if (-not (Get-RemoteFile "/var/addons/$($Package.Id)/data/$member" $local)) { return $false }
        $bytes = [IO.File]::ReadAllBytes($local)
        foreach ($entry in $block.Entries) {
            if ($entry.Offset -ge $bytes.Length) { return $false }
            if ($bytes[$entry.Offset] -ne $entry.Desired) { return $false }
        }
        $checked++
    }
    # Nothing matched means there is nothing to verify either way.
    return $true
}

function Get-Crc32 {
    # POSIX cksum: the MSB-first CRC-32 of the bytes with the byte count
    # folded in last, complemented. Byte arithmetic stays in uint32.
    param([byte[]]$Bytes)
    if (-not $script:Crc32Table) {
        $script:Crc32Table = @(for ($i = 0; $i -lt 256; $i++) {
            $c = [uint32]($i * 16777216)
            for ($k = 0; $k -lt 8; $k++) {
                $high = ($c -band [uint32]2147483648) -ne 0
                $c = [uint32]((([long]$c * 2) -band 4294967295))
                if ($high) { $c = [uint32]($c -bxor [uint32]79764919) }
            }
            $c
        })
    }
    $crc = [uint32]0
    foreach ($byte in $Bytes) {
        $index = [int]((([long]$crc -shr 24) -bxor $byte) -band 255)
        $crc = [uint32]((([long]$crc * 256) -band 4294967295) -bxor $script:Crc32Table[$index])
    }
    $n = $Bytes.Length
    while ($n -gt 0) {
        $index = [int]((([long]$crc -shr 24) -bxor ($n -band 255)) -band 255)
        $crc = [uint32]((([long]$crc * 256) -band 4294967295) -bxor $script:Crc32Table[$index])
        $n = $n -shr 8
    }
    return [uint32]($crc -bxor [uint32]4294967295)
}

function Test-ShippedFiles {
    # Release and MANIFEST match can still hide stale bytes: a rebuilt bundle
    # may ship new files under the same version string. Compare every shipped
    # member with the installed copy before trusting it.
    param($Package)
    if (-not $script:Crc32Table) { $null = Get-Crc32 ([byte[]]@()) }
    $expected = @{}
    $zip = [IO.Compression.ZipFile]::OpenRead($Package.Path)
    try {
        foreach ($entry in $zip.Entries) {
            $name = $entry.FullName
            if ($name -ceq 'RELEASE' -or $name -ceq 'data/RELEASE' -or $name.EndsWith('/')) { continue }
            if ($name -cnotmatch '^(MANIFEST|init/|data/)') { continue }
            $stream = $entry.Open()
            try {
                $copy = [IO.MemoryStream]::new()
                $stream.CopyTo($copy)
                $bytes = $copy.ToArray()
            }
            finally { $stream.Dispose() }
            $expected[$name] = '{0} {1}' -f (Get-Crc32 $bytes), $bytes.Length
        }
    }
    finally { $zip.Dispose() }
    if ($expected.Count -eq 0) { return $true }
    $list = ($expected.Keys -join ' ')
    $probe = 'd=/var/addons/' + $Package.Id + '; for f in ' + $list + '; do if test -f "$d/$f"; then cksum "$d/$f"; else echo "missing $f"; fi; done'
    $output = @(Invoke-Remote $probe)
    $prefix = "/var/addons/$($Package.Id)/"
    $seen = @{}
    foreach ($line in $output) {
        if ($line -cmatch '^missing (.+)$') { return $false }
        if ($line -cmatch '^(\d+)[ \t]+(\d+)[ \t]+(.+)$') {
            $file = $Matches[3]
            if (-not $file.StartsWith($prefix, [StringComparison]::Ordinal)) { continue }
            $seen[$file.Substring($prefix.Length)] = "$($Matches[1]) $($Matches[2])"
        }
    }
    foreach ($name in $expected.Keys) {
        if (-not $seen.ContainsKey($name)) { return $false }
        if ($seen[$name] -cne $expected[$name]) { return $false }
    }
    return $true
}

function Resolve-DevicePath {
    # A recipe source is mapped into an addon on a patched phone; the real file
    # is what the mapping points at.
    param([string]$Path)
    try {
        $listing = @(Invoke-Remote "ls -l $Path 2>/dev/null")
    }
    catch { return $null }
    if ($listing.Count -eq 0) { return $null }
    $line = $listing[0]
    if ($line -match ' -> (.+)$') { return $Matches[1].Trim() }
    return $Path
}

function Get-RemoteFile {
    param([string]$Path, [string]$Local)
    & $Scp @ScpOptions "root@${ScpHost}:$Path" $Local 2>&1 | Out-Null
    return ($LASTEXITCODE -eq 0 -and (Test-Path -LiteralPath $Local))
}

function Set-RemoteFile {
    param([string]$Local, [string]$Path, [string]$Mode)
    $staged = "/var/tmp/$([IO.Path]::GetFileName($Local))-staged"
    & $Scp @ScpOptions $Local "root@${ScpHost}:$staged" 2>&1 | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "upload failed for $Path" }
    # A file a running service holds open cannot be overwritten in place; move
    # the new copy over it instead and let the service pick it up when it
    # restarts. The mapping is path based, so it keeps resolving.
    $moved = $false
    try { Invoke-Remote "cat $staged > $Path && chmod $Mode $Path && rm -f $staged" | Out-Null }
    catch {
        Invoke-Remote ("cp $staged $Path.new && chmod $Mode $Path.new && " +
            "mv $Path.new $Path && rm -f $staged") | Out-Null
        $moved = $true
    }
    return $moved
}

function Repair-RecipeFile {
    # Bring a file that an older pack already replaced up to this release: the
    # declared offsets that still hold neither the stock nor the release byte
    # are the previous patch, and the release byte is what belongs there.
    param($Package, $Block, [string]$Name, [string]$Work)
    $mapped = Resolve-DevicePath $Block.Source
    if (-not $mapped) { return $null }
    $local = Join-Path $Work ("recipe-" + $Package.Id + "-" + [IO.Path]::GetFileName($Block.Source))
    if (-not (Get-RemoteFile $mapped $local)) { return $null }
    $bytes = [IO.File]::ReadAllBytes($local)
    $desired = 0; $stock = 0; $other = New-Object System.Collections.Generic.List[object]
    foreach ($entry in $Block.Entries) {
        if ($entry.Offset -ge $bytes.Length) { return $null }
        $value = $bytes[$entry.Offset]
        if ($value -eq $entry.Desired) { $desired++; continue }
        if ($value -eq $entry.Expected) { $stock++; continue }
        $other.Add($entry)
    }
    $info = [PSCustomObject]@{ Path = $mapped; Desired = $desired; Stock = $stock; Other = $other.Count; Total = $Block.Entries.Count }
    if ($desired -eq $Block.Entries.Count) { return [PSCustomObject]@{ Info = $info; Changed = 0 } }
    # Only finish a file that already looks like this recipe's input or output.
    $known = $desired + $stock + $other.Count
    if ($known -gt 0 -and ($desired + $stock) -lt [Math]::Ceiling($known * 0.7)) { return [PSCustomObject]@{ Info = $info; Changed = 0; Doubtful = $true } }
    foreach ($entry in $Block.Entries) { $bytes[$entry.Offset] = $entry.Desired }
    [IO.File]::WriteAllBytes($local, $bytes)
    $mode = '755'
    $moved = Set-RemoteFile $local $mapped $mode
    [PSCustomObject]@{ Info = $info; Changed = $Block.Entries.Count - $desired; Deferred = $moved }
}

$todo = @()
$already = 0
$kept = 0
$index = 0
# One scratch directory for the whole run: the check phase reads files from the
# handset before anything is uploaded.
$Work = Join-Path ([IO.Path]::GetTempPath()) ('bb10-install-' + [Guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $Work -Force
try {
foreach ($name in $Names) {
    $index++
    Write-Output "[$index/$($Names.Count)] $name : checking"
    $package = Get-PackageInfo (Join-Path $Dist "$name.zip")
    $state = Get-PackageState $package
    # A package without its own release member came from an older pack (the
    # patch2 era), so its installed files are never assumed to be current.
    $current = ($package.Release -ne '' -and $state.Release -ceq $package.Release)
    $mappings = if ($state.Directory -and $package.Adapter) { Get-PrefixMappings $package } else { $null }
    $incomplete = ($null -ne $mappings -and $mappings.Ok -lt $mappings.Total)
    if ($state.Directory -and $current -and $state.Manifest -ceq $package.Manifest -and
        ($state.Links -or -not $package.Maps)) {
        if ($incomplete) {
            # Installed and current, but the app cannot see its files: attach
            # again instead of uploading anything.
            Write-Output "      $name : $($mappings.Ok) of $($mappings.Total) files mapped, attaching"
            $todo += [PSCustomObject]@{ Name = $name; Package = $package; Adapter = $package.Adapter; Repair = $true }
            continue
        }
        if ($package.Adapter) {
            # An adapter package also has to have this release's bytes in the
            # files it maps: a migration from an older pack can leave its
            # patched files behind, mapped and current looking, while the app
            # runs them.
            $blocks = @()
            foreach ($stage in @('data', 'init')) { $blocks += @(Get-RecipeBlocks $package $stage) }
            if ($blocks.Count -gt 0 -and -not (Test-AdapterOutputs $package $blocks $Work)) {
                Write-Output "      $name : its patched files are from an older pack, updating"
                $todo += [PSCustomObject]@{ Name = $name; Package = $package; Adapter = $package.Adapter }
                continue
            }
        }
        # A rebuilt bundle can ship new bytes under the same version string:
        # compare the installed files before trusting them.
        if (-not (Test-ShippedFiles $package)) {
            Write-Output "      $name : installed files differ, updating"
            $todo += [PSCustomObject]@{ Name = $name; Package = $package; Adapter = $package.Adapter }
            continue
        }
        Write-Output "      $name : already installed, left alone"
        $already++
        continue
    }
    # A package that is already installed and attaches its files through an
    # adapter has to be detached before the installer copies the stock file.
    # A recipe target that already resolves into this addon means the stock
    # file it patches is gone: running the recipe again would copy the addon
    # file onto itself. Keep those patched files and report it.
    $adapter = if ($state.Directory) { $package.Adapter } else { '' }
    if ($state.Mapped -and -not $adapter) {
        # The stock file this package patches was replaced by an older pack.
        # Its bytes are checked against this release instead of being skipped.
        $blocks = @()
        foreach ($stage in @('data', 'init')) { $blocks += @(Get-RecipeBlocks $package $stage) }
        if ($blocks.Count -eq 0) {
            Write-Output "      $name : patched from the stock app already, kept"
            $kept++
            continue
        }
        Write-Output "      $name : patched by an older pack, checking its files"
        $todo += [PSCustomObject]@{ Name = $name; Package = $package; Adapter = ''; Verify = $blocks }
        continue
    }
    # Say what the check found, so an update from an older pack reads as one.
    if ($state.Directory -and -not $current) {
        Write-Output "      $name : patched by an older pack, updating"
    } elseif ($state.Directory -and $state.Manifest -cne $package.Manifest) {
        Write-Output "      $name : installed files differ, updating"
    } else {
        Write-Output "      $name : will install"
    }
    $todo += [PSCustomObject]@{ Name = $name; Package = $package; Adapter = $adapter }
}

if ($todo.Count -eq 0) {
    Write-Output ''
    $summary = "Everything is up to date: $already already installed"
    if ($kept -gt 0) { $summary += ", $kept kept" }
    Write-Output "$summary."
    return
}
Write-Output ''

$installed = 0
foreach ($item in $todo) {
    $name = $item.Name
    $package = $item.Package
    $archive = $package.Path
    $remote = "/var/tmp/$name.zip"
    if ($item.Verify) {
        # Only files this release owns are touched; nothing is uploaded to the
        # installer and no stock file is needed.
        $changed = 0
        $doubtful = 0
        $deferred = $false
        $checked = 0
        foreach ($block in $item.Verify) {
            $result = Repair-RecipeFile $package $block $name $Work
            if ($null -eq $result) { continue }
            $checked++
            $changed += $result.Changed
            if ($result.Doubtful) { $doubtful++ }
            if ($result.Deferred) { $deferred = $true }
        }
        if ($checked -eq 0) {
            Write-Output "      $name : patched from the stock app already, kept"
            $kept++
            continue
        }
        if ($doubtful -gt 0) {
            Write-Output "      $name : its patched file is not this release, kept"
            $kept++
            continue
        }
        if ($deferred) {
            Write-Output "      $name : migrated its patched file ($changed bytes, in use)"
        } elseif ($changed -gt 0) {
            Write-Output "      $name : migrated its patched file ($changed bytes)"
        } else {
            Write-Output "      $name : patched files are current"
        }
        Write-Output "      $name : done"
        $installed++
        continue
    }
    if ($item.Repair) {
        # Only the app's view of its files is broken; nothing is uploaded.
        $adapterName = Split-Path -Leaf $item.Adapter
        Write-Output "      $name : attaching its files"
        try { Invoke-Remote "cd /var/addons/$($package.Id)/init && ./$adapterName addon-start" | Out-Null }
        catch { throw "$name : the files could not be attached.`n$($_.Exception.Message)" }
        $mappings = Get-PrefixMappings $package
        Write-Output "      $name : $($mappings.Ok) of $($mappings.Total) files mapped"
        if ($mappings.Ok -lt $mappings.Total) {
            [Console]::Error.WriteLine("      $name : some files stay unmapped until the handset restarts")
        }
        Write-Output "      $name : done"
        $installed++
        continue
    }
    if ($item.Adapter) {
        # The adapter maps the package's files over the stock ones: detach it so
        # the installer copies the stock file and not its own output, then
        # attach the new files again. The adapter itself is refreshed in place
        # first, because a replaced file loses the path trust it needs to run.
        $adapterName = Split-Path -Leaf $item.Adapter
        $installedAdapter = "/var/addons/$($package.Id)/$($item.Adapter)"
        try { $present = @(Invoke-Remote "test -f $installedAdapter && echo present") -contains 'present' }
        catch { $present = $false }
        if ($present) {
            Write-Output "      $name : refreshing its adapter"
            $staged = Join-Path ([IO.Path]::GetTempPath()) ("$name-adapter-" + [Guid]::NewGuid().ToString('N'))
            try {
                $zip = [IO.Compression.ZipFile]::OpenRead($archive)
                try {
                    $entry = $zip.GetEntry($item.Adapter)
                    if ($null -eq $entry) { throw "Package has no $($item.Adapter): $archive" }
                    $source = $entry.Open()
                    $target = [IO.File]::Create($staged)
                    try { $source.CopyTo($target) } finally { $target.Dispose(); $source.Dispose() }
                }
                finally { $zip.Dispose() }
                & $Scp @ScpOptions $staged "root@${ScpHost}:/var/tmp/$name-adapter"
                if ($LASTEXITCODE -ne 0) { throw "Upload failed for $name adapter (exit $LASTEXITCODE)." }
            }
            finally { if (Test-Path -LiteralPath $staged) { Remove-Item -LiteralPath $staged -Force } }
            try {
                Invoke-Remote ("cat /var/tmp/$name-adapter > $installedAdapter && " +
                    "chmod 700 $installedAdapter && rm -f /var/tmp/$name-adapter") | Out-Null
            }
            catch { throw "$name : the adapter could not be refreshed.`n$($_.Exception.Message)" }
            Write-Output "      $name : detaching the old files"
            try { Invoke-Remote "cd /var/addons/$($package.Id)/init && ./$adapterName addon-detach" | Out-Null }
            catch { throw "$name : the old file mapping could not be detached.`n$($_.Exception.Message)" }
        }
    }
    Reset-MappedTargets $package $name
    # A supervised service holds its executable open, so the device installer
    # cannot replace a file it is running: the service is stopped before its
    # files are copied and started again once they are in place. start.sh
    # scripts that supervise themselves carry --foreground.
    $zip = [IO.Compression.ZipFile]::OpenRead($archive)
    try {
        $startup = Read-ZipText $zip 'init/start.sh'
        $trusted = Read-ZipText $zip 'init/trusted'
    }
    finally { $zip.Dispose() }
    $service = if ($trusted) { @($trusted -split '\r?\n')[0] } else { '' }
    $supervised = ($startup -and $startup.Contains('--foreground') -and $service -and -not $service.Contains('/'))
    if ($supervised) {
        Write-Output "      $name : stopping its service for the update"
        # slay reports a missing process, so the stop never fails: a service
        # that is already down is what an interrupted update leaves behind.
        Invoke-Remote ("cd /var/addons/$($package.Id)/init; " +
            "pidin a 2>/dev/null | sed -n 's/^ *\([0-9]*\).*start.sh --foreground.*/\1/p' | " +
            "while read -r old; do slay `$old 2>/dev/null; done; " +
            "slay $service 2>/dev/null; exit 0") | Out-Null
    }
    Write-Output "      $name : installing"
    & $Scp @ScpOptions $archive "root@${ScpHost}:$remote"
    if ($LASTEXITCODE -ne 0) { throw "Upload failed for $name (exit $LASTEXITCODE)." }
    try {
        $output = @(Invoke-Remote "/var/rootdata/installer $remote")
        $problems = @($output | Where-Object { "$_" -match '(^|\s)(Error|Warning):' })
        # The stock file a recipe patches is gone once the addon replaced it, so
        # a patch that finds its own bytes already applied is expected here.
        $applied = @($problems | Where-Object { "$_" -match 'Byte mismatch at address|Failed to read byte at address' })
        # An adapter package ships its own payload in data/ and the installer
        # merges that tree before it runs the recipe, so a recipe that cannot be
        # regenerated from an OEM file the adapter already replaced is harmless
        # as long as the merged payload is there.
        if ($item.Adapter) {
            foreach ($line in @($problems | Where-Object { "$_" -match "Failed to copy target file '.*' to '([^']+)'" })) {
                $null = $line -match "Failed to copy target file '.*' to '([^']+)'"
                $shipped = $Matches[1]
                $keptPresent = $false
                try { $keptPresent = @(Invoke-Remote "test -s $shipped && echo kept") -contains 'kept' } catch { $keptPresent = $false }
                if ($keptPresent) {
                    $applied += $line
                    Write-Output "      $name : kept its shipped files"
                }
            }
        }
        $fatal = @($problems | Where-Object { $applied -notcontains $_ })
        if ($fatal.Count -gt 0) { throw "The installer reported a problem for ${name}:`n$($fatal -join "`n")" }
        if ($applied.Count -gt 0) { Write-Output "      $name : kept its already patched files" }
    }
    finally {
        try { Invoke-Remote "rm -f $remote" | Out-Null } catch { }
    }
    if ($supervised) {
        # The old process is gone and its files are replaced; start the
        # installed service and confirm it came back before moving on.
        Write-Output "      $name : starting its service again"
        Invoke-Remote ("cd /var/addons/$($package.Id)/init; ./start.sh") | Out-Null
        Start-Sleep -Seconds 4
        try { Invoke-Remote "pidin 2>/dev/null | grep -q -e './$service'" | Out-Null }
        catch { throw "$name : its service did not come back." }
        Write-Output "      $name : service restarted"
    }
    if ($item.Adapter) {
        Write-Output "      $name : attaching the new files"
        try { Invoke-Remote "cd /var/addons/$($package.Id)/init && ./$adapterName addon-start" | Out-Null }
        catch {
            [Console]::Error.WriteLine("      $name : attaches when the handset starts")
        }
        # The adapter does not fail when a prefix stays unattached, so check the
        # mappings it declares and give it one more try before reporting.
        $mappings = Get-PrefixMappings $package
        if ($null -ne $mappings) {
            if ($mappings.Ok -lt $mappings.Total) {
                try { Invoke-Remote "cd /var/addons/$($package.Id)/init && ./$adapterName addon-start" | Out-Null } catch { }
                $mappings = Get-PrefixMappings $package
            }
            Write-Output "      $name : $($mappings.Ok) of $($mappings.Total) files mapped"
            if ($mappings.Ok -lt $mappings.Total) {
                [Console]::Error.WriteLine("      $name : some files stay unmapped until the handset restarts")
            }
        }
        # The recipe had the stock file to work from, so what the app reads now
        # must be this release's bytes; anything else means it still runs the
        # old pack's files.
        $blocks = @()
        foreach ($stage in @('data', 'init')) { $blocks += @(Get-RecipeBlocks $package $stage) }
        if ($blocks.Count -gt 0 -and -not (Test-AdapterOutputs $package $blocks $Work)) {
            throw "$name : its patched files could not be rebuilt from the stock app."
        }
    }
    Write-Output "      $name : done"
    $installed++
}
}
finally { Remove-Item -LiteralPath $Work -Recurse -Force -ErrorAction SilentlyContinue }

Write-Output ''
$summary = "Done: $installed installed"
if ($already -gt 0) { $summary += ", $already already installed" }
if ($kept -gt 0) { $summary += ", $kept kept" }
Write-Output "$summary."
