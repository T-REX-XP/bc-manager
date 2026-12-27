import bb.cascades 1.4

Page {
    titleBar: TitleBar { title: "Release notes" }
    ScrollView {
        scrollRole: ScrollRole.Main
        scrollViewProperties.scrollMode: ScrollMode.Vertical
        Container {
            horizontalAlignment: HorizontalAlignment.Fill
            Header { title: manager.version.length ? manager.version : "Latest release" }
            Container {
                leftPadding: ui.du(2)
                rightPadding: ui.du(2)
                topPadding: ui.du(2)
                bottomPadding: ui.du(2)
                Label { text: manager.notes.length ? manager.notes : "No release notes."; multiline: true; textFormat: TextFormat.Plain }
            }
        }
    }
}
