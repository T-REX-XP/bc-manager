# Community registry

Submit an entry by pull request to `registry.json`. Every entry needs a stable
`id`, source and support URLs, the add-on's `Package-Id`, author and maintainer,
firmware and device scope, requirements, license status, risk description, and
state. The registry is public discovery metadata. It cannot authorize a root
install. The signed BC Manager catalog remains the only install source.

Use `source-only` until a reproducible ZIP is built and reviewed. An
`installable` entry must include an immutable HTTPS `artifact` with URL,
SHA-256, byte size and version, and the same release must be published through
the signed catalog. Do not put mutable branch ZIP URLs in `artifact`.

Validate with `python scripts/validate-registry.py`. The Pages site reads this
same JSON after the workflow copies it into the published directory.
