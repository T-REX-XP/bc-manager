import bb.cascades 1.4

ListView {
    id: list
    property variant entries: []
    scrollRole: ScrollRole.Main
    dataModel: rows
    function itemType(data, indexPath) { return data.type || "row"; }
    function populate() {
        rows.clear();
        if (entries.length > 0) rows.append(entries);
    }
    onEntriesChanged: populate()
    onCreationCompleted: populate()
    attachedObjects: [ ArrayDataModel { id: rows } ]
    listItemComponents: [
        ListItemComponent {
            type: "section"
            Header { title: ListItemData.title }
        },
        ListItemComponent {
            type: "text"
            Container {
                leftPadding: ui.du(2)
                rightPadding: ui.du(2)
                topPadding: ui.du(1)
                bottomPadding: ui.du(1)
                Label {
                    text: ListItemData.text
                    multiline: true
                    textFormat: TextFormat.Plain
                    horizontalAlignment: HorizontalAlignment.Fill
                }
            }
        },
        ListItemComponent {
            type: "row"
            Container {
                StandardListItem {
                    title: ListItemData.title
                    description: ListItemData.description || ""
                    status: ListItemData.status || ""
                    imageSource: ListItemData.image || ""
                }
                Container {
                    visible: !!ListItemData.detail
                    leftPadding: ui.du(2)
                    rightPadding: ui.du(2)
                    bottomPadding: ui.du(1)
                    Label {
                        text: ListItemData.detail || ""
                        multiline: true
                        textFormat: TextFormat.Plain
                        textStyle.base: SystemDefaults.TextStyles.SmallText
                        horizontalAlignment: HorizontalAlignment.Fill
                    }
                }
            }
        }
    ]
}
