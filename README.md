# BC Manager

Install, update, repair and remove patches on a rooted BlackBerry 10 phone.

| Patch list | Patch details | Review before installing |
| --- | --- | --- |
| ![Patch list](docs/images/list-updates.png) | ![Patch details](docs/images/details.png) | ![Review](docs/images/review.png) |

- See the version on your phone next to the latest one.
- Update in place. If an update fails, the previous version comes back.
- Check and repair a patch as often as you like. Intact files are not touched.
- Uninstall a patch and get the original files back.

## Get the app

Install it from [BlackCurrant App World](https://appworld.blackcurrant.cloud/apps/bc-manager-8d6f2ab9)
or from the [GitHub releases](https://github.com/T-REX-XP/bc-manager/releases).
Installing patches needs BB10 10.3.1 or newer and AutoRoot v4. Some patches also
need a prepared Neo Bridge. The [user guide](docs/USER_GUIDE.md) explains the
requirements and every screen.

Browse the patches on the [community add-ons site](https://t-rex-xp.github.io/bc-manager/).

## For developers

The phone app, the [website](site/) and the BlackCurrant desktop installer read
the same [registry](registry/README.md). Patch ZIPs and app builds are
[GitHub release](https://github.com/T-REX-XP/bc-manager/releases) assets; the
registry pins their size and SHA-256. AI coding assistants should start with
[AGENTS.md](AGENTS.md).

## Layout

- `src/native/bcm-manager`: Cascades app, root worker and HTTPS downloader.
- `registry`: the patch list and the record of every published version.
- `site`: the GitHub Pages website.
- `scripts`: app build, phone deployment and registry tools.
- `tests`: host tests.
- `docs`: [user guide](docs/USER_GUIDE.md) and [reference](docs/BCM_MANAGER.md).

## Build and checks

The phone build needs the BB10 10.3.1 NDK, Java 8, Docker, the pinned QNX Go
toolchain image and the release RSA **public** key. From
PowerShell:

```powershell
./scripts/build-bcm-manager.ps1 -Ndk C:\SDK\bbndk -JavaHome C:\SDK\java8 -ReleasePublicKey C:\keys\bcm-public.pem -NextBuild
```

Run the host checks with `py -3 scripts/validate-registry.py`, `go test ./...`
in `src/native/bcm-manager/fetch`, and the Python tests in `tests/`. Build output
and private keys stay outside Git.

## GitHub pipelines

`host.yml` checks the registry, downloader and native host fixtures on every
push and pull request. `bc-manager-release.yml` builds the BAR and matching
bootstrap on a GitHub hosted Ubuntu runner using pinned BB10 NDK and QNX Go
Docker images. Set the repository variable
`BCM_RELEASE_PUBLIC_KEY` to the release public key PEM. Run
the workflow on `main` with a new build number, or push a
`bc-manager-vMAJOR.MINOR.PATCH.BUILD` tag matching `bar-descriptor.xml`.
The release has one BAR asset; its SHA-256 is in the release notes. The workflow
artifact retains the bootstrap ZIP and build receipt for operator recovery.
The release job restores compressed caches of the immutable Docker images and
the QNX Go compiler output. It skips saving an image cache when runner disk
space is low; the build still pulls the pinned images.

After the GitHub release, `publish-appworld.yml` sends the same BAR to the
BC Manager listing in BlackCurrant App World and releases it there. It needs the
repository secret `BB_WORLD_TOKEN`: a publish token created under **Release
pipeline** on the listing's page in the App World publisher portal. If that step
fails, run the workflow by hand with the released version.

`pages.yml` validates the registry, downloads the current ZIPs from their releases,
checks them and publishes the website with a mirror for older app versions.
