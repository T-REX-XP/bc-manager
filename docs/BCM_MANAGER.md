# BC Manager — BlackCurrant Manager

Start with the [setup and maintenance runbook](BCM_OPERATIONS.md) for the
deployment sequence, update diagrams and recovery decisions. This page is the
component and command reference.

BC Manager is a native BB10 Cascades package manager. It loads its signed catalog from
the compiled-in address **https://bcm.blackcurrant.cloud/api/v1/catalog**. There is no
URL configuration screen. The native package list shows installed and available
versions, status, and Install/Update actions. Users can update an individual
package or all eligible packages; signed dependencies are included in their
original installation order. After downloading the selected ZIPs, BC Manager
shows the worker's verified plan with **Install**, **Update**, or **Keep** for
each package. **Apply** reruns preflight on root-owned copies. If the signed
catalog, dependency selection, or proposed actions changed, review the plan
again. Cancelling discards the staged downloads.

## Install packages on the phone

BC Manager applies packages only as signed ZIPs from its catalog: refresh the
signed catalog, review the verified plan, and tap **Apply**. There is no
BAR-based patch delivery; patch carriers and the BAR import flows were removed.
A handset that still shows the old `cloud.futurein.blackcurrant.patch.*` apps
can simply delete them: they are dormant delivery stubs and no longer have an
apply path.
PC-side provisioning uses the SSH installer or the friendly addon setup UI over
the same ZIPs (see the [desktop installer guide](DESKTOP_BAR_INSTALLER.md) and
[SSH installation](WEATHER_PACKAGE_SSH.md)).

- To sideload an ordinary BB10 app, choose **Install application BAR** in
  the main screen's action menu. Pick a BAR, review its name and version,
  and tap **Install**. This works without a catalog connection once the
  embedded worker setup completes. BB10 enforces its signature and
  install policy. Firmware BARs and BlackCurrant patch BARs are excluded
  from this action.

The BC Manager BAR includes its trusted native worker setup package. On an
AutoRoot v4 handset, install the BAR and tap **Refresh**. BC Manager uses the
existing AutoRoot installer to place the matching worker, verifies its bytes,
and then checks installed packages. The separate bootstrap ZIP remains an
operator recovery option for older BARs.

Build the `uds_register.zip` payload with `scripts/build-uds-register.ps1`
(see [BlackBerry Hub registration](UDS_REGISTER.md)).

The plan and apply also check alias destinations in the signed verification
proofs. Competing claims for the same path, overlapping claims from different
packages, and active aliases into a different add-on block the operation.
Stock paths and aliases owned by the same add-on proceed to the remaining
preflight checks.

The phone build requires BB10 10.3.1 or newer and adapts to square, tall and
landscape windows using native Cascades controls and design units. Its native
BAR launch splash has exact images for 720×720, 1440×1440, 720×1280,
768×1280, 1280×720 and 1280×768. BB10 displays the splash before the first
application frame. A native Cascades startup page then shows the original mark,
app title and activity indicator for 750–1500 ms while initialization runs in
parallel. The list opens by 1500 ms even if a catalog request is still pending.
Refresh and resume do not replay it. Launch artwork uses a neutral dark
background in both app themes; the selected theme applies to the package pages.

Vertical detail, release-note, Settings and About pages constrain their content
to the available width. Long package versions wrap within equal-share columns;
the installation log fills the remaining page height. Download sizes use B,
KB or MB so small packages retain a meaningful size.

PlayBook Tablet OS support is deferred in the [BC Manager backlog](BCM_BACKLOG.md).
It requires a separate port and is not provided by this BB10 phone BAR.

When minimized, BC Manager uses a native active frame with update availability
or the current operation and progress. Unchecked, setup-required and attention
states remain explicit. It uses the same verified inventory and selected theme
as the app; minimizing does not refresh the catalog. `run_when_backgrounded`
allows an existing operation
to continue; the cover adds no scheduled checks or polling timer. Closing the
app while an update is in progress remains distinct from minimizing it.

Swipe down from the top bezel and open **Settings → Theme** to choose **Device
default**, **Light**, or **Dark**. The choice applies immediately and survives
relaunch. Device default uses Cascades' native handset style; no light-theme
override is embedded in the BAR. Native controls and system text styles adapt
throughout the package list, details, menus, release notes and installation log.

The backend is [`src/bcm-backend`](../src/bcm-backend), deployed with
[`docker-compose.bcm.yml`](../docker-compose.bcm.yml). Native sources remain in
[`src/native/bcm-manager`](../src/native/bcm-manager); the application ID is
`bcman.blackcurrant.cloud` as of 1.1.0.19. BB10 installs it alongside the old
application identity and gives it its own settings. Both use the existing
`/var/rootdata/bcm-manager` patch inventory and recovery state.

App World binds each listing to its package identity. Use the
[`bcman.blackcurrant.cloud` listing](https://appworld.blackcurrant.cloud/apps/bc-manager-8d6f2ab9)
for 1.1.0.101 and later. The older `cloud.futurein.bcm.manager` listing contains
builds that attempt to load the catalog from the retired host.
An App World installation of a current BAR sets up its matching AutoRoot worker
on the first **Refresh**. Older BARs still need their separate bootstrap ZIP.
If the worker cannot be installed or verified, BC Manager marks installed
versions as **Not checked** and shows the setup error.

The UI remains native Cascades/QML. HTTPS transfers run in a small unprivileged
Go child process built with the same pinned QNX/ARM toolchain as neo-bridge.
The handset's Qt `SecureProtocols` path was observed offering TLS 1.0 and receiving
a `protocol_version` alert from the TLS 1.2 minimum service. The Go transport
requires TLS 1.2 or newer, verifies the hostname against its packaged public
ISRG Root X1 certificate, refuses redirects and other origins, and bounds every
response. Catalog signatures and package hashes are still checked independently
by native code; root installation remains in the one-shot C++ worker.

## Service and publication

The Go service uses the standard library and persistent `bcm-data` storage. Its
runtime image contains a static executable, runs as UID/GID 10001, has a read-only
root filesystem and receives only the publisher's **public** verification key.
Traefik provides HTTPS on `bcm.blackcurrant.cloud` through the existing
`dokploy-network`. No database or publisher signing key is stored on the service.
Configure a private developer publishing token as `BCM_PUBLISH_TOKEN`; keep its
token file on the publisher's computer for the upload command.

| Route | Behavior |
| --- | --- |
| `GET /healthz` | Process readiness; independent of whether a release exists |
| `GET /api/v1/catalog` | Exact publisher-signed catalog consumed by BCM |
| `GET /api/v1/packages` | Available package names, titles, versions and dependencies |
| `GET /packages/<name>-<hash>.zip` | Immutable downloads, with HEAD and Range support |
| `POST /api/v1/releases` | Bearer-authenticated, signature- and checksum-verified publication |

Publication uses multipart form data: `catalog` first, then each package field in
signed install order. The service validates the RSA signature before accepting
package data, verifies every size/hash, and activates the catalog only after all
downloads are committed. It rejects expired metadata, rollback/conflicting
sequences, off-origin download URLs and reusing a package version for different
bytes. Existing downloads and release catalogs are retained. The private signing
key remains on the publisher's computer.

`scripts/render-bcm-compose.py` renders a self-contained Dokploy **Raw** Compose
file from the canonical Go source and Dockerfile. It embeds the public key as an
image file using Docker's [inline Dockerfile support](https://docs.docker.com/reference/compose-file/build/#dockerfile_inline),
so older Compose runtimes can run the read-only service without inline config mounts.
It contains no private key, account configuration or prepared device identity.

```powershell
python -B scripts/render-bcm-compose.py `
  --public-key C:\private\bcm-publisher\release-key.pem `
  --output dist\bcm-backend\dokploy-compose.json
docker compose -f dist\bcm-backend\dokploy-compose.json config --quiet
```

Paste the generated file into the separate `bcm` service's Raw provider and deploy
it. The checked-in Compose file also supports an ordinary source deployment:

```powershell
$env:BCM_PUBLIC_KEY_FILE = 'C:\private\bcm-publisher\release-key.pem'
$env:BCM_PUBLISH_TOKEN = [IO.File]::ReadAllText('C:\private\bcm-auth\publish-token.txt').Trim()
docker compose -f docker-compose.bcm.yml up --build -d --wait
```

For local operation without a production Traefik network:

```powershell
docker compose -p bcm-local-test -f docker-compose.bcm.yml `
  -f docker-compose.bcm.local.yml up --build -d --wait
```

The local override binds `127.0.0.1:18083`; it does not make the hardcoded public
app endpoint available. Public HTTPS deployment and publication must be verified
separately. Deployment receipts belong in ignored `dist/bcm-backend`.

## Release new package versions

Package dependencies are signed metadata. `requires` lists catalog package names;
`requires_versions` maps each of those names to its inclusive minimum version:

```json
"requires": ["bbid"],
"requires_versions": {"bbid": "2026.10.31.1"}
```

Set them with `--package-dependencies weather=bbid@2026.10.31.1` on either
`prepare-bcm-release.py` or `bcm-feed.py`. Separate multiple dependencies with
commas. Bare names use the dependency's version in the resulting catalog,
including retained packages. Existing explicit minimums survive republication
unless overridden. `--package-dependencies weather=` declares no dependencies
and disables inferred BBID/private bridge prerequisites as before.

Every required package must appear earlier in the same catalog and meet its
minimum. Preparation, backend validation and the native app/worker reject
incompatible sets before installation. Versions compare numerically across all
four components; three-part legacy versions mean build 0. Selecting a package
includes its transitive requirements in catalog order; verified current packages
are retained. Install the updated backend before publishing catalogs containing
`requires_versions`, since older backends reject unknown metadata fields.
For a backend that still accepts dependency names only, use
`--legacy-dependencies` on either publisher command. It keeps required package
names and rejects any explicit minimum it cannot represent.

The package detail page lists dependency titles and minimum versions under
**Required packages**, or **None** for a standalone package. Legacy catalogs
without `requires_versions` remain readable and show the selected catalog version
without claiming a minimum. `required_addons` remains the separate presence/configuration
check for private setups such as neo-bridge: these are labeled **must already be
configured on this phone**, and BC Manager does not download them or infer their versions.

Use `--required-sources FILE` with `prepare-bcm-release.py` or `bcm-feed.py`
to constrain a byte recipe to a known stock firmware input set. The JSON file
maps a catalog package name to its absolute recipe source paths and lowercase
SHA-256 digests. Obtain the digests from independently verified stock firmware.
For each constrained package, include every source named in `data/patch`
and `init/patch`, including generate-only sources.

The worker checks the files before a fresh recipe stage during review and
again during apply. A missing file or a checksum mismatch blocks the update.
An unchanged recipe can still reuse verified installed outputs and mappings.
Constrain packages whose required stock files already exist before the native
installer runs.

Constrained catalogs use signed payload schema 2. Upgrade the backend and the
matching BC Manager BAR and bootstrap on enrolled handsets before publishing
one. Older managers reject schema 2. New managers continue to read existing
schema 1 catalogs.

Keep the existing publisher identity across app and package releases. If creating
a new deployment, generate it once in a private directory:

```powershell
.\scripts\new-bcm-signing-key.ps1 -Directory C:\private\bcm-publisher
.\scripts\new-bcm-publish-token.ps1 -Directory C:\private\bcm-auth
```

The script restricts the new directory to the current Windows identity and never
overwrites an existing identity. `release-signing-key.pem` remains private;
`release-key.pem` is the public key included in the app and backend.

Build a matched `patch.zip` with the existing [release workflow](PATCH_RELEASE.md),
then prepare a public BCM release. The preparation command extracts only the
selected public package ZIPs and their checksum-verified receipt from the private
bundle; it never extracts its private `neo-bridge.zip` by default.

```powershell
python -B scripts/prepare-bcm-release.py `
  --bundle C:\private\patch.zip `
  --version 2026.10.31.1 --sequence 2 `
  --author admin `
  --notes C:\private\release-notes.txt `
  --signing-key C:\private\bcm-publisher\release-signing-key.pem `
  --previous-catalog C:\private\bcm-release-2026.10.30\catalog.json `
  --output C:\private\bcm-release-2026.10.31.1

python -B scripts/publish-bcm.py --directory C:\private\bcm-release-2026.10.31.1 `
  --token-file C:\private\bcm-auth\publish-token.txt
```

The upload tool uses the fixed backend origin by default and verifies HTTPS. An
already-current payload is detected without retransferring all packages. Package
version strings identify the patch distribution, separately from OEM BAR versions.
New package versions have four numeric components. Maintained public addon
distributions use `YYYY.MM.DD.BUILD`; upstream native or OEM application versions
remain separate. Examples are `2026.10.31.1`, `2026.10.31.2`, then
`2026.10.31.10`. All four components compare numerically, so build 10 is newer
than build 9. Do not use `+build` metadata, which is not part of this contract.
The example advances an existing sequence 1 catalog; a new deployment starts at
sequence 1 without `--previous-catalog`. Every publication still increments the
independent release sequence, including multiple releases on the same day.

`--package-version weather=2026.10.31.2` sets a package-specific version. On subsequent
releases, pass `--previous-catalog` with the previous signed catalog to retain
versions for byte-identical archives. Its signature is verified using the same
publisher identity before versions are reused. Use a strictly increasing release
sequence, even when refreshing only the catalog expiry.

Each package carries a signed `author` credit for its creator. The initial
credit is `admin`. Use `--author admin` for the shared default and, for example,
`--package-author "weather=Another creator"` to override one package. Without
either option, the builder retains that package's author from the verified
previous catalog; packages without an existing credit require an explicit name.
New publications require an author on every entry: nonempty single-line text,
at most 192 UTF-8 bytes, without surrounding whitespace or control characters.
The native details page shows **Author** as plain text and wraps long credits.
Older signed catalogs remain readable and show **Not specified** when absent.
Credits can be corrected in a new signed catalog without changing the ZIP or
its package version. This is package attribution, separate from OEM app credits.

Existing three-part package versions remain readable and compare as build 0.
They may be carried into a new catalog only with their exact existing version,
native ID and ZIP hash. A new or changed version must include the build number.
Reusing a version for different bytes, downgrading any of its four components,
or relabeling an equal numeric version remains rejected. The app's installed
records, visible package versions and telemetry preserve the complete string.

The default public selection includes BBID, App World, geolocation, Weather and Maps.
VoLTE appeared as an experimental package in catalog `2026.10.31.3`, sequence 4.
It is withdrawn from distribution. The publisher excludes it when retaining
previous entries and refuses new archives with its name or native package ID.
The backend returns HTTP 410 for previous VoLTE download URLs, including URLs
from an older signed catalog.
To issue a catalog withdrawal without rebuilding the other packages, run
`bcm-feed.py --retain-previous --previous-catalog <file>` with a higher sequence,
the usual signing and output options, and the previous catalog's eligible ZIPs
beside it. Omit `--release` and `--packages` to retain only those verified bytes.

Release receipts require independently verified output expectations in
`package_verify`; older receipts without them are refused. The builder preserves
package bytes and scans public inputs for private-key material and credential
paths. Catalogs expire after 180 days by default.

**Do not publish a device's prepared `neo-bridge.zip` or private `patch.zip`.**
Prepared bridge companions declare their existing configured `neo-bridge` addon
as a prerequisite. BCM shows that requirement and blocks installation when the
setup is missing. The publisher must match the intended bridge profile and OEM
firmware when preparing companion releases.

## Private Neo-bridge BARs

BC Manager 1.1.0.108 can apply a private carrier BAR from local files on an
AutoRoot handset with the matching BC Manager bootstrap. Prepare a matched
device ZIP and use `scripts/build-bcm-private-bridge.py` with Python
`cryptography`, the release signing key, the PC `neo-bridge-tool` binary, and
the generic BAR launcher built by `scripts/build-bar-launcher.ps1`
(`dist/bar-launcher/patch-bundle`). Use a new output directory and keep the
unlock file in separate private storage. Put Java 8 and OpenSSL on the build
host's `PATH` before invoking the packager.

```powershell
powershell -File scripts\build-bar-launcher.ps1
uv run --with cryptography python scripts/build-bcm-private-bridge.py `
  --mode install --archive C:\private\prepared\neo-bridge.zip `
  --proof-tool C:\tools\neo-bridge-tool.exe `
  --signing-key C:\private\bcm-publisher\release-signing-key.pem `
  --launcher dist\bar-launcher\patch-bundle `
  --packager C:\bbndk\host_10_3_1_12\win32\x86\usr\bin\blackberry-nativepackager.bat `
  --version 2026.12.17.1 --sequence 1 --build-number 1 `
  --output C:\private\bridge-install-bar --unlock-file C:\private\bridge-install.bcmkey
```

Use `--mode update` with the retained identity and a higher private sequence
for an existing handset. The update omits private keys from the encrypted
payload and checks the installed certificate and key pair before applying.
Keep the BAR and unlock file private. The public catalog continues to gate
the four bridge companions on their `neo-bridge` prerequisite.

## Installed versions and update safety

The packaged worker performs a read-only AutoRoot inventory after fetching the
catalog and after each installation. It compares actual supplied/generated files,
permissions and mappings against signed expectations. Matching content identifies
the available package version. A previous installed version is shown only if its
root-owned saved expectations still match the installed files. An older unmanaged
installation with different bytes is shown as **Version unknown**.

Each successful package verification is recorded atomically. Individual updates
preserve unselected package records. A release checkpoint prevents downgrade or
catalog conflicts; a pending marker blocks more installs after an interruption.
The app includes a native installation log and retained root rollback locations.

Installation uses the existing `/base/bin/u_root` UID helper (or `__root` when
only that helper is present), packaged one-shot worker
and `/var/rootdata/installer`. It does not install a daemon or alter boot hooks.
The worker requires real and effective UID 0 before reading privileged inventory
or installing. The UID-only helper preserves the app group; this also avoids the
observed execution refusal of this handset's setuid+setgid `__root` helper.
The handoff sets the system Qt library path after elevation because the setuid
helper clears the app's inherited library search path.
The worker revalidates signatures, installer compatibility and root-owned copies
of the signed ZIPs before changing installed packages. Existing addons and local
identity/account state are backed up. Changed ELF inodes are moved aside before
copying replacements; package-owned startup code remains responsible for activation.
The BAR's embedded setup ZIP declares its worker and verifier under native `init/`
with `init/trusted` and `init/perms`. The existing installer owns their setup and
boot trust restoration. BCM invokes that root-owned worker, which calls
`/var/rootdata/installer <zip>` for each selected update, matching `install.ps1`.

Identical recipes and independently verified generated outputs/mappings can be
reused for runtime updates. The worker temporarily suspends only identical
recipes, preserves their effective native links, calls the native installer, then
restores the recipes. It never implements byte patching. Changed/removed recipes,
stale startup scripts or namespace migrations require the existing
[PC recovery procedure](WEATHER_PACKAGE_SSH.md#repeat-install-recovery). A partial
failure retains package records, logs and backups; automatic whole-release
rollback is not performed. If an interruption occurs after the worker recorded
verified completion, **Finish interrupted update** can recheck the retained
signed catalog and all selected packages, then finish the release checkpoint.
The rollback backup remains available for PC recovery.
Earlier interruptions, an expired retained catalog, or drifted installed files
require PC recovery. Power-loss durability still requires a handset test.

## Build and validate the app

### Build and deploy commands

Install the host Python dependency once:

```powershell
python -m pip install -r scripts/requirements-bcm.txt
```

Build the next unused native build number and install the matched BAR/root
worker on an existing rooted phone:

```powershell
.\scripts\build-bcm-manager.ps1 -Ndk C:\SDK\bbndk `
  -ReleasePublicKey C:\private\bcm-publisher\release-key.pem `
  -JavaHome C:\SDK\java8 -NextBuild `
  -Deploy -DeviceHost PHONE_IP -Identity C:\private\phone-key
```

`-NextBuild` advances past the descriptor's build ID and all existing versioned
BARs, bootstrap ZIPs and receipts in the output directory. It never edits the
source descriptor or overwrites a build. Use `-BuildNumber N` instead when an
external release job allocates the number. `-WhatIf` previews the build without
running compilers or contacting a phone. Omit `-Deploy` for a build-only run.

Deploy or verify an existing immutable build independently:

```powershell
.\scripts\deploy-bcm-manager.ps1 -DeviceHost PHONE_IP `
  -Identity C:\private\phone-key -Receipt dist\bcm-manager\build-receipt.json

.\scripts\deploy-bcm-manager.ps1 -DeviceHost PHONE_IP `
  -Identity C:\private\phone-key -VerifyOnly

python -B scripts/verify-bcm-build.py --check-source
```

The deployer verifies receipt hashes, manifest asset digests, the three ARM
executables, public configuration and bootstrap parity before SSH. The shared
`install.ps1` still calls the handset's existing native installer; a unique
host-only ZIP alias is removed afterward. It refuses a pending update, a
downgrade, or an app that cannot close gracefully. An identical installation is
verified and retained. `-Reinstall` explicitly repairs/reinstalls the same build.
`-VerifyOnly` never installs; `-WhatIf` never contacts the phone. SSH requires
the existing standard OpenSSH host pin and keeps legacy BB10 cipher options.
The script never reads or prints the client key. Installation receipts record
verified bytes separately from UI acceptance.
Windows OpenSSH requires its normal restricted client-key permissions. If it
rejects an existing key's ACL, correct that SSH setup separately; the deployer
does not copy the private key or change its permissions.

### Backend deployment commands

Render a self-contained Raw Compose file and deployment receipt:

```powershell
python -B scripts/deploy-bcm-backend.py render `
  --public-key C:\private\bcm-publisher\release-key.pem
```

Build and run an isolated local Compose service, reachable only on loopback:

```powershell
python -B scripts/deploy-bcm-backend.py compose --local --project bcm-local `
  --port 18083 --public-key C:\private\bcm-publisher\release-key.pem `
  --token-file C:\private\bcm-auth\publish-token.txt
```

For an existing ordinary Docker Compose installation, omit `--local`, pass the
same `--project` used previously, and optionally pass `--docker-context NAME`.
Reusing the project name retains its named data volume. `--origin` defaults to
the app's fixed public HTTPS origin. The runtime token is supplied only through
the child process environment; generated Compose files contain a reference.
Use `--first-deployment` only when provisioning a public endpoint that does not
exist yet. Normal updates require the prior endpoint to be reachable, so a
connection failure cannot silently disable the catalog-preservation check.

Update the existing single-service Raw Compose deployment through the
[Dokploy Compose API](https://docs.dokploy.com/docs/api/compose):

```powershell
python -B scripts/deploy-bcm-backend.py dokploy `
  --url https://YOUR_DOKPLOY_HOST --compose-id YOUR_COMPOSE_ID `
  --app-name YOUR_EXISTING_APP_NAME --api-key-file C:\private\dokploy-api-key `
  --public-key C:\private\bcm-publisher\release-key.pem
```

The API key is sent only to that HTTPS origin; redirects are refused. This
command updates only the selected service's Compose source, preserves its
environment and volume declarations, retains its previous Compose file, and
waits for its own deployment to finish. An already-running deployment blocks
another one. Configure `BCM_PUBLISH_TOKEN` and `BCM_SERVICE_VERSION` in Dokploy
beforehand; this command does not rotate credentials. It never requests fresh
volumes or deletes a deployment. Both deployment modes verify service identity,
version and the current OpenAPI contract, and check that a previously available
signed catalog survived. A first deployment still needs a separately published
package catalog. Timeout or failure leaves the deployment state available for
inspection rather than retrying an unknown result.

Each invocation writes to a new `dist/bcm-backend/deployment-*` directory unless
`--output` names a new directory. Keep that directory for the exact Compose
source, deployment receipt and any previous source. Publishing packages remains
the separate signed `prepare-bcm-release.py` / `publish-bcm.py` workflow above.

### Native build requirements

Use Docker, the BB10 10.3.1 NDK and Java 8 for its legacy BAR packager. The build
runs Go transport tests with the race detector and vet, then cross-compiles it
using a digest-pinned Go/QNX image before building the native UI/worker:

```powershell
.\scripts\build-bcm-manager.ps1 -Ndk C:\SDK\bbndk `
  -ReleasePublicKey C:\private\bcm-publisher\release-key.pem `
  -JavaHome C:\SDK\java8 -BuildNumber 12
```

Outputs include the full native build version:
`dist/bcm-manager/bc-manager-1.1.0.12.bar`,
`bc-manager-bootstrap-1.1.0.12.zip` for initial AutoRoot
installation, and a source/artifact receipt. Install the bootstrap ZIP once with
`/var/rootdata/installer`; it installs the BAR and declares the root-owned worker
and verifier through the normal native package format. A BAR-only sideload needs
the matching bootstrap before inventory/updates work. The BAR is unsigned for
the existing rooted firmware policy. The bootstrap retains the existing shared update state. No installer binary or service is shipped in BCM.

`-BuildNumber` overrides the BAR descriptor's build ID for this build only
(0–65535). Both filenames and `build-receipt-1.1.0.12.json` retain that number.
An existing versioned output is never overwritten; increment the build number
for the next build. `build-receipt.json` points to the latest completed build's
filenames and hashes. Old unversioned artifacts are historical outputs.

Run backend tests/vet from `src/bcm-backend`, and native host tests from the root:

```sh
go test -race -count=1 ./...
go vet ./...
sh tests/native/bcm/run-host.sh
```

The native host runner requires Qt5Core/OpenSSL/libarchive development packages;
the release build uses BB10 Qt4.8. `BCM_ISOLATED_ROOT_TESTS=1` enables installed
version/status fixtures only inside a root Docker container. They verify unknown,
old, current and modified installations, missing prerequisites and recovery guards
without touching a handset. Native compilation, host fixtures and backend HTTP
checks do not establish actual Cascades layout, BB10 root handoff, native package
activation or reboot persistence. Those remain separate handset acceptance tests.

Before distributing a BAR, launch it on BB10 and open its package detail pages,
application menu, Settings, release notes and log. Exercise both themes and
relaunch with a saved override. The host catalog/worker tests do not instantiate
Cascades QML. For the top-bezel menu, QML uses `Menu.definition: MenuDefinition`;
the C++ class name `Menu` is an uncreatable QML type and prevents startup.
Inspect the app's actual `bcman.blackcurrant.cloud.…` slog2 buffer name for QML
load errors; filtering only by the executable name can miss those messages.

Current native visual evidence is limited to the 720×720 package list in both
themes and a saved Dark relaunch in build 1.1.0.10. It does not validate build
1.1.0.15. The six splash PNGs have passed host visual and provenance checks;
fresh native splash, active-frame and revised-layout captures remain required.
Check the cover with unchecked, available-update, busy/progress and attention
states, including a theme change and return from thumbnail to the app. Verify
rotation, long versions/notes and log scrolling on each accepted phone class.
No current-build handset or all-phone acceptance is claimed by the source or
asset checks.
