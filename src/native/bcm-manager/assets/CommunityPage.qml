import bb.cascades 1.4

Page {
    titleBar: TitleBar { title: "Community patches" }
    actions: [
        ActionItem {
            title: "Refresh registry"
            imageSource: "asset:///icons/refresh.png"
            ActionBar.placement: ActionBarPlacement.OnBar
            enabled: !manager.communityBusy
            onTriggered: manager.refreshCommunity()
        }
    ]
    Container {
        Label {
            text: manager.communityStatus
            multiline: true
            leftMargin: ui.du(2)
            rightMargin: ui.du(2)
        }
        ActivityIndicator { running: manager.communityBusy; visible: manager.communityBusy }
        ListView {
            layoutProperties: StackLayoutProperties { spaceQuota: 1 }
            dataModel: manager.communityModel
            listItemComponents: [
                ListItemComponent {
                    StandardListItem {
                        title: ListItemData.title
                        description: ListItemData.version + " · " + (ListItemData.state === "source-only" ? "Source available" : "Package published")
                        imageSource: ListItemData.icon || "asset:///packages/package.png"
                    }
                }
            ]
            onTriggered: {
                manager.selectCommunity(dataModel.data(indexPath).id);
                navigation.push(communityDetailDefinition.createObject());
            }
        }
        Label {
            text: "Registry entries are community discovery information. Only packages in the reviewed BC Manager catalog can be installed here."
            multiline: true
            textStyle.base: SystemDefaults.TextStyles.SmallText
            leftMargin: ui.du(2)
            rightMargin: ui.du(2)
        }
    }
}
