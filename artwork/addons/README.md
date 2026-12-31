# Add-on icon artwork

These artwork inputs let `scripts/normalize-addon-icons.py` write matching
site and handset PNGs. The script applies Weather's rounded alpha silhouette
to the tiles it renders and copies the original BlackBerry ID icon directly.
BlackBerry World, Weather, Maps and Camera retain their original artwork.

`bbid.png` is the 96×96 `public/icons/ca_bbid.png` from the stock Settings
app in the BlackBerry 10.3.1.995 simulator. The original bytes match the
Settings package's asset digest.

`uds-register.png` and `vpn-profile-sync.png` retain the Patcher4 release
artwork. The Location symbol uses a forest teal tile with a lime pin and
compass pointer.

PNGs committed under `site/icons/` and
`src/native/bcm-manager/assets/packages/` are the final files consumed by the
site and app.
