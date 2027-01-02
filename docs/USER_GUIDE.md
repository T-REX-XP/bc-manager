# BC Manager user guide

BC Manager installs, updates, repairs and removes patches on a rooted
BlackBerry 10 phone.

## Before you start

- A phone running BB10 10.3.1 or newer with AutoRoot v4. Without it you can
  browse the list, but patches cannot be installed.
- Most patches are made for firmware 10.3.3. Each details page lists the
  firmware and devices it supports.
- BlackBerry World, Location services, Maps, VPN Profile Sync and Weather also
  need a prepared Neo Bridge on the phone. It is private to each phone and is
  not available from this repository.

Patches change system files. Back up anything important first.

## Install BC Manager

1. Get the app from [BlackCurrant App World](https://appworld.blackcurrant.cloud/apps/bc-manager-8d6f2ab9),
   or install the BAR from the [releases page](https://github.com/T-REX-XP/bc-manager/releases).
2. Open BC Manager and wait for the list to load. On the first refresh it sets
   up its root helper. If that fails, the app says what is missing.

## The patch list

![Patch list with updates available](images/list-updates.png)

Each row shows the version on your phone and the latest version available.

| Group | Meaning |
| --- | --- |
| Needs attention | A patch is damaged, or a change did not finish |
| Updates available | A newer version can be installed |
| Installed | The patch is installed and up to date |
| Available | The patch is not installed |
| Checking this phone | The installed version is not known yet |

"Version not recorded" means the patch is installed, but its files do not match
any published version.

## Install or update a patch

![Patch details](images/details.png) ![Review before installing](images/review.png)

1. Tap a patch to open its details.
2. Tap **Review install** or **Update**. The same actions are in the **⋮** menu.
3. Check the plan, then tap **Install**.
4. Keep BC Manager open until it reports the result. Weather and Maps reinstall
   their original app and take longer.

An update puts the original files back, installs the new version and checks the
result. If anything fails, BC Manager restores the version you had.

## Check and repair

![Nothing was changed](images/check-and-repair.png)

For a patch that is up to date, the action is **Check and repair**. You can run
it as often as you like. If every file is intact, nothing is changed. If a file
is damaged, BC Manager restores the original and applies the patch again.

## Uninstall

![Weather uninstalled](images/uninstalled.png)

Tap **Uninstall**, review the files that will be restored, then tap
**Restore**. BC Manager checks the original files afterwards and keeps a copy of
the removed patch on the phone.

Removing a patch also removes what it fixed. Removing BlackBerry ID, for
example, can stop sign-in from working.

## If something goes wrong

- **A change was interrupted.** Open **Activities** and choose **Undo
  interrupted change**.
- **An install seems stuck.** Weather and Maps wait for the phone's own app
  installer. Keep the app open for a few minutes.
- **You need the details.** **Activities** shows the installation log. Remove
  personal information before sharing it.

Do not reinstall a mapped patch over itself with another tool. Only BC Manager
restores the original files first.

Report problems in [GitHub issues](https://github.com/T-REX-XP/bc-manager/issues)
with the phone model, firmware version, BC Manager version and patch name.
