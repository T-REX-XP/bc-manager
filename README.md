# BC Manager

Standalone BlackBerry 10 Cascades app and service for installing reviewed
AutoRoot add-ons. The phone app accepts only the existing publisher-signed
catalog. The [community registry](registry/README.md) and [static site](site/)
are discovery surfaces; a listing alone cannot authorize an install.

## Layout

- `src/native/bcm-manager`: Cascades app, root worker, and HTTPS downloader.
- `src/bcm-backend`: Go catalog and package service.
- `scripts`: BAR/bootstrap build, verified deployment and catalog publishing.
- `registry/registry.json`: versioned community add-on index.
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
The app's Community patches action expects
`https://t-rex-xp.github.io/bc-manager/`.
