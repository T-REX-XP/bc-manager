import bb.cascades 1.4

SceneCover {
    content: Container {
        background: ui.palette.background
        layout: DockLayout {}
        Container {
            horizontalAlignment: HorizontalAlignment.Fill
            verticalAlignment: VerticalAlignment.Center
            leftPadding: ui.du(2)
            rightPadding: ui.du(2)
            topPadding: ui.du(1)
            bottomPadding: ui.du(1)
            ImageView {
                imageSource: "asset:///icons/bcm.png"
                preferredWidth: ui.du(8)
                preferredHeight: ui.du(8)
                scalingMethod: ScalingMethod.AspectFit
                horizontalAlignment: HorizontalAlignment.Center
            }
            Label {
                text: manager.busy ? manager.status : manager.coverTitle
                multiline: true
                horizontalAlignment: HorizontalAlignment.Fill
                textStyle.base: SystemDefaults.TextStyles.BodyText
                textStyle.textAlign: TextAlign.Center
            }
            Label {
                text: manager.coverDetail
                visible: text.length > 0
                horizontalAlignment: HorizontalAlignment.Fill
                textStyle.base: SystemDefaults.TextStyles.SmallText
                textStyle.textAlign: TextAlign.Center
            }
            ProgressIndicator {
                visible: manager.busy && manager.progress > 0
                fromValue: 0
                toValue: 1
                value: manager.progress
                horizontalAlignment: HorizontalAlignment.Fill
            }
        }
    }
}
