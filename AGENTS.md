# BC Manager: guide for AI coding assistants

BC Manager is a native BlackBerry 10 app that installs reviewed AutoRoot
patches as root. This repository is public.

## Where things are

| Path | Contents |
| --- | --- |
| `src/native/bcm-manager/applicationui.*`, `assets/*.qml` | Cascades interface |
| `src/native/bcm-manager/worker.cpp` | Root worker: install, update, repair, uninstall, rollback |
| `src/native/bcm-manager/catalog.*` | Registry and archive parsing |
| `src/native/bcm-manager/fetch` | Go HTTPS downloader |
| `registry/registry.json`, `registry/releases.json` | Patch list, and the size and SHA-256 of every published ZIP |
| GitHub releases tagged `<id>-v<version>` | Patch ZIPs |
| `tests`, `tests/native/bcm` | Host tests |

Read [docs/USER_GUIDE.md](docs/USER_GUIDE.md) for behavior,
[docs/BCM_MANAGER.md](docs/BCM_MANAGER.md) for the build and handset contract,
[registry/README.md](registry/README.md) for the registry format and
`src/native/bcm-manager/DESIGN.md` before changing the interface. Use the
[registry skill](.agents/skills/bc-manager-registry/SKILL.md) for registry work.

## Rules

- Never commit private keys, tokens, a prepared `neo-bridge` package, or stock
  files captured from BlackBerry firmware. Keep phone addresses, account names
  and local paths out of docs, screenshots and logs.
- Never commit a ZIP or BAR. Patches and app builds are GitHub release assets.
- Published ZIPs are immutable. Changed bytes need a new version. Use
  `python scripts/register-patch.py <id> <zip>` and follow
  [Publish a patch version](registry/README.md#publish-a-patch-version).
- Keep `artifact.url` on the Pages mirror. Older apps and the desktop installer
  refuse redirects and depend on it.
- `packageId` is the identity on the phone and can differ from the registry
  `id`. Weather is one example.
- Native code must compile as C++98 with Qt 4 for the phone and with Qt 5 on the
  host. Warnings are errors in the phone build.
- The interface uses stock Cascades controls. Keep each list row to a name,
  the installed version and the latest version.

## Worker invariants

- Installing the version that is already present and intact changes nothing.
- Before an update, detach only the package's own mappings and restore verified
  original files. The native installer can otherwise truncate a file through its
  own mapping.
- Keep the previous package and a journal until the new one is verified. Any
  failure or interruption must be able to return to the previous version.
- Keep device state in `data/private` and `init/private` across updates.
- Installed folders must be readable by the apps that use the mapped files.
- Restore system links that a mapping replaced, such as `eagent`.
- Never reboot the phone or weaken signature, size, hash or path checks.

## Checks

Linux, with the packages listed in `.github/workflows/host.yml`:

```sh
python3 scripts/validate-registry.py
bash tests/native/bcm/run-host.sh
(cd src/native/bcm-manager/fetch && go test ./...)
```

Worker tests that write to system paths run only as root in a disposable
container with `BCM_ISOLATED_ROOT_TESTS=1`. Never set it on a real machine.
Report skipped tests and anything not checked on a phone.

## Release

Push a `bc-manager-vMAJOR.MINOR.PATCH.BUILD` tag from `main`. The release
workflow builds the BAR, creates the GitHub release and publishes the same file
to App World. Versions must increase. Publish only when a maintainer asks.
