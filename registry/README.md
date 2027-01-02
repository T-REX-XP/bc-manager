# Community registry protocol

The BC Manager handset app, BlackCurrant desktop installer on Windows, Linux
and macOS, and the community website read the same published JSON. Maintainers
edit [registry.json](registry.json) in BC Manager. The Pages workflow validates
it, copies it to the site root and mirrors the current ZIPs from GitHub releases. [Published registry](https://t-rex-xp.github.io/bc-manager/registry.json)

## Registry manifest v1

Serve UTF-8 JSON with `schemaVersion` set to the number `1` and an `addons`
array. The optional `updated` date is for readers. Keep the file within
512 KiB and 256 entries for compatibility with the handset.

| Field | Contract |
| --- | --- |
| `id` | Stable, unique slug made of lowercase letters, digits and hyphen separators. It names the registry entry and the bundled handset thumbnail. |
| `packageId`, `version` | Exact AutoRoot manifest identity and four-part numeric package version. The package ID may differ from the registry slug. Keep all four version components in the data. |
| `name`, `summary` | Display name and short description. |
| `author`, `maintainer`, `source`, `support`, `license` | Provenance, HTTPS source and support links, and license status. `upstream` and `sourceRelease` are optional HTTPS links. Authors can publish signatures as optional provenance. |
| `platform`, `firmware`, `devices`, `requires`, `risk` | Target platform, compatibility, prerequisites and risk. The three plural fields are nonempty arrays of strings. |
| `icon` | Object with a relative `path` such as `icons/camera-log.png` and a short, descriptive `alt` of up to 120 characters. |
| `state`, `artifact` | Use `source-only` with `artifact: null` for discovery only. Use `installable` with a reviewed, versioned artifact. |

## Module icons

Use the same square PNG in both locations. Use 128×128 for new artwork and
preserve the original dimensions of smaller stock icons. Keep the artwork's
alpha channel. The publication check compares the two files byte for byte
and limits each PNG to 128×128 and 128 KiB.

| Consumer | Resolution | Fallback |
| --- | --- | --- |
| Desktop installer and website | Resolve `icon.path` relative to `https://t-rex-xp.github.io/bc-manager/`. Commit that file under `site/icons/`. | `icons/default.svg`. The installer can use its bundled brand mark if the default is unavailable. |
| BC Manager handset app | Bundle `src/native/bcm-manager/assets/packages/<id>.png` in the BAR. The handset looks up the thumbnail by registry `id` and can use it offline. | Bundled `packages/package.png` for entries missing from that BAR. |

For new artwork, use `icons/<id>.png`. The protocol still accepts existing
SVG paths. An SVG entry needs a matching bundled PNG to show the same artwork
on the handset. Icon paths use flat lowercase filenames under `icons/` with
letters, digits and hyphens. Pages publishes desktop and web artwork. A new
handset BAR release delivers updated bundled artwork.

## AutoRoot ZIP manifest

ZIPs are GitHub release assets and are never committed. The release tag is
`<id>-v<version>` and the asset is `<id>-<version>.zip`. `artifact.version` equals
the entry's `version`. `artifact.releaseUrl` is the release asset, which BC Manager
downloads. `artifact.url` is the Pages mirror for BC Manager 1.1.0.143 and older
and the desktop installer. `artifact.size` is the exact byte count and `artifact.sha256` is the
64-character lowercase hex digest of the published ZIP. Keep the ZIP within
128 MiB for the handset. Publish changed ZIP bytes with a new version and URL.

Include a root `MANIFEST` in the ZIP with one `Package-Id: <packageId>` and
one `Package-Version: <version>` line matching the registry. The publication
validator checks the manifest, archive layout, size and digest. At install
time, both apps verify the downloaded size, digest and package ID. BC Manager
also checks the manifest version on the handset. The apps show a review before
applying an AutoRoot ZIP. Confirm any firmware activation with the module's
own verification procedure.

## Publish a patch version

1. Add or update the entry in `registry.json`. Leave a new entry `source-only`.
2. Run `python scripts/register-patch.py <id> <zip>`. It checks the ZIP and
   updates `registry.json` and [releases.json](releases.json), which records the
   size and SHA-256 of every published version.
3. Create the release it names and upload the ZIP it names. Do not mark it as the
   latest release.
4. Run `python scripts/generate-known-releases.py` and
   `python scripts/validate-registry.py`, which downloads and checks the asset.
5. Push. Pages publishes the registry.

Never replace an asset. Changed bytes need a new version; a replaced asset fails
the size or SHA-256 check everywhere.

## Verification

Run `python scripts/validate-registry.py` from the BC Manager checkout. Use
`bash tests/native/bcm/run-host.sh` for changes to native registry handling and
`cargo test --locked --no-default-features` plus the CLI/MCP smoke test for
desktop parser changes. Compare the module rows and fallback in the desktop
Online modules tab and the handset Community screen when changing icon handling.
The [shared registry skill](../.agents/skills/bc-manager-registry/SKILL.md) and
[desktop build and smoke instructions](https://github.com/T-REX-XP/bb10-bar-installer#build-and-test)
cover the maintainer workflow.

## Patcher4 packages

The seven Patcher4 packages were imported from its reviewed 2026-12-25 public
release. The import kept the payload and permissions, removed the unsupported
root `RELEASE` marker and added `Package-Version` to each manifest. The prepared
Neo Bridge ZIP is excluded because it carries a handset-specific identity.
Packages that depend on a prepared bridge say so in `requires`; the registry
does not supply or provision that private bridge.
