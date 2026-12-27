import bb.cascades 1.4

Page {
    titleBar: TitleBar { title: qsTr("Private Neo-bridge") }
    Container {
        leftPadding: ui.du(3)
        rightPadding: ui.du(3)
        topPadding: ui.du(3)
        Label {
            multiline: true
            text: qsTr("Open the private BAR and its separate unlock file in BC Manager.")
        }
    }
}
