import bb.cascades 1.4

Page {
    titleBar: TitleBar { title: manager.selectedCommunity.title || "Community add-on" }
    actions: [
        ActionItem {
            title: "Install add-on"
            imageSource: "file:///usr/share/icons/bb_action_install.png"
            ActionBar.placement: ActionBarPlacement.OnBar
            enabled: manager.selectedCommunity.state === "installable" && !manager.busy
            onTriggered: manager.installCommunity(manager.selectedCommunity.id)
        },
        ActionItem {
            title: "Open source"
            onTriggered: Qt.openUrlExternally(manager.selectedCommunity.source)
        },
        ActionItem {
            title: "Support"
            onTriggered: Qt.openUrlExternally(manager.selectedCommunity.support)
        }
    ]
    ScrollView {
        scrollViewProperties.scrollMode: ScrollMode.Vertical
        Container {
            leftPadding: ui.du(2)
            rightPadding: ui.du(2)
            topPadding: ui.du(2)
            bottomPadding: ui.du(2)
            Label { text: manager.selectedCommunity.summary; multiline: true; textFormat: TextFormat.Plain }
            Header { title: "Availability" }
            Label {
                text: manager.selectedCommunity.state === "source-only" ? "Source available" : "Published ZIP · checksum verified before installation"
                multiline: true
            }
            Header { title: "Compatibility" }
            Label { text: "Version: " + manager.selectedCommunity.version + "\nPackage ID: " + manager.selectedCommunity.packageId + "\nPlatform: " + manager.selectedCommunity.platform + "\nFirmware: " + manager.selectedCommunity.firmware + "\nDevices: " + manager.selectedCommunity.devices + "\nRequires: " + manager.selectedCommunity.requires; multiline: true; textFormat: TextFormat.Plain }
            Header { title: "Project" }
            Label { text: "Author: " + manager.selectedCommunity.author + "\nMaintainer: " + manager.selectedCommunity.maintainer + "\nLicense: " + manager.selectedCommunity.license; multiline: true; textFormat: TextFormat.Plain }
            Header { title: "Risk" }
            Label { text: manager.selectedCommunity.risk; multiline: true; textFormat: TextFormat.Plain }
        }
    }
}
