# BC Manager — BlackCurrant Manager

<!-- impeccable:product-schema 1 -->

## Platform

Native BlackBerry 10 Cascades (QNX, Qt 4.8, C++98 and QML) with Go HTTPS transport.
The phone BAR requires BB10 10.3.1 or newer. Square, tall and landscape phone
windows share flexible native layouts. Tablets, including PlayBook Tablet OS,
are deferred in [the backlog](../../../docs/BCM_BACKLOG.md).

## Users and purpose

Owners of rooted BB10 phones install periodic patcher4 package releases on the
phone without a computer. Maintainers publish patch ZIPs as GitHub release assets
and list them in the community registry.

## Confirmed workflow

The app is named BC Manager, expanded as BlackCurrant Manager. The registry URL is
fixed; there is no URL configuration screen. The list shows each patch's installed
and latest version. Users can install, update, repair or uninstall one patch;
required patches are installed first. Support
native Light and Dark themes with a persisted choice and a Device default option
under the application menu's Settings. Theme selection applies immediately.
Preserve the original BC Manager berry mark. The native launch image and a brief
Cascades startup page use that mark; a theme-aware active frame shows verified update
availability or an existing operation while minimized, without periodic checks.

## Constraints

Use native Cascades controls and the existing AutoRoot v4 installer. Preserve
accounts, per-device identities, OEM files and boot hooks. Keep release-signing
keys on the publisher's computer. Prepared private bridge bundles are not public
update downloads. Existing package versions are inferred only from verified
content or verified prior installation records; otherwise show Version unknown.
Installation completion is distinct from service/UI/reboot proof.
