# UI references and assets

The native layout follows BlackBerry's official Cascades Samples (`messages`
and `cascadescookbookqml`) and the installed BBM, SMS and App World QML. Those
OEM layouts are design references; their source is not redistributed in BCM.

`assets/icons/refresh.png` comes from BlackBerry Limited's Apache-2.0
`Cascades-Samples/bluetoothgatt/assets/images/ic_refresh.png`.
`assets/icons/info.png` comes from the same repository's
`weatherguesser/assets/images/menuicons/icon_info.png`. Origin and license are
embedded in the PNG metadata; the Apache license is included beside the assets.

The install action uses the handset's existing
`file:///usr/share/icons/bb_action_install.png`. The BCM launcher artwork is
original vector geometry in `assets/icons/bcm.svg`, exported to `bcm.png`.

The native splash artwork is original BC Manager vector geometry in
`artwork/splash.svg`, exported with PhotoCraft by `scripts/render-bcm-splash.py`.
It reuses the original BC Manager berry mark from the launcher artwork.
The transparent `assets/icons/launch-mark.png` uses the same original geometry,
exported by that script for the native Cascades startup page.
BBM's original BAR splash declaration was inspected as a platform reference;
its splash images and BlackBerry wordmark are not distributed in BC Manager.
