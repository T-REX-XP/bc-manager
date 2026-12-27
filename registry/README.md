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

Use `source-only` until a reproducible ZIP is built and reviewed. An
`installable` entry must include an immutable HTTPS `artifact` with `version`,
`url`, `sourceUrl`, `sha256`, and `size`. The source URL points to a versioned
GitHub release ZIP. The Pages workflow mirrors it at the registry URL only
when its size and digest match. The phone verifies the mirror again, then uses
the existing AutoRoot installer after an explicit review. Do not use mutable
branch ZIP URLs. An installed add-on is shown as Installed; removal preserves
a root backup and requires a handset restart to restore stock behavior.

Validate with `python scripts/validate-registry.py`. The Pages site and the
phone app read the same JSON after the workflow copies it into the published
directory. The phone app displays a bundled thumbnail for known add-ons and a
default icon for others.
