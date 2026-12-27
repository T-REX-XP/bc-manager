# Community registry

Submit an entry by pull request to `registry.json`. Every entry needs a stable
`id`, source and support URLs, the add-on's `Package-Id`, author and maintainer,
firmware and device scope, requirements, license status, risk description, and
state. Add-on authors do not need to sign their source, ZIP, or metadata. They
may publish a signature as optional provenance. The registry is public discovery
metadata and does not authorize a root install by itself.

Use `source-only` until a reproducible ZIP is built and reviewed. An
`installable` entry must include an immutable HTTPS `artifact` with URL,
SHA-256, byte size and version. The current native app still installs from its
central catalog, whose publisher signature is enforced by that implementation.
This is a BC Manager catalog policy, not an add-on author signing requirement.
Do not put mutable branch ZIP URLs in `artifact`.

Validate with `python scripts/validate-registry.py`. The Pages site reads this
same JSON after the workflow copies it into the published directory.
