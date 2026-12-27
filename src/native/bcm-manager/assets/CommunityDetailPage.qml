import bb.cascades 1.4

Page {
    titleBar: TitleBar { title: "Patch details" }
    actionBarVisibility: ChromeVisibility.Visible
    actions: [
        ActionItem {
            title: manager.selectedCommunity.installed === true ? "Uninstall" : "Install"
            imageSource: manager.selectedCommunity.installed === true ? "asset:///icons/uninstall.png" : "asset:///icons/install-patch.png"
            ActionBar.placement: ActionBarPlacement.Signature
            enabled: (manager.selectedCommunity.state === "installable" || manager.selectedCommunity.installed === true) && !manager.busy
            onTriggered: {
                if (manager.selectedCommunity.installed === true) manager.uninstallCommunity(manager.selectedCommunity.packageId)
                else manager.installCommunity(manager.selectedCommunity.id)
            }
        },
        ActionItem { title: "Source"; imageSource: "asset:///icons/source.png"; ActionBar.placement: ActionBarPlacement.OnBar; enabled: !!manager.selectedCommunity.source; onTriggered: Qt.openUrlExternally(manager.selectedCommunity.source) },
        ActionItem { title: "Support"; imageSource: "asset:///icons/support.png"; ActionBar.placement: ActionBarPlacement.OnBar; enabled: !!manager.selectedCommunity.support; onTriggered: Qt.openUrlExternally(manager.selectedCommunity.support) }
    ]
    ScrollView {
        scrollRole: ScrollRole.Main
        scrollViewProperties.scrollMode: ScrollMode.Vertical
        Container {
            horizontalAlignment: HorizontalAlignment.Fill
            Container {
                leftPadding: ui.du(2)
                rightPadding: ui.du(2)
                topPadding: ui.du(2)
                bottomPadding: ui.du(2)
                layout: StackLayout { orientation: LayoutOrientation.LeftToRight }
                ImageView {
                    imageSource: manager.selectedCommunity.icon || "asset:///packages/package.png"
                    preferredWidth: ui.du(9)
                    preferredHeight: ui.du(9)
                    scalingMethod: ScalingMethod.AspectFit
                }
                Container {
                    layoutProperties: StackLayoutProperties { spaceQuota: 1 }
                    leftMargin: ui.du(2)
                    Label { text: manager.selectedCommunity.title; multiline: true; textStyle.base: SystemDefaults.TextStyles.TitleText; horizontalAlignment: HorizontalAlignment.Fill }
                    Label { text: manager.selectedCommunity.installed === true ? "Installed " + manager.selectedCommunity.installedVersion : "Available " + manager.selectedCommunity.version; textStyle.base: SystemDefaults.TextStyles.BodyText }
                }
            }
            Container {
                leftPadding: ui.du(2)
                rightPadding: ui.du(2)
                bottomPadding: ui.du(2)
                Label { text: manager.selectedCommunity.summary; multiline: true; textFormat: TextFormat.Plain; textStyle.base: SystemDefaults.TextStyles.BodyText; horizontalAlignment: HorizontalAlignment.Fill }
            }
            Container {
                visible: manager.busy || manager.error.length > 0 || manager.status.indexOf("Add-on installed") === 0 || manager.status.indexOf("Add-on removed") === 0
                leftPadding: ui.du(2)
                rightPadding: ui.du(2)
                bottomPadding: ui.du(2)
                ActivityIndicator { running: manager.busy; visible: manager.busy }
                Label { text: manager.error.length ? manager.error : manager.status; multiline: true; textStyle.base: SystemDefaults.TextStyles.BodyText; textFormat: TextFormat.Plain; horizontalAlignment: HorizontalAlignment.Fill }
                ProgressIndicator { visible: manager.busy; fromValue: 0; toValue: 1; value: manager.progress; horizontalAlignment: HorizontalAlignment.Fill }
            }
            Header { title: "Compatibility" }
            Container {
                leftPadding: ui.du(2)
                rightPadding: ui.du(2)
                topPadding: ui.du(1)
                bottomPadding: ui.du(2)
                Label { text: "Firmware: " + manager.selectedCommunity.firmware; multiline: true; textStyle.base: SystemDefaults.TextStyles.BodyText; horizontalAlignment: HorizontalAlignment.Fill }
                Label { text: "Devices: " + manager.selectedCommunity.devices; multiline: true; textStyle.base: SystemDefaults.TextStyles.BodyText; horizontalAlignment: HorizontalAlignment.Fill }
                Label { text: "Requires: " + manager.selectedCommunity.requires; multiline: true; textStyle.base: SystemDefaults.TextStyles.BodyText; horizontalAlignment: HorizontalAlignment.Fill }
            }
            Header { title: "Publisher" }
            Container {
                leftPadding: ui.du(2)
                rightPadding: ui.du(2)
                topPadding: ui.du(1)
                bottomPadding: ui.du(2)
                Label { text: manager.selectedCommunity.author + " · maintained by " + manager.selectedCommunity.maintainer; multiline: true; textStyle.base: SystemDefaults.TextStyles.BodyText; horizontalAlignment: HorizontalAlignment.Fill }
                Label { text: "License: " + manager.selectedCommunity.license; multiline: true; textStyle.base: SystemDefaults.TextStyles.BodyText; horizontalAlignment: HorizontalAlignment.Fill }
            }
            Header { title: "What it changes" }
            Container {
                leftPadding: ui.du(2)
                rightPadding: ui.du(2)
                topPadding: ui.du(1)
                bottomPadding: ui.du(2)
                Label { text: manager.selectedCommunity.risk; multiline: true; textFormat: TextFormat.Plain; textStyle.base: SystemDefaults.TextStyles.BodyText; horizontalAlignment: HorizontalAlignment.Fill }
            }
        }
    }
}
