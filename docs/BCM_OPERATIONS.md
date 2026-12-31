# BC Manager setup and maintenance

BC Manager installs Patcher4 add-ons over HTTPS on phones running BB10 10.3.1
or newer with the matching AutoRoot v4 installer. The BAR provides the app and
an embedded worker setup package. On first Refresh, the app installs the worker
that verifies and applies add-on ZIPs. The BlackBerry Software Updates experiment has its own
[lab notes](NATIVE_OTA.md).

## How delivery works

```mermaid
flowchart TD
    Bundle["Private matched patch.zip"] --> Prepare["Select and verify public add-on ZIPs"]
    Prepare --> Sign["Publisher signs catalog locally"]
    Sign --> Backend["BC Manager backend verifies signature and ZIPs"]
    Backend --> Store["Persistent catalog, release history and ZIPs"]
    Store --> App["BC Manager downloads over HTTPS"]
    Bootstrap["BAR with embedded worker setup"] --> App
    App --> Worker["Worker verifies and previews the update"]
    Worker --> Installer["Existing AutoRoot installer applies approved ZIPs"]
    Installer --> Receipt["Worker verifies installed files and records versions"]
```

The publisher controls the release signing key. The backend, app and worker
use its public counterpart. The upload token authorizes publication requests.
Each add-on's signed catalog entry identifies its version, archive hash,
dependencies and expected installed files or mappings. See the
[component and command reference](BCM_MANAGER.md).

The Cascades interface shows inventory, review and installation logs. A Go
downloader handles HTTPS, and the one-shot native worker owns package
verification and transaction state.

## Set up an installation

### 1. Prepare the operator workstation

From the repository root on Windows, install the host requirements. Native
builds also need Docker, the BB10 10.3.1 NDK and Java 8. Publication uses OpenSSL
and produces immutable release output directories.

```powershell
python -m pip install -r scripts/requirements-bcm.txt
```

Reuse the publisher key and token for an existing deployment. For a new
deployment, these commands create them once in private directories.

```powershell
.\scripts\new-bcm-signing-key.ps1 -Directory C:\private\bcm-publisher
.\scripts\new-bcm-publish-token.ps1 -Directory C:\private\bcm-auth
```

Back up `release-signing-key.pem` securely and keep it on the signing
workstation. Supply `release-key.pem` to the app builder and the backend.
Keep the upload token in backend secret configuration and in the publisher's
token file. The phone deployment uses the existing SSH identity and host pin.

### 2. Bring up the backend

For an isolated workstation test, start Compose on loopback. This verifies the
backend separately from the phone, whose release BAR uses the compiled-in public
origin `https://bcm.blackcurrant.cloud`.

```powershell
python -B scripts/deploy-bcm-backend.py compose --local --project bcm-local `
  --port 18083 --public-key C:\private\bcm-publisher\release-key.pem `
  --token-file C:\private\bcm-auth\publish-token.txt
```

For the managed service, configure HTTPS at the app's origin and a persistent
`bcm-data` volume. The public Compose model expects the existing Traefik
network. Choose the path that matches the deployment.

- **Docker Compose** uses the `compose` command above with the public project's
  name, omitting `--local` and `--port`. Pass `--docker-context` if the target
  uses a remote Docker host. Supply `--first-deployment` only for first-time
  public provisioning.
- **Dokploy** starts with a Raw Compose service configured from the output of
  `deploy-bcm-backend.py render --public-key`. Set `BCM_PUBLISH_TOKEN` in its
  secret environment and set `BCM_SERVICE_VERSION` to the release being
  deployed. Use the `dokploy` command in the reference for subsequent updates.

Reuse the existing project or service identity when upgrading so the active
catalog, history and blobs stay attached. The deployment receipt records the
checks performed against the service.
[Backend deployment commands](BCM_MANAGER.md#backend-deployment-commands)

### 3. Build and enroll a pilot phone

Use the normal build output directory across releases so `-NextBuild` can
advance past retained build numbers. Build and verify on the host first.

```powershell
.\scripts\build-bcm-manager.ps1 -Ndk C:\SDK\bbndk -JavaHome C:\SDK\java8 `
  -ReleasePublicKey C:\private\bcm-publisher\release-key.pem -NextBuild
python -B scripts/verify-bcm-build.py --check-source
```

On a compatible AutoRoot v4 pilot phone, deploy the verified build using its
receipt. The deployer installs the matching bootstrap and checks the installed
bytes. Use the per-build receipt when enrolling another phone at a specific
version. Replace `PHONE_IP` and the key path for the pilot.

```powershell
.\scripts\deploy-bcm-manager.ps1 -DeviceHost PHONE_IP `
  -Identity C:\private\phone-key -Receipt dist\bcm-manager\build-receipt.json
```

Launch BC Manager and refresh. Confirm that the list loads, versions and
prerequisites display, and **Installation log** opens. If publication is still
pending, the server can be healthy while the catalog endpoint returns HTTP 503.
Finish the pilot after publishing a small add-on.

### Build and release the manager through GitHub Actions

Use **Actions → Build and release BC Manager BAR** on the default branch.
The workflow needs a dedicated Windows x64 runner labeled `bb10-release`.
Provision it with PowerShell 7, Python, OpenSSL, Git, a Linux Docker engine,
the BB10 10.3.1 NDK in `BB10_NDK`, and Java 8 in `JAVA_HOME`. Use an isolated
runner for trusted release jobs. Keep publisher private keys, device credentials
and personal workspaces off that runner. [GitHub runner security](https://docs.github.com/en/actions/reference/security/secure-use#hardening-for-self-hosted-runners)

Set the repository Actions variable `BCM_RELEASE_PUBLIC_KEY` to the complete
existing `release-key.pem` public PEM. Use the same publisher identity as the
backend. The workflow uses the built-in GitHub token for release publication.

1. Enter a new BAR build number higher than the one on enrolled phones. Leave
   **publish** off to produce a test artifact first.
2. Check the Actions artifact and validate the build on a pilot. Keep the BAR,
   bootstrap ZIP, versioned build receipt and `SHA256SUMS` together.
3. Run with **publish** enabled to build from the selected default-branch
   commit, verify the bundle again and publish it as
   `bc-manager-v<full-version>`. **prerelease** defaults to on. If the build
   and pilot are separate runs, compare the reviewed source commits before
   publishing. Each published tag is reserved for one release. If publication
   stops after creating the tag, inspect the tag and any draft before retrying.

The bootstrap ZIP is the install bundle for compatible AutoRoot phones. It
contains the unsigned BAR and its matching worker. Patcher4 add-ons keep their
AutoRoot ZIP format, and original OEM BARs stay inside the packages that use
them. [Workflow](../.github/workflows/bc-manager-release.yml)

## Publish a package update

1. Prepare a matched private bundle with the
   [Patcher4 release workflow](PATCH_RELEASE.md). Select the public add-ons
   explicitly for the intended firmware and bridge profile. Keep the private
   bundle, device-specific bridge ZIP and credentials in private storage.
2. Prepare and sign the selected public ZIPs. Include author credit, release
   notes and independently verified installed-output expectations. Use a higher
   catalog sequence for every publication, including an expiry-only refresh.
   Use a higher four-part package version when the ZIP contents change.
3. For an existing feed, pass its previous signed catalog. Add
   `--retain-previous` and keep that catalog beside its immutable ZIPs when a
   partial publication should carry forward unselected entries. Review the
   resulting list and dependencies before upload.
4. Upload the prepared directory and verify the public sequence, catalog ETag
   and at least one immutable ZIP. Complete the handset pilot before declaring
   the package accepted. Package publication and app deployment use separate
   commands.

Example for the first public release from a matched bundle containing the
selected names. The sequence, version, paths and attribution are examples.

```powershell
python -B scripts/prepare-bcm-release.py --bundle C:\private\patch.zip `
  --packages bbid weather --version 2026.11.29.1 --sequence 1 --author admin `
  --notes C:\private\release-notes.txt `
  --signing-key C:\private\bcm-publisher\release-signing-key.pem `
  --output C:\private\bcm-release-2026.11.29.1

python -B scripts/publish-bcm.py --directory C:\private\bcm-release-2026.11.29.1 `
  --token-file C:\private\bcm-auth\publish-token.txt
```

Check the public response after publishing. The catalog response carries the
signed envelope and its payload ETag. The package list exposes the sequence,
ZIP URLs and SHA-256 digests.

```powershell
$bcmOrigin = 'https://bcm.blackcurrant.cloud'
(Invoke-WebRequest -UseBasicParsing "$bcmOrigin/api/v1/catalog").Headers['ETag']
$bcmRelease = Invoke-RestMethod "$bcmOrigin/api/v1/packages"
$bcmRelease.sequence
$bcmRelease.packages | Select-Object name, version, url, sha256
```

### Catalog compatibility

Use signed `requires` and `requires_versions` for catalog dependencies.
Packages that depend on a private configured add-on can carry
`required_addons`, which is checked against the handset setup. Keep the
catalog sequence, package version and BAR build number separate.

For byte recipes that require exact pre-existing stock files, pass
`--required-sources FILE` with the complete source path and SHA-256 map for
each constrained package. Obtain the digests from independently verified stock
inputs. For example, the geolocation recipe's source map has this shape.
Replace the placeholder with the 64-character lowercase digest.

```json
{
  "geolocation": {
    "/base/bin/rimlocp": "<verified stock SHA-256>"
  }
}
```

These catalogs use signed payload schema 2. Upgrade the backend and
enrolled managers' matching BAR/bootstrap first, with schema 1 still active.
Publish the schema 2 release after verifying the pilot can read it. Older
managers reject payload schema 2.
[Source constraints and dependency options](BCM_MANAGER.md#release-new-package-versions)

## Fresh AutoRoot installation

Start with matching BB10 firmware and the staged AutoRoot v4 installer. Install
the matching BC Manager BAR and bootstrap. BlackBerry ID, Hub Registration
Utility and VPN Profile Sync can be installed from the feed without Neo-bridge.
Hub registration and VPN pairing are separate setup steps.

For BlackBerry World, Location services, Weather and Maps, prepare and install
the matched private Neo-bridge BAR for the handset first. In BC Manager, select
**Install or update private Neo-bridge**, choose the BAR and its separate unlock
file, then review and apply. Refresh the catalog afterward. Use the matched
companion ZIPs if the bridge uses a private issuer outside the public feed's
trust bundle.
The BC Manager bootstrap and public add-ons assume AutoRoot is already set up.
[Private BAR build](BCM_MANAGER.md#private-neo-bridge-bars)

## Upgrade the older `patch2.zip` bundle

Use the retained Neo-bridge identity to prepare the update. The older bridge
configuration routes BlackBerry World, Location services and Weather to their
previous upstreams. Move those services to `blackcurrant.cloud` with matching
upstream pins before relying on the refreshed companions. Maps continues to use
OpenStreetMap through the local bridge.
Build the private BAR in update mode, apply it from BC Manager, then restart
the handset to activate the updated bridge.

The BlackBerry ID recipe in `patch2.zip` targets the same `bbid-fix` identity
and stage but changes the generated `eagent-msm8x60` bytes. BC Manager 1.1.0.107
can review the exact Patch 2 layout as **Migrate Patch 2**. On Apply it backs up
the add-on, detaches the verified primary QNX prefix, and checks the exposed
stock firmware file before calling the native installer. It verifies both live
prefixes and removes duplicated entries from the generated link list. If the stock
file is missing or the installed recipe, output or mappings differ from the
expected baseline, follow PC recovery. The four bridge companion recipes match
the older bundle and can reuse verified generated outputs.
[Repeat-install recovery](WEATHER_PACKAGE_SSH.md#repeat-install-recovery)

## Apply an update from the phone

Open the package and choose **Review install** or **Review update**. Use
**Review updates** for all eligible packages. After downloads and preflight,
the review shows each package as **Install**, **Update** or **Keep**. Choose
**Apply** to confirm the plan or close the review to cancel.

```mermaid
flowchart TD
    Refresh["Refresh signed catalog and installed inventory"] --> Select["Select one package or review all eligible packages"]
    Select --> Plan["Download, verify and plan in dependency order"]
    Plan --> Review{"User chooses Apply"}
    Review -->|Cancel| Cancel["Discard staged downloads"]
    Review -->|Apply| Again{"Preflight and reviewed plan still match"}
    Again -->|Blocked or changed| Stop["Show the blocker and require a fresh review"]
    Again -->|Ready| Native["Back up and apply with the native installer"]
    Native --> Verify["Verify installed files, permissions and mappings"]
    Native -->|Installer error| Recovery
    Verify -->|Verified| Commit["Record verified versions and refresh inventory"]
    Verify -->|Incomplete| Recovery["Keep the pending transaction and backup"]
```

On the pilot, confirm that cancellation leaves the installed version unchanged
and that a repeated install retains already verified packages. Exercise the
actual feature, including asynchronous service startup where applicable.
Record file and mapping verification, feature behavior, and reboot persistence
as separate results. [Handset acceptance backlog](BCM_BACKLOG.md#rollout)

## Maintain the service and release history

| When | Check | Operator action |
| --- | --- | --- |
| After a backend deployment | `/healthz`, `/api/v1/openapi.json`, and the prior catalog ETag | Compare the deployment receipt with the previously active catalog. Keep using the same data volume. |
| After publication | `/api/v1/catalog` ETag, `/api/v1/packages` sequence and a ZIP checksum | Compare with the signed local release. Refresh a pilot handset and record the result. |
| Before catalog expiry | Signed `expires` value and handset date | Prepare and publish a higher-sequence signed catalog before expiry. Retain unchanged package versions. The publisher default is 180 days. |
| Before a service upgrade or storage change | Recoverability of `bcm-data` and free space | Take a consistent volume backup containing `catalog.json`, `releases/` and `blobs/`. Test a restore in isolation and compare the catalog and artifact hashes. |
| After an app or worker change | Matched BAR/bootstrap, source receipt and pilot behavior | Allocate a new build number. Verify source and archive parity, install with the matching receipt, and check inventory, review, cancellation and the log. |
| When rotating the upload token | Backend secret and publisher token file | Generate a token in a new private directory, update the backend secret and switch the publisher to the new token file. Keep the release signing key and its public counterpart stable across routine token changes. |
| After a package regression | Affected catalog sequence, package version, ZIP hash and pilot symptoms | Validate a known-good package against the current handset state. Release it under a higher package version and catalog sequence where the installer supports that transition. |

Keep each published catalog beside its ZIPs, release notes and publication
receipt when available. Keep build and deployment receipts with the
corresponding artifacts. The backend consults retained release history when
enforcing package-version immutability. When restoring a service, compare
the restored sequence with the highest sequence issued to handsets. Phones
with a newer checkpoint reject an older catalog.

## Recover a blocked update

```mermaid
flowchart TD
    Failure["Update blocked or interrupted"] --> Pending{"App reports Recovery required"}
    Pending -->|No| Log["Read the installation log and preflight blocker"]
    Log --> Setup["Correct setup, package input or catalog issue"]
    Setup --> Review["Refresh and review again"]
    Pending -->|Yes| Ready{"Finish interrupted update available"}
    Ready -->|Yes| Verify["Run it to recheck signed catalog and installed state"]
    Verify -->|Verified| Final["Record completion and refresh inventory"]
    Verify -->|Rejected| PC["Preserve backup and follow PC recovery"]
    Ready -->|No| PC
```

- **Catalog unavailable** can mean an empty feed, an expired catalog, a clock
  mismatch, a TLS connection problem, or a missing matching bootstrap. Compare
  the public service response with the phone's date and installation log.
- **Firmware checksum mismatch**, **mapping conflict** and **setup required**
  are preflight blockers. Confirm the signed inputs, add-on ownership and
  configured prerequisites before preparing another update.
- **Finish interrupted update** is available for an interruption after the
  worker recorded verified completion. It checks the retained signed catalog
  and installed state before finalizing the checkpoint.
- An earlier interruption, expired retained catalog, changed recipe, namespace
  migration or drifted installation can require PC recovery. Preserve the
  transaction directory and checkpoint under `/var/rootdata/bcm-manager`. Use
  the [repeat-install recovery procedure](WEATHER_PACKAGE_SSH.md#repeat-install-recovery).
  Keep private identities and account data out of shared diagnostics.
