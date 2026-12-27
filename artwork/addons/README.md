# Add-on icon artwork

These are artwork inputs for `scripts/normalize-addon-icons.py`, not patch
sources. The script writes matching 128×128 site and handset PNGs with Weather's
rounded alpha silhouette. It leaves the original BlackBerry World, Weather, Maps, and Camera
icons unchanged.

`uds-register.png` and `vpn-profile-sync.png` retain the Patcher4 release
artwork. The BBID and Location symbols were generated with
the built-in imagegen tool, then reduced to compact source PNGs here:

- BBID: slate tile with a pale person and key; no text.
- Location: forest teal tile with a lime pin and compass pointer; no text.

The originals from imagegen remain outside this repo in the tool's generated
image directory; these smaller project files are sufficient to rerender the
distribution icons. PNGs committed under `site/icons/` and
`src/native/bcm-manager/assets/packages/` are the final files consumed by the
site and app.
