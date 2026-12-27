import bb.cascades 1.4

Page {
    actionBarVisibility: ChromeVisibility.Hidden
    Container {
        background: Color.create("#202020")
        layout: DockLayout {}
        Container {
            verticalAlignment: VerticalAlignment.Center
            horizontalAlignment: HorizontalAlignment.Fill
            leftPadding: ui.du(3)
            rightPadding: ui.du(3)
            ImageView {
                imageSource: "asset:///icons/launch-mark.png"
                preferredWidth: ui.du(20)
                preferredHeight: ui.du(20)
                scalingMethod: ScalingMethod.AspectFit
                horizontalAlignment: HorizontalAlignment.Center
            }
            Label {
                text: "BC Manager"
                multiline: true
                horizontalAlignment: HorizontalAlignment.Fill
                textStyle.base: SystemDefaults.TextStyles.TitleText
                textStyle.textAlign: TextAlign.Center
                textStyle.color: Color.create("#f4f4f4")
            }
            ActivityIndicator {
                running: true
                preferredWidth: ui.du(5)
                preferredHeight: ui.du(5)
                horizontalAlignment: HorizontalAlignment.Center
            }
        }
    }
}
