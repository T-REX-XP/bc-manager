import bb.cascades 1.4

Page {
    titleBar: TitleBar { title: "About" }
    ScrollView {
        scrollRole: ScrollRole.Main
        scrollViewProperties.scrollMode: ScrollMode.Vertical
        Container {
            horizontalAlignment: HorizontalAlignment.Fill
            leftPadding: ui.du(2)
            rightPadding: ui.du(2)
            topPadding: ui.du(2)
            bottomPadding: ui.du(2)
            Label { text: "BC Manager"; textStyle.base: SystemDefaults.TextStyles.TitleText }
            Label { text: "BlackCurrant Manager · " + manager.appVersion; multiline: true }
            Header { title: "Update analytics" }
            Label {
                text: "BC Manager sends app details and verified package versions to BlackCurrant. Your device PIN is included when device identification permission is allowed."
                textFormat: TextFormat.Plain
                multiline: true
            }
        }
    }
}
