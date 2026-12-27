import QtQuick 1.0
import bb.cascades 1.4
import bb.system 1.2
import bb.cascades.pickers 1.0

NavigationPane {
    id: navigation
    property string lastError: ""
    onPopTransitionEnded: page.destroy()
    Menu.definition: MenuDefinition {
        settingsAction: SettingsActionItem { onTriggered: navigation.push(settingsDefinition.createObject()) }
        actions: [
            ActionItem { title: "About"; imageSource: "asset:///icons/info.png"; onTriggered: navigation.push(aboutDefinition.createObject()) }
        ]
    }

    Page {
        titleBar: TitleBar { title: "BC Manager" }
        actionBarVisibility: ChromeVisibility.Visible
        actions: [
            ActionItem {
                title: "Refresh"
                imageSource: "asset:///icons/refresh.png"
                ActionBar.placement: ActionBarPlacement.OnBar
                enabled: !manager.busy
                onTriggered: manager.check()
            },
            ActionItem {
                title: "Review updates"
                imageSource: "file:///usr/share/icons/bb_action_install.png"
                enabled: manager.canInstall
                onTriggered: manager.install()
            },
            ActionItem {
                title: "Cancel download"
                imageSource: "asset:///icons/cancel.png"
                enabled: manager.canCancel
                onTriggered: manager.cancelDownload()
            },
            ActionItem {
                title: "Release notes"
                imageSource: "asset:///icons/info.png"
                onTriggered: navigation.push(releaseDefinition.createObject())
            },
            ActionItem {
                title: "Community patches"
                imageSource: "asset:///icons/info.png"
                onTriggered: {
                    navigation.push(communityDefinition.createObject());
                    manager.refreshCommunity();
                }
            },
            ActionItem {
                title: "Install application BAR"
                imageSource: "file:///usr/share/icons/bb_action_install.png"
                enabled: !manager.busy
                onTriggered: applicationPicker.open()
            },
            ActionItem {
                title: "Install or update private Neo-bridge"
                enabled: !manager.busy
                onTriggered: bridgeBarPicker.open()
            },
            ActionItem {
                title: "Installation log"
                imageSource: "file:///usr/share/icons/bb_action_file.png"
                onTriggered: navigation.push(logDefinition.createObject())
            },
            ActionItem {
                title: "Finish interrupted update"
                imageSource: "asset:///icons/refresh.png"
                enabled: manager.canRecover
                onTriggered: manager.recoverUpdate()
            }
        ]
        Container {
            Label {
                visible: manager.communityBusy || manager.communityStatus.indexOf("Could not load") === 0 || manager.communityStatus.indexOf("Invalid registry") === 0
                text: manager.communityStatus
                textStyle.base: SystemDefaults.TextStyles.SmallText
                multiline: true
                leftMargin: ui.du(2)
                rightMargin: ui.du(2)
            }
            Container {
                visible: manager.packageCount > 0 && (manager.busy || manager.error.length > 0 || manager.status.indexOf("Neo-bridge ") === 0)
                leftPadding: ui.du(2)
                rightPadding: ui.du(2)
                topPadding: ui.du(1)
                bottomPadding: ui.du(1)
                Label { text: manager.error.length ? manager.error : manager.status; textStyle.base: SystemDefaults.TextStyles.SmallText; multiline: true }
                ProgressIndicator { fromValue: 0; toValue: 1; value: manager.progress; visible: manager.busy; horizontalAlignment: HorizontalAlignment.Fill }
            }
            Container {
                layout: DockLayout {}
                layoutProperties: StackLayoutProperties { spaceQuota: 1 }
                ListView {
                    id: packageList
                    scrollRole: ScrollRole.Main
                    property bool updaterBusy: manager.busy
                    dataModel: manager.packageModel
                    function installNamedPackage(name) { manager.installPackage(name); }
                    listItemComponents: [
                        ListItemComponent {
                            StandardListItem {
                                id: packageRow
                                title: ListItemData.title
                                imageSource: ListItemData.icon || "asset:///packages/package.png"
                                description: {
                                    if (ListItemData.community) return ListItemData.version + " · Community source";
                                    if (!ListItemData.state) return "Checking…";
                                    if (ListItemData.state === "unavailable") return ListItemData.installedVersion;
                                    if (ListItemData.state === "installed") return ListItemData.version;
                                    if (ListItemData.state === "absent") return "Available " + ListItemData.version;
                                    var installed = ListItemData.installedVersion === "Version unknown" ? "Unknown" : ListItemData.installedVersion;
                                    return installed + " → " + ListItemData.version;
                                }
                                status: {
                                    if (ListItemData.community) return "View source";
                                    if (ListItemData.state === "installed") return "Installed";
                                    if (ListItemData.blockedAddon) return "Setup required";
                                    if (ListItemData.canInstall) return ListItemData.state === "absent" ? "Install" : "Update";
                                    return "";
                                }
                                contextActions: [
                                    ActionSet {
                                        title: ListItemData.title
                                        ActionItem {
                                            title: ListItemData.state === "absent" ? "Review install" : "Review update"
                                            imageSource: "file:///usr/share/icons/bb_action_install.png"
                                            enabled: ListItemData.canInstall === true && !packageRow.ListItem.view.updaterBusy
                                            onTriggered: packageRow.ListItem.view.installNamedPackage(ListItemData.name)
                                        }
                                    }
                                ]
                            }
                        }
                    ]
                    onTriggered: {
                        var entry = dataModel.data(indexPath);
                        if (entry.community) {
                            manager.selectCommunity(entry.name);
                            navigation.push(communityDetailDefinition.createObject());
                        } else {
                            manager.selectPackage(entry.name);
                            navigation.push(packageDefinition.createObject());
                        }
                    }
                }
                Container {
                    visible: manager.packageCount === 0
                    horizontalAlignment: HorizontalAlignment.Center
                    verticalAlignment: VerticalAlignment.Center
                    leftPadding: ui.du(3)
                    rightPadding: ui.du(3)
                    ActivityIndicator { running: manager.busy; visible: manager.busy; horizontalAlignment: HorizontalAlignment.Center }
                    Label { text: manager.busy ? "Checking for updates…" : "Packages unavailable"; textStyle.base: SystemDefaults.TextStyles.BodyText; horizontalAlignment: HorizontalAlignment.Center }
                    Label {
                        visible: !manager.busy && manager.error.length > 0
                        text: visible ? manager.error : ""
                        multiline: true
                        horizontalAlignment: HorizontalAlignment.Fill
                        textStyle.base: SystemDefaults.TextStyles.SmallText
                        textStyle.textAlign: TextAlign.Center
                    }
                    Button { text: "Retry"; visible: !manager.busy; horizontalAlignment: HorizontalAlignment.Center; onClicked: manager.check() }
                }
            }
        }
    }
    attachedObjects: [
        FilePicker {
            id: bridgeBarPicker
            title: "Select private Neo-bridge BAR"
            type: FileType.Other
            filter: ["*.bar", "*.BAR"]
            mode: FilePickerMode.Picker
            onFileSelected: {
                if (selectedFiles.length !== 1) return;
                bridgeKeyPicker.bridgeBar = selectedFiles[0];
                bridgeKeyPicker.open();
            }
        },
        FilePicker {
            id: bridgeKeyPicker
            property string bridgeBar: ""
            title: "Select the separate Neo-bridge unlock file"
            type: FileType.Other
            filter: ["*.bcmkey"]
            mode: FilePickerMode.Picker
            onFileSelected: if (selectedFiles.length === 1) manager.reviewPrivateBridge(bridgeBar, selectedFiles[0])
        },
        FilePicker {
            id: applicationPicker
            title: "Select an application BAR"
            type: FileType.Other
            filter: ["*.bar", "*.BAR"]
            mode: FilePickerMode.Picker
            onFileSelected: if (selectedFiles.length === 1) manager.reviewApplicationBAR(selectedFiles[0])
        },
        SystemToast { id: applicationInstalledToast; body: "Application installed" },
        Sheet {
            id: reviewSheet
            onClosed: manager.finishReview(false)
            Page {
                titleBar: TitleBar {
                    title: manager.applicationReview ? "Review application" : "Review update plan"
                    dismissAction: ActionItem {
                        title: "Cancel"
                        onTriggered: reviewSheet.close()
                    }
                    acceptAction: ActionItem {
                        title: manager.applicationReview ? "Install" : "Apply"
                        enabled: manager.updatePlan.length > 0
                        onTriggered: {
                            manager.finishReview(true)
                            reviewSheet.close()
                        }
                    }
                }
                ScrollView {
                    Container {
                        topPadding: ui.du(2)
                        leftPadding: ui.du(2)
                        rightPadding: ui.du(2)
                        bottomPadding: ui.du(2)
                        Label {
                            text: manager.updatePlan
                            textFormat: TextFormat.Plain
                            multiline: true
                            horizontalAlignment: HorizontalAlignment.Fill
                        }
                    }
                }
            }
        },
        ComponentDefinition { id: packageDefinition; source: "PackagePage.qml" },
        ComponentDefinition { id: communityDefinition; source: "CommunityPage.qml" },
        ComponentDefinition { id: communityDetailDefinition; source: "CommunityDetailPage.qml" },
        ComponentDefinition { id: releaseDefinition; source: "ReleasePage.qml" },
        ComponentDefinition { id: logDefinition; source: "LogPage.qml" },
        ComponentDefinition { id: aboutDefinition; source: "AboutPage.qml" },
        ComponentDefinition { id: settingsDefinition; source: "SettingsPage.qml" },
        SystemToast { id: errorToast; body: "Could not complete the request. Open the installation log for details." },
        Connections {
            target: manager
            onReviewReady: reviewSheet.open()
            onApplicationInstalled: applicationInstalledToast.show()
            onChanged: {
                if (!manager.error.length) navigation.lastError = "";
                else if (manager.error !== navigation.lastError) {
                    navigation.lastError = manager.error;
                    errorToast.show();
                }
            }
        }
    ]
    onCreationCompleted: {
        manager.check();
        manager.refreshCommunity();
    }
}
