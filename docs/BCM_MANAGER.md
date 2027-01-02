# BC Manager reference

How BC Manager is built and how it changes a phone. To use the app, read the
[user guide](USER_GUIDE.md). To publish a patch, read the
[registry guide](../registry/README.md).

## How delivery works

```mermaid
flowchart TD
    Zip["Reviewed patch ZIP"] --> Release["GitHub release asset"]
    Zip --> Registry["Size and SHA-256 in the registry"]
    Registry --> Pages["GitHub Pages serves registry.json"]
    Pages --> App["BC Manager"]
    Release --> App
    App --> Worker["Root worker verifies, backs up and applies"]
    Worker --> Installer["AutoRoot installer"]
```

- `https://t-rex-xp.github.io/bc-manager/registry.json` lists the patches.
- ZIPs are assets of releases tagged `<id>-v<version>`. They are not in git.
- Pages also mirrors the current ZIPs. BC Manager 1.1.0.143 and older and the
  desktop installer refuse redirects, which GitHub release downloads need.

There is no server to run. The signed catalog service that earlier versions used
was removed from this repository.

## App structure

- `applicationui.*` and `assets/*.qml`: the Cascades interface.
- `fetch/`: an unprivileged Go process for HTTPS, because the phone's own Qt only
  offers old TLS versions. It accepts the registry address and this
  repository's release assets, requires TLS 1.2, trusts ISRG Root X1 and follows
  one redirect, from GitHub to `release-assets.githubusercontent.com`. It sends
  no device details.
- `catalog.*`: strict registry and ZIP parsing.
- `worker.cpp`: a one-shot root process. It checks size, SHA-256 and identity
  again on root-owned copies before changing anything.

The BAR contains the worker as an AutoRoot package. On the first refresh the app
installs it with the phone's `/var/rootdata/installer` if it is missing or
different. Installed state and rollback backups are in
`/var/rootdata/bcm-manager`. The app ID is `bcman.blackcurrant.cloud`.

**Install application BAR** on the Local tab installs an ordinary BB10 app.
BB10 enforces its own signature and install policy.

## Install, update, repair and uninstall

Installing the same,
intact version changes nothing. To update or repair, the worker detaches the
package's own mappings, moves the package to
`/var/rootdata/bcm-manager/previous-<id>-<time>-<pid>`, restores and verifies the
original files, and runs the native installer as a fresh install. It then checks
the files, mappings and app access. A failure restores the previous package. An
interruption leaves a journal, and **Undo interrupted change** finishes the
rollback. Downgrades are refused.

Original files come from the file still on the phone, the BAR inside the
installed package, or the patch recipe undone on its own output. On firmware
10.3.3.3216 each one is compared with a known SHA-256.

`known-releases.hpp` lets the app name a version that an older package never
recorded. Run `scripts/generate-known-releases.py` after registering a patch.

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
Keep the BAR and unlock file private. The registry marks the patches
that need a prepared bridge.

**Do not publish a device's prepared `neo-bridge.zip` or private `patch.zip`.**

## Build and validate the app

### Build and deploy commands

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

Run `go test ./...` in `src/native/bcm-manager/fetch`, and the host tests from
the root:

```sh
sh tests/native/bcm/run-host.sh
```

The native host runner requires Qt5Core/OpenSSL/libarchive development packages;
the release build uses BB10 Qt4.8. `BCM_ISOLATED_ROOT_TESTS=1` enables installed
version/status fixtures only inside a root Docker container. They verify unknown,
old, current and modified installations, missing prerequisites and recovery guards
without touching a handset. Native compilation and host fixtures do not establish actual Cascades layout, BB10 root handoff, native package
activation or reboot persistence. Those remain separate handset acceptance tests.

Before distributing a BAR, launch it on BB10 and open its package detail pages,
application menu, Settings, Activities. Exercise both themes and
relaunch with a saved override. The host catalog/worker tests do not instantiate
Cascades QML. For the top-bezel menu, QML uses `Menu.definition: MenuDefinition`;
the C++ class name `Menu` is an uncreatable QML type and prevents startup.
Inspect the app's actual `bcman.blackcurrant.cloud.…` slog2 buffer name for QML
load errors; filtering only by the executable name can miss those messages.
