import bb.cascades 1.4

Page {
    titleBar: TitleBar { title: manager.selectedPackage.title || "Package" }
    actionBarVisibility: ChromeVisibility.Visible
    actions: [
        ActionItem {
            title: manager.selectedPackage.state === "absent" ? "Install" : "Update"
            imageSource: "file:///usr/share/icons/bb_action_install.png"
            ActionBar.placement: ActionBarPlacement.Signature
            enabled: manager.selectedPackage.canInstall === true && !manager.busy
            onTriggered: manager.installPackage(manager.selectedPackage.name)
        }
    ]
    ScrollView {
        scrollRole: ScrollRole.Main
        scrollViewProperties.scrollMode: ScrollMode.Vertical
        Container {
            horizontalAlignment: HorizontalAlignment.Fill
            Header { title: "Version" }
            Container {
                leftPadding: ui.du(2)
                rightPadding: ui.du(2)
                topPadding: ui.du(2)
                bottomPadding: ui.du(2)
                layout: StackLayout { orientation: LayoutOrientation.LeftToRight }
                ImageView {
                    imageSource: manager.selectedPackage.icon || "asset:///packages/package.png"
                    preferredWidth: ui.du(8)
                    preferredHeight: ui.du(8)
                    scalingMethod: ScalingMethod.AspectFit
                    verticalAlignment: VerticalAlignment.Center
                }
                Container {
                    layoutProperties: StackLayoutProperties { spaceQuota: 1 }
                    Label { text: "Installed"; textStyle.base: SystemDefaults.TextStyles.SmallText }
                    Label { text: manager.selectedPackage.installedVersion || "Checking…"; multiline: true; horizontalAlignment: HorizontalAlignment.Fill }
                }
                Container {
                    layoutProperties: StackLayoutProperties { spaceQuota: 1 }
                    Label { text: "Available"; textStyle.base: SystemDefaults.TextStyles.SmallText }
                    Label { text: manager.selectedPackage.version || ""; multiline: true; horizontalAlignment: HorizontalAlignment.Fill }
                }
            }
            Header { title: "Package" }
            Container {
                leftPadding: ui.du(2)
                rightPadding: ui.du(2)
                topPadding: ui.du(1)
                bottomPadding: ui.du(2)
                Label { text: manager.selectedPackage.status || ""; multiline: true }
                Label {
                    text: "Author: " + (manager.selectedPackage.author || "Not specified")
                    textFormat: TextFormat.Plain
                    textStyle.base: SystemDefaults.TextStyles.SmallText
                    multiline: true
                    horizontalAlignment: HorizontalAlignment.Fill
                }
                Label { text: "Download: " + (manager.selectedPackage.download || ""); textStyle.base: SystemDefaults.TextStyles.SmallText; multiline: true }
            }
            Header { title: "Required packages" }
            Container {
                leftPadding: ui.du(2)
                rightPadding: ui.du(2)
                topPadding: ui.du(1)
                bottomPadding: ui.du(2)
                Label {
                    text: manager.selectedPackage.dependencies || "None"
                    textFormat: TextFormat.Plain
                    multiline: true
                    horizontalAlignment: HorizontalAlignment.Fill
                }
                Label {
                    visible: manager.selectedPackage.installsDependencies === true
                    text: "Required packages are installed first."
                    textStyle.base: SystemDefaults.TextStyles.SmallText
                    multiline: true
                    horizontalAlignment: HorizontalAlignment.Fill
                }
            }
            Header { title: "Release notes" }
            Container {
                leftPadding: ui.du(2)
                rightPadding: ui.du(2)
                topPadding: ui.du(1)
                bottomPadding: ui.du(2)
                Label { text: manager.notes; multiline: true; textFormat: TextFormat.Plain }
            }
            Container {
                visible: manager.busy
                leftPadding: ui.du(2)
                rightPadding: ui.du(2)
                bottomPadding: ui.du(2)
                Label { text: manager.status; multiline: true; textStyle.base: SystemDefaults.TextStyles.SmallText }
                ProgressIndicator { fromValue: 0; toValue: 1; value: manager.progress; horizontalAlignment: HorizontalAlignment.Fill }
            }
        }
    }
}
