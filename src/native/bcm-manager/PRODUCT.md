# BC Manager — BlackCurrant Manager

<!-- impeccable:product-schema 1 -->

## Platform

Native BlackBerry 10 Cascades (QNX, Qt 4.8, C++98 and QML) with Go HTTPS transport.
The phone BAR requires BB10 10.3.1 or newer. Square, tall and landscape phone
windows share flexible native layouts. Tablets, including PlayBook Tablet OS,
are deferred in [the backlog](../../../docs/BCM_BACKLOG.md).

## Users and purpose

Owners of rooted BB10 phones install periodic patcher4 package releases on the
phone without a computer. The publisher prepares packages with independent
versions, signs their catalog, and publishes them to the Compose backend.

## Confirmed workflow

The app is named BC Manager, expanded as BlackCurrant Manager. The service URL is fixed:
https://bcm.blackcurrant.cloud/api/v1/catalog. There is no URL configuration screen.
The native list shows each package's installed and available versions, status and
Install/Update action. Every package has an icon. Users can update one package or all eligible packages;
signed dependencies are included in their original installation order. Support
native Light and Dark themes with a persisted choice and a Device default option
under the application menu's Settings. Theme selection applies immediately.
Preserve the original BC Manager berry mark. The native launch image and a brief
Cascades startup page use that mark; a theme-aware active frame shows verified update
availability or an existing operation while minimized, without periodic checks.

The backend runs through Docker Compose and exposes the signed catalog, public
package metadata, immutable downloads and signature-authorized publication.

## Constraints

Use native Cascades controls and the existing AutoRoot v4 installer. Preserve
accounts, per-device identities, OEM files and boot hooks. Keep release-signing
keys on the publisher's computer. Prepared private bridge bundles are not public
update downloads. Existing package versions are inferred only from verified
content or verified prior installation records; otherwise show Version unknown.
Installation completion is distinct from service/UI/reboot proof.

## Evidence

The package contract is ../../../docs/PACKAGE_LAYOUT.md. Existing host
verification is ../../../scripts/package-verify.sh. Build 1.1.0.10 has native
720×720 list captures in both themes and a saved Dark relaunch check. Those
captures do not validate build 1.1.0.15's startup page, active frame or phone layout
changes; fresh handset captures and acceptance on other phone classes remain due.
