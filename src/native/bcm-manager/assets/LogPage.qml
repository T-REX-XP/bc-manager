import bb.cascades 1.4

Page {
    titleBar: TitleBar { title: "Activities" }
    actions: [
        ActionItem {
            title: "Undo interrupted change"
            imageSource: "asset:///icons/refresh.png"
            enabled: manager.restoreRecovery && !manager.busy
            ActionBar.placement: ActionBarPlacement.InOverflow
            onTriggered: manager.recoverCommunityRestore()
        }
    ]
    Container {
        leftPadding: ui.du(2)
        rightPadding: ui.du(2)
        topPadding: ui.du(2)
        bottomPadding: ui.du(2)
        Label {
            visible: manager.busy || manager.error.length > 0
            text: manager.error || manager.status
            multiline: true
            textFormat: TextFormat.Plain
            horizontalAlignment: HorizontalAlignment.Fill
        }
        ProgressIndicator { value: manager.progress; visible: manager.busy; horizontalAlignment: HorizontalAlignment.Fill }
        Header { title: "Installation log" }
        TextArea {
            layoutProperties: StackLayoutProperties { spaceQuota: 1 }
            text: manager.log.length ? manager.log : manager.error.length ? manager.error : "No installation activity."
            editable: false
            textFormat: TextFormat.Plain
            textStyle.base: SystemDefaults.TextStyles.BodyText
            horizontalAlignment: HorizontalAlignment.Fill
            verticalAlignment: VerticalAlignment.Fill
        }
    }
}
