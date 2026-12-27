# Distributable packages

Each distributable `src/packages/<name>/` with `MANIFEST` is a complete package.
Packing only archives that folder; it does not build code or import firmware
from another repository. The public `neo-bridge` template uses `MANIFEST.in`:
it requires host preparation before distribution. Shared packers skip template
folders and refuse an explicitly selected template rather than emit a broken ZIP.

The optional `volte` package includes its manager, stock-crypto adapter and
carrier profiles, plus an additive Navigator byte recipe and uniquely named
icon assets. It preserves the BlackBerry/BBM indicator and all other stock
slots. Handset testing rejected postboot Navigator reload with `EPERM`, and the
attempt was rolled back. VoLTE is withdrawn from public distribution. Its build
source remains available for diagnosis and rollback research. See [VoLTE](VOLTE.md).

Packages use the [AutoRoot v4 format](https://bb10.root.sx/blog/autoroot-v4):

- `MANIFEST`: package identity and type.
- `pkg.bar`: optional original signed application; native-only packages need no BAR.
- `data/patch` or `init/patch`: expected old/new bytes applied by the native installer.
- `data/links`: file copies and prefix aliases.
- `data/perms`: owners and permissions, including generated outputs.
- `init/trusted`: paths relative to `init/`, registered by the installer and restored at boot.
- `init/start.sh`: optional service activation, only where necessary.

Maintained packages use `data/patch` and generate OEM outputs under `data/`.
The original BBID package retains `init/patch` as the documented exception.
`init/` owns activation and relative trust declarations. Both recipe stages are
supported by the native installer; this is our source-layout convention.

There is no `package.json`, private recipe directory, secondary patch engine or
legacy `/var/rootdata/addons` registration. The upstream installer and `btool`
are unchanged. BBID's obsolete old-`btool` constructor repair is removed.
Host-only expected OEM output hashes live in `tests/fixtures/package-outputs.json`;
they are never packaged or checked as a runtime startup gate.

All trusted entries use paths relative to `init/`, such as `appworld-adapter`
or `../data/rimlocp`. The native initializer trusts `start.sh` automatically,
so it is omitted from these lists. The App World startup script selects
its own `init/` directory before launching its helper and writing `startup.log`.

| Package | Native patch outputs | Remaining startup action |
| --- | --- | --- |
| Weather | Two libraries and two QML components hiding AccuWeather branding | None; reopen Weather after installation |
| Geolocation | `rimlocp` | Stop/start the provider with its original service identity |
| BBID | `init/eagent-msm8x60` | Original script: stop and start the stock `bbidd` |
| App World | Downloader and StoreFront, one TLS argument byte each | Attach nondeleting private prefixes, then refresh idle downloader registration |
| Maps | App-private `libnbbase.so`, five-byte hostname normalization | None; reopen Maps with a prepared `neo-bridge` |
| [`uds_register`](UDS_REGISTER.md) | None | Administrator provisions each authorized Hub integration explicitly |

The standalone App World, BBID, SCEP and Weather carrier configs
use `blackcurrant.cloud` service hosts. The prepared bridge also uses
`glquery.blackcurrant.cloud` for Geolocation. Standalone Geolocation and
the Weather library fallback still use the previous hostnames because the
longer names do not fit their existing firmware string slots.

The `src/packages/neo-bridge` input folder owns the public
manifest template, Go license, native links, permissions, trust list, restart
policy and launcher.
The Go host tool reads these files through `--packages`; no second copy is
embedded in its source. Preparation adds the QNX executable, explicit API
configuration, selected public trust, network rules and private leaf identity
to a new output directory and renames `MANIFEST.in` to `MANIFEST` there. That
complete output produces ZIP packages only. Updates also use `--packages`
and preserve the retained identity. See [neo-bridge](../src/neo-bridge/README.md).

Neo-bridge's startup uses `on -d` to detach one launcher, which waits for one
foreground Go worker. The native initializer still owns boot activation.
Private keys and host-specific configuration are not public template inputs.

Prepared neo-bridge packages own one upstream CA file per exact certificate
set, shared through explicit service `ca_file` references. Preparation receipts
record fingerprints and consumers. The optional unsigned upgrade migration
changes this layout before signing, preserving local identity and app-specific
trust. Existing standalone public package inputs and BBID remain self-contained.

BBID keeps the layout of the supplied original package: ten files,
Package-Id `bbid-fix`, recipe `init/patch`, relative `init/trusted` entry and the
original three-line startup script. It contains no custom adapter, enrollment
launcher, watchdog, status machinery or third-party runtime. The original
permissions are retained. Its `MANIFEST` omits `Package-Type` and it has no
`pkg.bar`, which both shared packers support. The restored-firmware run verified
native grants with the retained account. Fresh interactive sign-in and reboot
validation of this original package remain pending. Older installations
under `/var/addons/bbid` are not automatically removed by the new package ID.

App World is a data-only package for the installed matching application. It
contains no `pkg.bar`; prepared releases must retain this boundary. Its root
startup preservation fix must not depend on reinstalling an App World BAR.

App World's application recipes use `!`, generating patched copies without
automatic aliases. Its existing adapter reads `data/prefixes`, using the same
`ln:source:destination` declaration syntax, and attaches the six mappings
through process-manager APIs without deleting backing files. The upstream
native initializer ignores that adapter-owned declaration. Native `links`
must not replace App World's signed inputs: that handler calls filesystem
`unlink()` before attaching a volatile prefix. The original signed files,
existing private library directory and root proxy must survive independently
of these mappings. Host release inventories also track the declared prefix
destinations. ARM recipe replay and native adapter contracts cover preservation;
handset reboot acceptance remains separate.

App World changes only the protocol argument in Downloader and StoreFront from
`TlsV1` (`2`) to `SecureProtocols` (`5`): two bytes across two generated outputs.
The application loads system Qt on the validated firmware, so the unused private
Qt output, prefix, permissions and trust entry are removed. No system Qt is
patched. Empty-panel contracts are enforced by the App World backend; the
StoreFront bounds guard stays removed. Existing installations need documented
verified namespace recovery before retiring their old Qt mapping/output or
replacing generated application outputs; the shared update guard remains in force.

This branch removes stock BBM from newly patched images and ships no BBM
addon. Existing phones require their own upgrade or removal procedure.

Maps owns its unchanged signed BAR, five-byte `data/patch`, one app-private
library link, permissions and trust declaration under `src/packages/maps`.
The recipe generates `libnbbase.so` from matching stock firmware, changing only
empty and explicit hostnames to the existing `B` endpoint. Identity, port and
protocol retain OEM behavior. Neither `libmaps.so.1.0.0`, QML nor ELF headers
are modified. There are no certificates in the Maps package. Preparation adds
one public `local-ca.pem` to neo-bridge and two native hash aliases under the
original `/etc/openssl/certs`; Maps' bundled curl verifies TLS through that
directory without a code patch. Always prepare Maps and its bridge together.
No Go recipe generator, patched OEM library or modified QML is shipped.
The generated `data/libnbbase.so` is selected by `data/links` and trusted as
`../data/libnbbase.so`. Existing `init/patch` must be backed up and retired before
updating; the shared installer refuses a stale automatic recipe before upload.

The prepared Weather companion uses the canonical signed BAR and the two
branding QML recipes only. Neo-bridge preparation/upgrade removes its direct-mode
library patches, public CA, carrier file and library trust/alias declarations
from that output. Native installation generates the QML and its aliases; the
stock Weather libraries and original-hostname proxy setup remain in use. The
public `src/packages/weather` package continues to support standalone direct use.

The [remaining application patch audit](reports/other-app-patch-audit-2026-10-26.md)
removes 40 redundant geolocation writes after a completed helper and a terminated
CA string. It retains the native reporting/transport changes. Its prepared
bridge variant also omits the 14 replacement-hostname edits, changing 106 OEM
bytes in total. Maps' hostname/CA-path integration, Weather branding and BBID
native integration remain functional requirements of the current design.

Handwritten C/C++ source belongs under `src/native`. The legacy branch retains
the BBM package and its release workflow.


Build archives with PowerShell or POSIX shell:

```powershell
powershell -NoProfile -File scripts/pack.ps1
```

```sh
sh scripts/pack.sh
```

Pass package names to pack a subset. Both packers exclude host caches and
preserve the supplied payload bytes. All package builders produce ZIP files only.
Successful repacking removes that package's obsolete `.papp` duplicate; a failed
build preserves existing archives. No SDK or firmware workspace is required for packing.

Install with `/var/rootdata/installer`, or use the shared
[SSH wrappers](WEATHER_PACKAGE_SSH.md). They support normal and `!` patch sources
and refuse active addon overlays to prevent native self-copy corruption.
Use the packages on the matching fresh AutoRoot v4 installation; these changes
do not erase existing account state or remove live overlays.

Offline checks cover native ARM patch execution against known OEM inputs,
output hashes, application TLS arguments, trust/permission inputs, stock BAR
signatures, service contracts and both archive wrappers. Dated deployment and
feature receipts in the [documentation index](README.md) record handset checks;
reboot persistence of the current package set remains untested.

Complete bridge releases use `scripts/build-bridge-release.ps1`, which preserves
the retained identity, refreshes selected companions and network assets, and
emits only ZIP packages with generic installers, a receipt and checksums.
Its receipt also contains checksum-verified read-only installation expectations.
Named selections use these expectations too, and can retain an independently
verified unchanged installation without a prior checkpoint. Public expected
native output checksums are keyed by complete recipes in host-only
`scripts/patch-checksums.json`; they are not a runtime checksum gate.
Release mode reads the ordered package list and native identities from the
existing receipt, verifies all listed files, and records a host checkpoint of
managed files and generated outputs after installation. Checkpoint-based updates
verify installed state before retaining unchanged packages; native overlay and
stale-recipe guards still apply to changed packages. Rollback backups live outside
the active addon scan, and cleanup retires only recorded obsolete inputs.
ZIP writers use a fixed 2000-01-01 timestamp without touching source mtimes;
content fingerprints exclude ZIP metadata. No new package manifest or handset
loader is introduced.
The handset command supports only `serve`/`check`; preparation commands belong
to `cmd/neo-bridge-tool`. See `src/neo-bridge/README.md` and the generated
release installation template at `docs/BRIDGE_INSTALL.md`.
