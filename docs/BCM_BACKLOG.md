# BC Manager backlog

BC Manager delivers registry ZIPs with pinned SHA-256 digests over HTTPS and
uses the existing AutoRoot installer. The legacy catalog has a separate signed
release path. BB10 application BARs retain their native format and signatures.
Keep offline firmware images on the existing build and recovery
path. [Package layout](PACKAGE_LAYOUT.md) · [Current manager](BCM_MANAGER.md)

## Package lifecycle

- [x] **Review before applying.** The worker resolves transitive dependencies
  in signed catalog order and runs the same preflight on staged ZIPs for
  review and apply. The review shows which packages will be installed,
  updated, or retained. Apply requires confirmation and a fresh matching
  plan. Isolated worker tests cover stale approval, a tampered ZIP, and
  review without changes to installed files, version records, or checkpoints.
- [x] **Protect active mappings.** Review and apply check the alias claims
  carried in the selected packages' existing signed proofs. The worker blocks
  conflicting destinations, overlapping claims from different add-ons, and
  active aliases to another add-on. The host fixtures cover these checks
  alongside ordinary stock paths and same-owner aliases.
- [x] **Constrain byte recipes to known stock inputs.** Publishers can sign
  the exact paths and SHA-256 digests of every recipe input in a package.
  The worker checks the inputs before a fresh recipe stage. Catalog schema 2
  lets older managers reject releases that require the new check.
- [ ] **Firmware compatibility and ownership.** Add signed compatibility
  metadata for device families, supported firmware builds and installer versions. Record
  verified package-owned files and historical mappings so planning can check
  inactive claims and declared replacements as well as active aliases. Keep legacy
  catalogs readable under the existing guards. Exercise an incompatible
  base image, a drifted OEM input, conflicting mappings, and insufficient
  space before staging, backup, or apply can change managed state.
- [x] **Recover verified completion.** The worker records the signed catalog
  identity and selected packages after installed-state checks pass. Recovery
  verifies installed state again before committing the checkpoint and clearing
  the pending marker. Isolated tests cover both sides of checkpoint creation
  and refusal after installed bytes drift or when the completion marker is absent.
- [ ] **Recover earlier interruptions.** Journal the completed steps from
  staging through final commit. Resume or restore an interrupted apply only
  where the package has an explicit, verified recovery path. Preserve backups
  and expose the PC recovery path when the worker cannot establish a safe
  outcome. Test repeat recovery, interruptions between steps, and durability
  on QNX. Reissue known-good public content under a higher signed version when
  rolling back a release.
- [ ] **Verify activation and reboot separately.** Distinguish verified files
  and mappings from active behavior, pending reboot, and reboot-verified
  behavior. Define package-specific checks for the service or application
  the operator expects to use. Verify asynchronous activation, then repeat
  the checks after reboot before promoting packages that affect system
  services or boot.
- [ ] **Remove managed packages safely.** Plan removal against recorded
  ownership and reverse dependencies. Restore package-owned mappings and
  retire only verified package-owned outputs. Preserve shared files,
  independently installed prerequisites, private configuration and account
  data. Refuse ambiguous or drifted ownership and keep recovery available.

## Rollout

- [ ] **Verify review and recovery on a handset.** Install the matching
  BAR/bootstrap on a supported AutoRoot handset. With one low-risk data-only
  add-on, verify preflight rejection, cancellation without changes, recovery
  after verified completion, and a second run retaining the verified version.
  Expand to byte recipes and service packages after the pilot passes.
- [x] **BAR-based patch delivery removed.** Patch carriers, the BCM BAR import
  flows and the `uds_register` BAR carrier are gone. Addon packages apply only
  as verified ZIPs from the signed catalog or the PC installer; the only BAR
  that ships separately is the private Neo-bridge carrier with its unlock file.

## Platforms

- [ ] **Tablet / PlayBook port.** Deferred at the user's request. Investigate a
  separate build for BlackBerry Tablet OS, its native UI/runtime and root
  installation contract. Preserve the existing HTTPS feed and telemetry
  contract where compatible. Design for 1024×600 landscape and portrait,
  then validate launch, package inventory, installation and recovery on a
  physical PlayBook. The BB10 Cascades 10.3.1 phone BAR is not a Tablet OS build.
