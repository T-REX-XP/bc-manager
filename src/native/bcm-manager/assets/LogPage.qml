import bb.cascades 1.4

Page {
    titleBar: TitleBar { title: "Installation log" }
    Container {
        leftPadding: ui.du(2)
        rightPadding: ui.du(2)
        topPadding: ui.du(2)
        bottomPadding: ui.du(2)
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
