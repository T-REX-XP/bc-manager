# BC Manager — BlackCurrant Manager

Native BlackBerry 10 Cascades package manager. The service endpoint
is compiled into the app; package versions, dependencies and artifacts come from
the publisher-signed backend catalog.

Package details list required package titles and inclusive minimum versions.
Signed `requires_versions` entries accompany `requires`; incompatible catalog
versions are rejected before downloads or installation. Required packages and
their transitive dependencies are selected in catalog order. Legacy name-only
requirements show the catalog version, and private `required_addons` are marked
as needing configuration on this phone. See `docs/BCM_MANAGER.md` for publication syntax.

New package versions include their build: `MAJOR.MINOR.PATCH.BUILD`, including
date versions such as `2026.10.31.2`. Existing three-part versions are retained
only unchanged and compare as build 0. Package details and telemetry keep the
full version. Native app outputs also include their BAR build number; use
`scripts/build-bcm-manager.ps1 -BuildNumber N` to release another build without
overwriting older BARs, bootstrap ZIPs or per-build receipts.

Package details show the creator from each package's signed `author` metadata.
Credits wrap as plain text in either theme. Legacy catalogs without attribution
show Not specified; the publisher must provide an author for every new publication.

Swipe down from the top bezel and open Settings to choose Device default, Light,
or Dark. The choice applies immediately and is saved across launches. With Device
default, Cascades chooses the native style for the handset (including dark on
OLED models). All pages use native theme colors and system text styles.

The BAR supplies a native launch splash at the six BB10 phone resolutions,
including landscape. Its editable source is `artwork/splash.svg`; regenerate
the PNGs with `scripts/render-bcm-splash.py` and PhotoCraft. BB10 removes its
launch image at the first app frame. `assets/StartupPage.qml` then presents the
same original mark and native app title while initialization runs independently.
The startup page lasts at least 750 ms and hands over to the package list by
1500 ms, even if the network is slow. It does not replay on refresh or resume.
The transparent startup mark is exported by the same script (`--mark-only`
refreshes only that asset).

`assets/ActiveFrame.qml` is a native SceneCover. It shows update availability,
work in progress or an attention state while minimized. It follows the app theme
and changes only with the existing model; no background polling is added.
The background permission allows an already-started operation to continue.
The phone BAR requires BB10 10.3.1 or newer and retains rotation. Vertical
pages constrain their width so long versions and notes wrap on small phones;
the installation log fills the remaining page height. Tablet support, including
PlayBook Tablet OS, is a [separate deferred port](../../../docs/BCM_BACKLOG.md).

Current native visual evidence is for build 1.1.0.10 on a 720×720 handset.
Build 1.1.0.15 still needs fresh startup, active-frame and phone-layout captures;
host inspection of the six splash PNGs does not establish handset acceptance.

See the [setup and maintenance runbook](../../../docs/BCM_OPERATIONS.md) for
phone enrollment, package updates and recovery, and the
[component reference](../../../docs/BCM_MANAGER.md) for build and acceptance.
`applicationui.*` owns UI state and cancellable download progress. `fetch/` is
the unprivileged Go HTTPS child process, using TLS 1.2 or newer with the packaged
public CA and the fixed BCM origin. It avoids the handset Qt TLS 1.0 client path.
`catalog.*` owns strict
signature/archive validation. `worker.cpp` owns one-shot privileged installation
through AutoRoot's existing installer and its root-only transaction records.
The BAR embeds `self-bootstrap.zip`, a worker-only AutoRoot package. On first
Refresh, the app installs this package through the handset's trusted AutoRoot
installer if its root worker is missing or differs from the BAR. No separate
bootstrap download is needed for normal handset setup.

The publisher key is a public build input. Build with `scripts/build-bcm-manager.ps1`,
prepare releases with `scripts/prepare-bcm-release.py`, and upload them using
`scripts/publish-bcm.py`. The Docker backend is in `src/bcm-backend` and
`docker-compose.bcm.yml`. Run `tests/native/bcm/run-host.sh` for host tests.
