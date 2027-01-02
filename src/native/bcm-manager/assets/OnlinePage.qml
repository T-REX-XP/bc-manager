import bb.cascades 1.4

Page {
    id: online
    signal patchSelected(string name)
    titleBar: TitleBar { title: "BC Manager" }
    Container {
        Label {
            visible: manager.packageCount > 0 &&
                (manager.communityBusy || manager.communityStatus.indexOf("Could not load") === 0 ||
                manager.communityStatus.indexOf("Invalid registry") === 0)
            text: manager.communityStatus
            textStyle.base: SystemDefaults.TextStyles.SmallText
            multiline: true
            leftMargin: ui.du(2)
            rightMargin: ui.du(2)
        }
        Container {
            visible: manager.packageCount > 0 && (manager.busy || manager.error.length > 0)
            leftPadding: ui.du(2)
            rightPadding: ui.du(2)
            topPadding: ui.du(1)
            bottomPadding: ui.du(1)
            Label { text: manager.error || manager.status; textStyle.base: SystemDefaults.TextStyles.SmallText; multiline: true }
            ProgressIndicator { value: manager.progress; visible: manager.busy; horizontalAlignment: HorizontalAlignment.Fill }
        }
        Container {
            layout: DockLayout {}
            layoutProperties: StackLayoutProperties { spaceQuota: 1 }
            ListView {
                visible: manager.packageCount > 0
                scrollRole: ScrollRole.Main
                dataModel: manager.packageModel
                function itemType(data, indexPath) { return data.type || "patch"; }
                listItemComponents: [
                    ListItemComponent {
                        type: "section"
                        Header { title: ListItemData.title; subtitle: ListItemData.count }
                    },
                    ListItemComponent {
                        type: "patch"
                        StandardListItem {
                            title: ListItemData.title
                            imageSource: ListItemData.icon || "asset:///packages/package.png"
                            description: ListItemData.versionText || ""
                            status: ListItemData.note || ""
                        }
                    }
                ]
                onTriggered: {
                    var entry = dataModel.data(indexPath);
                    if (entry.type !== "section") online.patchSelected(entry.name);
                }
            }
            Container {
                visible: manager.packageCount === 0
                horizontalAlignment: HorizontalAlignment.Center
                verticalAlignment: VerticalAlignment.Center
                leftPadding: ui.du(3)
                rightPadding: ui.du(3)
                ActivityIndicator { running: manager.communityBusy; visible: running; horizontalAlignment: HorizontalAlignment.Center }
                Label { text: manager.communityBusy ? "Loading patches…" : "Patches unavailable"; horizontalAlignment: HorizontalAlignment.Center }
                Label {
                    visible: !manager.communityBusy && manager.communityStatus.length > 0
                    text: manager.communityStatus
                    multiline: true
                    horizontalAlignment: HorizontalAlignment.Fill
                    textStyle.base: SystemDefaults.TextStyles.SmallText
                    textStyle.textAlign: TextAlign.Center
                }
                Button {
                    text: "Retry"
                    visible: !manager.communityBusy
                    horizontalAlignment: HorizontalAlignment.Center
                    onClicked: manager.refreshCommunity()
                }
            }
        }
    }
}
