---
name: bc-manager-registry
description: Maintain the shared BC Manager community registry, AutoRoot ZIP manifests, and module icons used by the BB10 handset app and BlackCurrant desktop installer. Use when adding or updating an online module or changing how either app reads the registry or displays its artwork.
---

# Maintain the BC Manager registry

Read the [shared registry protocol and manifest contract](../../../registry/README.md)
in the BC Manager checkout. BC Manager owns the registry and artwork. The
BlackCurrant installer repository owns the desktop reader in `src/modules.rs`
and the Online modules rows in `src/main.rs`.

1. For an icon change, update the public PNG and the BB10 bundled PNG from
   the same file. Use 128×128 for new artwork and preserve the original
   dimensions of smaller stock icons. Use the registry slug for the handset
   filename even when it differs from the AutoRoot `Package-Id`. Update
   `icon.path` and `icon.alt` when needed. Run `python scripts/validate-registry.py`.
2. For a manifest or reader change, compare the proposed entry against both
   `parseRegistry` in the handset's `src/native/bcm-manager/catalog.cpp` and
   `parse_registry` in the desktop core. Preserve the identity and version
   semantics of existing entries. Publish a new version when ZIP
   bytes change, following "Publish a patch version" in the protocol. ZIPs are
   GitHub release assets and are never committed. Use `source-only` until a distributable ZIP has been reviewed.
3. Use the verification steps in the protocol for each affected client. Check
   the same module's artwork in both clients when changing rendering. The
   desktop app picks up published artwork on refresh. BC Manager displays the
   artwork from its installed BAR, so compare against the matching handset
   build.
