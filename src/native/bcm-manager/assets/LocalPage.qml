import bb.cascades 1.4

Page {
    id: local
    signal chooseBar()
    signal chooseZip()
    titleBar: TitleBar { title: "Local installer" }
    Container {
        Header { title: "Choose a format" }
        ListView {
            enabled: !manager.busy
            dataModel: files
            listItemComponents: [
                ListItemComponent {
                    StandardListItem {
                        title: ListItemData.title
                        description: ListItemData.description
                        imageSource: "asset:///packages/package.png"
                    }
                }
            ]
            onTriggered: {
                if (files.data(indexPath).bar) local.chooseBar();
                else local.chooseZip();
            }
        }
    }
    attachedObjects: [ ArrayDataModel { id: files } ]
    onCreationCompleted: {
        files.append([
            { title: "Install application BAR", description: "Select an application package", bar: true },
            { title: "Install patch ZIP", description: "Select a local AutoRoot package", bar: false }
        ]);
    }
}
