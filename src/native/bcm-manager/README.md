# BC Manager — BlackCurrant Manager

Native BlackBerry 10 Cascades app that installs reviewed patches from the
community registry. New builds use `scripts/build-bcm-manager.ps1 -BuildNumber N`
and never overwrite older files.

Swipe down from the top bezel and open Settings to choose Device default, Light,
or Dark. The choice applies immediately and is saved across launches. With Device
default, Cascades chooses the native style for the handset (including dark on
OLED models). All pages use native theme colors and system text styles.

The BAR supplies a native launch splash at the six BB10 phone resolutions,
including landscape. Its editable source is `artwork/splash.svg`; regenerate
the PNGs with `scripts/render-bcm-splash.py` and PhotoCraft. BB10 removes its
launch image at the first app frame. `assets/StartupPage.qml` then presents the
same original mark and native app title while initialization runs independently.
The startup page lasts at least 750 ms and hands over to the package list by
1500 ms, even if the network is slow. It does not replay on refresh or resume.
The transparent startup mark is exported by the same script (`--mark-only`
refreshes only that asset).

`assets/ActiveFrame.qml` is a native SceneCover. It shows update availability,
work in progress or an attention state while minimized. It follows the app theme
and changes only with the existing model; no background polling is added.
The background permission allows an already-started operation to continue.
The phone BAR requires BB10 10.3.1 or newer and retains rotation. Vertical
pages constrain their width so long versions and notes wrap on small phones;
the installation log fills the remaining page height. Tablet support, including
PlayBook Tablet OS, is a [separate deferred port](../../../docs/BCM_BACKLOG.md).

See the [reference](../../../docs/BCM_MANAGER.md) for the structure, build and
handset checks.
