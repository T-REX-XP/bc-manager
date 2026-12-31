# BC Manager

Standalone BlackBerry 10 Cascades app and service for installing reviewed
AutoRoot add-ons. The phone app and [static site](site/) read the same
[registry](registry/README.md) as the BlackCurrant desktop installer. Installable
entries provide an immutable ZIP, byte size and SHA-256 digest. Signatures are
optional. Use the [shared registry skill](.agents/skills/bc-manager-registry/SKILL.md)
when editing the registry or its artwork.

## Layout

- `src/native/bcm-manager`: Cascades app, root worker, and HTTPS downloader.
- `src/bcm-backend`: Go catalog and package service.
- `scripts`: BAR build, verified deployment and catalog publishing.
- `registry/registry.json`: versioned community add-on index.
- `addons/<id>/<version>.zip`: reviewed binary packages served by Pages.
- `site`: GitHub Pages frontend that reads the registry JSON.
- `docs/BCM_MANAGER.md`: detailed build, publication and handset contract.

## Build and checks

The phone build needs the BB10 10.3.1 NDK, Java 8, Docker, the pinned QNX Go
toolchain image and the catalog's RSA **public** verification key. From
PowerShell:

```powershell
./scripts/build-bcm-manager.ps1 -Ndk C:\SDK\bbndk -JavaHome C:\SDK\java8 -ReleasePublicKey C:\keys\bcm-public.pem -NextBuild
```

Run the host checks with `py -3 scripts/validate-registry.py`, `go test ./...`
in each Go module, and the Python tests in `tests/`. Build output and private
keys stay outside Git. See [PLAN.md](PLAN.md) for the extraction and release
backlog.

GitHub Pages is published from `main` by `.github/workflows/pages.yml`. Enable
Pages with **GitHub Actions** as the source after creating the remote repository.
The app loads `https://t-rex-xp.github.io/bc-manager/registry.json` on launch.
Its ActionBar opens local application BARs and versioned AutoRoot patch ZIPs
with the system file picker. A patch installed from disk is reviewed and checked
by the root worker; publishing it in the registry makes it discoverable to all
users. The installation log is on the ActionBar and refresh is in the app menu.

## GitHub pipelines

`host.yml` checks the registry, Go services and native host fixtures on every
push and pull request. `bc-manager-release.yml` builds the BAR and matching
bootstrap on a GitHub hosted Ubuntu runner using pinned BB10 NDK and QNX Go
Docker images. Set the repository variable
`BCM_RELEASE_PUBLIC_KEY` to the existing catalog verification public PEM. Run
the workflow on `main` with a new build number, or push a
`bc-manager-vMAJOR.MINOR.PATCH.BUILD` tag matching `bar-descriptor.xml`.
The release has one BAR asset; its SHA-256 is in the release notes. The workflow
artifact retains the bootstrap ZIP and build receipt for operator recovery.
The release job restores compressed caches of the immutable Docker images and
the QNX Go compiler output. It skips saving an image cache when runner disk
space is low; the build still pulls the pinned images.

The CamLog fork has its own pipeline that builds and verifies a versioned ARM
ZIP and publishes it from a `vMAJOR.MINOR.PATCH.BUILD` tag. Reviewed public
ZIPs are committed under `addons/`; the Pages workflow verifies and stages
them from this repository. The phone verifies size and SHA-256 again before a
reviewed root install. See [the distribution layout](registry/README.md).
