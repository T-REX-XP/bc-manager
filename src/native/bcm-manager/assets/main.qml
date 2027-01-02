import QtQuick 1.0
import bb.cascades 1.4
import bb.system 1.2
import bb.cascades.pickers 1.0

TabbedPane {
    id: tabs
    property string lastError: ""
    showTabsOnActionBar: true
    activeTab: onlineTab

    function currentNavigation() {
        return activeTab === localTab ? localNavigation :
            activeTab === activityTab ? activityNavigation : onlineNavigation;
    }

    Menu.definition: MenuDefinition {
        settingsAction: SettingsActionItem { onTriggered: tabs.currentNavigation().push(settingsDefinition.createObject()) }
        actions: [
            ActionItem {
                title: "Refresh patches"
                imageSource: "asset:///icons/refresh.png"
                enabled: !manager.communityBusy && !manager.busy
                onTriggered: manager.refreshCommunity()
            },
            ActionItem {
                title: "About"
                imageSource: "asset:///icons/info.png"
                onTriggered: tabs.currentNavigation().push(aboutDefinition.createObject())
            }
        ]
    }
    Tab {
        id: onlineTab
        title: "Online"
        imageSource: "asset:///icons/refresh.png"
        NavigationPane {
            id: onlineNavigation
            onPopTransitionEnded: page.destroy()
            OnlinePage {
                onPatchSelected: {
                    manager.selectCommunity(name);
                    onlineNavigation.push(communityDetailDefinition.createObject());
                }
            }
        }
    }
    Tab {
        id: localTab
        title: "Local"
        imageSource: "asset:///icons/install-bar.png"
        NavigationPane {
            id: localNavigation
            onPopTransitionEnded: page.destroy()
            LocalPage {
                onChooseBar: applicationPicker.open()
                onChooseZip: patchPicker.open()
            }
        }
    }
    Tab {
        id: activityTab
        title: "Activities"
        imageSource: "asset:///icons/installation-log.png"
        NavigationPane {
            id: activityNavigation
            onPopTransitionEnded: page.destroy()
            LogPage {}
        }
    }
    attachedObjects: [
        FilePicker {
            id: patchPicker
            title: "Select an AutoRoot patch ZIP"
            type: FileType.Other
            filter: ["*.zip", "*.ZIP"]
            mode: FilePickerMode.Picker
            onFileSelected: if (selectedFiles.length === 1) manager.reviewPatchZIP(selectedFiles[0])
        },
        FilePicker {
            id: applicationPicker
            title: "Select an application BAR"
            type: FileType.Other
            filter: ["*.bar", "*.BAR"]
            mode: FilePickerMode.Picker
            onFileSelected: if (selectedFiles.length === 1) manager.reviewApplicationBAR(selectedFiles[0])
        },
        Sheet {
            id: reviewSheet
            onClosed: manager.finishReview(false)
            Page {
                titleBar: TitleBar {
                    title: manager.previewOnly ? "Review requirements" :
                        manager.communityRemoving ? "Review restore" : manager.applicationReview ?
                        "Review application" : "Review install plan"
                    dismissAction: ActionItem { title: "Cancel"; onTriggered: reviewSheet.close() }
                    acceptAction: ActionItem {
                        title: manager.communityRemoving ? "Restore" :
                            manager.communityReview || manager.applicationReview ? "Install" : "Apply"
                        enabled: !manager.previewOnly && manager.updatePlan.length > 0
                        onTriggered: {
                            manager.finishReview(true);
                            reviewSheet.close();
                        }
                    }
                }
                DetailRows {
                    function reviewEntries(summary, packages, removing, blocked) {
                        var entries = [{ type: "text", text: summary }];
                        if (packages.length > 0) entries.push({ type: "section", title:
                            blocked ? "Blocking requirements" : removing ? "Original files" : "Install in this order" });
                        for (var i = 0; i < packages.length; ++i) entries.push(packages[i]);
                        return entries;
                    }
                    entries: reviewEntries(manager.updatePlan, manager.reviewRows, manager.communityRemoving, manager.previewOnly)
                }
            }
        },
        ComponentDefinition { id: communityDetailDefinition; source: "CommunityDetailPage.qml" },
        ComponentDefinition { id: aboutDefinition; source: "AboutPage.qml" },
        ComponentDefinition { id: settingsDefinition; source: "SettingsPage.qml" },
        SystemToast { id: applicationInstalledToast; body: "Application installed" },
        SystemToast { id: errorToast; body: "Could not complete the request. Open Activities for details." },
        Connections {
            target: manager
            onReviewReady: reviewSheet.open()
            onApplicationInstalled: applicationInstalledToast.show()
            onChanged: {
                if (!manager.error.length) tabs.lastError = "";
                else if (manager.error !== tabs.lastError) {
                    tabs.lastError = manager.error;
                    errorToast.show();
                }
            }
        }
    ]
    onCreationCompleted: manager.refreshCommunity()
}
