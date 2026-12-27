import bb.cascades 1.4

Page {
    titleBar: TitleBar { title: "Settings" }
    ScrollView {
        scrollRole: ScrollRole.Main
        scrollViewProperties.scrollMode: ScrollMode.Vertical
        Container {
            horizontalAlignment: HorizontalAlignment.Fill
            leftPadding: ui.du(2)
            rightPadding: ui.du(2)
            topPadding: ui.du(2)
            bottomPadding: ui.du(2)
            DropDown {
                title: "Theme"
                property bool ready: false
                Option { text: "Device default"; value: "system" }
                Option { text: "Light"; value: "light" }
                Option { text: "Dark"; value: "dark" }
                onCreationCompleted: {
                    selectedIndex = manager.themePreference === "light" ? 1 : manager.themePreference === "dark" ? 2 : 0;
                    ready = true;
                }
                onSelectedValueChanged: {
                    if (ready && selectedValue && selectedValue !== manager.themePreference)
                        manager.setThemePreference(selectedValue);
                }
            }
        }
    }
}
