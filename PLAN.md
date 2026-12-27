# BC Manager extraction and community registry

## Architecture

1. Move the BC Manager app, worker, downloader, backend, feed publisher, build scripts, and their direct inputs into this repository. Preserve the existing package and API contracts while removing paths that depend on the Patcher4 tree.
2. Keep the signed catalog as the only on-device install authority. A public registry is discovery metadata and never grants root installation rights by itself.
3. Store registry entries as JSON in this repository. A generated static site reads the same JSON and links to source, support, and release pages. A future feed publisher can promote a reviewed ZIP to the signed catalog with immutable URL, size, SHA-256, dependency and compatibility proofs.
4. Add the CamLog fork as the first entry. Its current source builds a ZIP but does not publish an immutable release asset; show it as source available, not installable.

## Backlog

- [x] Add hosted host checks, BAR release pipeline and CamLog source release pipeline with pinned toolchains and cached Docker images.
- [x] Extract source and build/deploy tools with a standalone build path.
- [ ] Preserve and run host tests for catalog, worker and backend.
- [x] Define and validate versioned registry JSON, including source, author, package ID, device/firmware, license, risk and artifact state.
- [x] Add CamLog metadata and a public contribution guide.
- [x] Generate a static registry site from JSON and publish with GitHub Pages workflow.
- [x] Expose registry discovery in BC Manager without allowing unsigned installs.
- [ ] Build CamLog with its pinned CI toolchain; review it, publish an immutable ZIP and sign a catalog update.
- [ ] Validate install, undo and reboot behavior on supported devices.

## Release gates

For a registry entry to become installable, require a versioned ZIP asset, fixed SHA-256 and size, a reviewed package manifest, compatible device and firmware declarations, the existing signed catalog proof, and a handset test. The site must label entries that have not passed these gates.
