# BC Manager interface

The user requested a native BB10 Cascades utility with individual package
versions and install/update actions. This pins the platform's established visual
language. Use native Cascades controls, system typography, a theme-aware readable
surface, standard action-bar placement, and density-independent `ui.du` spacing.

The screen is an Operate surface. A native ListView groups patches by state and
shows each patch's name, installed version and latest version. A short note
appears only when something needs attention. A row tap opens a native
navigation-stack Page with the versions, summary, requirements and compatibility,
and one main action: Install, Update, Repair or Check and repair. Refresh is in the
application menu and the installation log is on the Activities tab.

The main list uses StandardListItem density. Detail pages use 2du edges and
native Headers. Use native disabled, focus, pressed and progress
states. Error text includes a recovery action and accompanies the status; color
alone never communicates failure. Long text wraps and the page scrolls on square
and tall devices. Installation runs off the GUI event loop.

## Themes

The top-bezel application menu exposes the native Settings action. Settings has
one Theme DropDown: Device default, Light, Dark. The default follows Cascades'
initial handset choice; there is no forced CASCADES_THEME environment variable.
An explicit choice uses ThemeSupport::setVisualStyle immediately and is stored
in the app sandbox's bcm-settings.ini, then applied before controls are created
on the next launch. Returning to Device default restores the captured platform
choice. Only a changed visual style invokes the native theme switch.

Keep backgrounds, labels, list rows, headers, menus, progress and disabled states
on native colors. Package artwork retains its own colors; action icons use the
native action presentation. Do not hardcode white/black surfaces or text colors.

## Launch and active frame

The native BAR splash uses the established berry mark and a centered BC Manager
wordmark on #202020 with #f4f4f4 text. It has exact square, tall and landscape
exports for the six BB10 phone resolutions. Keep its artwork proportional and
its center stable across aspect ratios. The system displays it until the first
application frame. A native startup Page continues the same identity with a
20du proportional mark, centered native app title and activity indicator. Its
750 ms minimum makes the requested branding visible; its 1500 ms maximum keeps
the list accessible on slow or failed connections. Initialization runs in
parallel. Refresh and resume do not replay the startup page. This neutral launch
palette is the exception to the native page theme colors.

The native SceneCover inherits the current app theme. Center an 8du app mark,
a body-text status and small secondary text with 2du side padding. Show pending
updates, an existing operation/progress, an unchecked state or a setup/attention
state. Show the last verified inventory; minimizing does not fetch a new catalog.
The OS supplies the app caption; do not duplicate a large heading or add cover
controls. Bind
the cover to the same verified inventory as the package list and refresh on
thumbnail transitions. No polling or cover animation is needed.

Vertical ScrollViews constrain content width so text wraps on small phones.
Version columns share available space and long strings wrap. The installation
log takes the remaining page height. Rotation remains enabled; do not select
layout by device model or fake tablet compatibility.

The phone BAR requires BB10 10.3.1 or newer. Tablet and PlayBook work remains a
separate deferred port in [the backlog](../../../docs/BCM_BACKLOG.md).

## Verification

Check each release on a phone in both themes. Results on one model do not
establish acceptance on the others.
