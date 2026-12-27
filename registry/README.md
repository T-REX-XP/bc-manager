# Community registry

Submit an entry by pull request to `registry.json`. Every entry needs a stable
`id`, source and support URLs, the add-on's `Package-Id`, author and maintainer,
firmware and device scope, requirements, license status, risk description, and
state. Add-on authors do not need to sign their source, ZIP, or metadata. They
may publish a signature as optional provenance. The phone verifies the ZIP's
size, SHA-256, package identity, and version before showing an install review.

Each entry also needs `icon: {"path": "icons/<id>.png", "alt": "Short icon description"}`
or an SVG path. Commit the icon under `site/icons/`. A 128×128 PNG under
`src/native/bcm-manager/assets/packages/<id>.png` gives the handset the same
artwork; otherwise it uses the default icon.

Use `source-only` until a distributable ZIP is built and reviewed. An
`installable` entry must include an `artifact` with `version`, `url`,
`repositoryPath`, `sha256`, and `size`. Store the immutable ZIP at
`addons/<id>/<version>.zip`; the Pages workflow copies it to the artifact URL
only when its size and digest match. The phone verifies the published copy again, then uses
the existing AutoRoot installer after an explicit review. Do not use mutable
branch ZIP URLs. An installed add-on is shown as Installed; removal preserves
a root backup and requires a handset restart to restore stock behavior.

Validate with `python scripts/validate-registry.py`. The Pages site and the
phone app read the same JSON after the workflow copies it into the published
directory. The phone app displays a bundled thumbnail for known add-ons and a
default icon for others. A new icon needs an app release to reach the handset.

## Binary distribution layout

`registry/registry.json` is the canonical index. Each `addons/<id>/` directory
contains versioned AutoRoot ZIPs and no source tree. Put public artwork in
`site/icons/<id>.png`; bundle a matching 128×128 image in
`src/native/bcm-manager/assets/packages/<id>.png` for the handset. The registry
entry identifies the package inside the ZIP with `packageId`, which may differ
from the registry slug. Keep an existing version immutable; publish changes
with a new four-part version and new ZIP path. Pages serves the flat URL
`addons/<id>-<version>.zip` expected by the current app.

The seven Patcher4 packages were imported from its reviewed 2026-12-25 public
release. `scripts/import-patcher4-addons.py` pins each original release ZIP
digest, retains the binary payload and permissions, removes the release's
unsupported root `RELEASE` marker, and adds `Package-Version: 2026.12.25.0`
to each manifest for BC Manager's install/status contract. The prepared
Neo Bridge ZIP is excluded because it carries a handset-specific identity.
Packages that depend on a prepared bridge say so in `requires`; the registry
does not supply or provision that private bridge.
