# Install a matched BC Manager BAR/root worker using the shared native installer.
[CmdletBinding(SupportsShouldProcess = $true, PositionalBinding = $false)]
param(
    [Parameter(Mandatory = $true)][Alias('Host')][ValidatePattern('^[A-Za-z0-9][A-Za-z0-9.:-]*$')][string]$DeviceHost,
    [string]$Identity = $env:BB10_SSH_IDENTITY,
    [ValidateRange(1,65535)][int]$Port = 22,
    [string]$Receipt,
    [switch]$VerifyOnly,
    [switch]$Reinstall
)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
if (-not $Receipt) { $Receipt = Join-Path $repository 'dist/bcm-manager/build-receipt.json' }
if ($VerifyOnly -and $Reinstall) { throw 'VerifyOnly and Reinstall cannot be combined.' }
if (-not $Identity -or -not (Test-Path -LiteralPath $Identity -PathType Leaf)) { throw 'Supply -Identity or BB10_SSH_IDENTITY with the existing SSH client key.' }
# Authentication uses only this path; never inspect, print or copy its contents.
$identityPath = (Resolve-Path -LiteralPath $Identity).ProviderPath
$planPath = Join-Path ([IO.Path]::GetTempPath()) ('bcm-deploy-plan-' + [Guid]::NewGuid().ToString('N') + '.json')
$aliasPath = $null
try {
    if ($IsWindows -or $env:OS -eq 'Windows_NT') { & py -3 -B (Join-Path $PSScriptRoot 'verify-bcm-build.py') --receipt $Receipt --plan-file $planPath }
    else { & python3 -B (Join-Path $PSScriptRoot 'verify-bcm-build.py') --receipt $Receipt --plan-file $planPath }
    if ($LASTEXITCODE -ne 0) { throw 'BC Manager build verification failed before SSH.' }
    $plan = Get-Content -LiteralPath $planPath -Raw | ConvertFrom-Json
    if (-not $PSCmdlet.ShouldProcess("root@${DeviceHost}:$Port", "Verify/install BC Manager $($plan.version) and its matched root worker")) { return }
    $ssh = Get-Command ssh -ErrorAction Stop
    $options = @('-T','-p',"$Port",'-i',$identityPath,'-o','BatchMode=yes','-o','IdentitiesOnly=yes',
        '-o','ConnectTimeout=10','-o','StrictHostKeyChecking=yes','-o','HostKeyAlgorithms=+ssh-rsa',
        '-o','PubkeyAcceptedAlgorithms=+ssh-rsa','-o','MACs=+hmac-sha1','-o','Ciphers=aes128-ctr')
    function Invoke-BcmSsh {
        param([string]$Command)
        $remote = $Command.Replace("`r`n", "`n")
        if ($ssh.CommandType -eq 'Application' -and $env:OS -eq 'Windows_NT' -and
            ($PSVersionTable.PSVersion -lt [version]'7.3' -or $PSNativeCommandArgumentPassing -eq 'Legacy')) { $remote = $remote.Replace('"','\"') }
        $savedPreference = $ErrorActionPreference
        try {
            $ErrorActionPreference = 'Continue'
            $lines = @(& $ssh @options "root@$DeviceHost" $remote 2>&1 | ForEach-Object { "$_" })
            $code = $LASTEXITCODE
        } finally { $ErrorActionPreference = $savedPreference }
        [PSCustomObject]@{ Code=$code; Lines=$lines }
    }
    $probe = @'
# BCM deployment preflight (read only)
set -e
if root_uid=$(id -u 2>/dev/null); then test "$root_uid" = 0; else
  set -- $(/base/bin/pidin -p $$ -F "%W"); test "$#" -eq 2 && test "$2" = 0 && { test "$1" = euid || test "$1" = EUID; }
fi
test -x /var/rootdata/installer
set -- $(cksum /var/rootdata/installer); test "$1:$2" = 179555522:35156
test ! -e /var/rootdata/bcm-manager/pending || { echo 'A package update is active or interrupted; preserve its rollback state.'; exit 1; }
echo BCM_DEPLOY_PREFLIGHT_OK
'@
    $result = Invoke-BcmSsh $probe
    if ($result.Code -ne 0 -or $result.Lines -notcontains 'BCM_DEPLOY_PREFLIGHT_OK') { $result.Lines | Write-Output; throw 'Handset preflight failed; no upload attempted. Verify the existing SSH host pin and native installer.' }
    $result = Invoke-BcmSsh $plan.verifyCommand
    $matches = $result.Code -eq 0 -and $result.Lines -contains "BCM_INSTALLED_MATCH $($plan.version)"
    if ($VerifyOnly -and -not $matches) { throw 'Installed BC Manager files do not match the selected build.' }
    if ($matches -and -not $Reinstall) {
        Write-Output "BC Manager $($plan.version) is installed; all app and root-worker files match."
        return
    }
    $versionCommand = "# BCM installed version`nif test -f $($plan.appDirectory)/META-INF/MANIFEST.MF; then sed -n 's/^Application-Version: \([0-9.]*\).*$/\1/p' $($plan.appDirectory)/META-INF/MANIFEST.MF; fi"
    $current = Invoke-BcmSsh $versionCommand
    if ($current.Code -ne 0) { throw 'Cannot inspect the installed app version.' }
    $versions = @($current.Lines | Where-Object { $_ -match '^\d+\.\d+\.\d+\.\d+$' })
    if ($versions.Count -gt 1) { throw 'Ambiguous installed application version.' }
    if ($versions.Count -eq 1) {
        if ([version]$versions[0] -gt [version]$plan.version) { throw 'Refusing to downgrade BC Manager.' }
        if ($versions[0] -eq $plan.version -and -not $Reinstall) { throw 'This version is installed with different files; use -Reinstall to repair the selected build.' }
    }
    $stop = @'
# BCM stop own GUI before native installation
set -e
test ! -e /var/rootdata/bcm-manager/pending
set -- $(pidin -p bcm-manager ar | awk 'NR > 1 {print $1}')
for bcm_pid do
  case "$bcm_pid" in ''|*[!0-9]*) exit 1;; esac
  bcm_identity=$(pidin -p "$bcm_pid" ar | awk 'NR == 2 {print $2}')
  case "$bcm_identity" in
    "__IDENTITY__"|cloud.futurein.bcm.manager.*|bcman.blackcurrant.cloud.*) ;;
    *) exit 1;;
  esac
  kill -TERM "$bcm_pid"
  sleep 3
  if pidin -p "$bcm_pid" ar | awk -v identity="$bcm_identity" 'NR > 1 && $2 == identity { found=1 } END { exit !found }'; then echo 'Close BC Manager on the phone and retry.'; exit 1; fi
done
test ! -e /var/rootdata/bcm-manager/pending
echo BCM_GUI_STOPPED
'@
    $result = Invoke-BcmSsh ($stop.Replace('__IDENTITY__', $plan.applicationIdentity))
    if ($result.Code -ne 0 -or $result.Lines -notcontains 'BCM_GUI_STOPPED') { $result.Lines | Write-Output; throw 'Could not safely stop the BC Manager GUI.' }
    # A unique host-only alias adapts the versioned output to install.ps1's dist/name.zip interface.
    $aliasName = 'bcm-deploy-' + [Guid]::NewGuid().ToString('N')
    $aliasPath = Join-Path $repository "dist/$aliasName.zip"
    [IO.File]::Copy($plan.bootstrapFile, $aliasPath, $false)
    & (Join-Path $PSScriptRoot 'install.ps1') -DeviceHost $DeviceHost -Identity $identityPath -Port $Port -Names @($aliasName)
    $result = Invoke-BcmSsh $plan.verifyCommand
    if ($result.Code -ne 0 -or $result.Lines -notcontains "BCM_INSTALLED_MATCH $($plan.version)") { throw 'Installer finished, but app/root-worker verification failed.' }
    $deployment = [ordered]@{ checkedAt=[DateTime]::UtcNow.ToString('o'); host=$DeviceHost; port=$Port; version=$plan.version; barSha256=$plan.barSha256; bootstrapSha256=$plan.bootstrapSha256; installedBytesVerified=$true; uiVerified=$false }
    $record = Join-Path (Split-Path -Parent ([IO.Path]::GetFullPath($Receipt))) ('deployment-' + $plan.version + '-' + [Guid]::NewGuid().ToString('N') + '.json')
    [IO.File]::WriteAllText($record, ($deployment | ConvertTo-Json) + "`n", [Text.UTF8Encoding]::new($false))
    Write-Output "Installed and verified BC Manager $($plan.version). Receipt: $record"
} finally {
    if ($aliasPath -and (Test-Path -LiteralPath $aliasPath)) { Remove-Item -LiteralPath $aliasPath -Force }
    if (Test-Path -LiteralPath $planPath) { Remove-Item -LiteralPath $planPath -Force }
}
