import bb.cascades 1.4

Page {
    id: patch
    property variant details: manager.selectedCommunity
    property bool acted: false
    titleBar: TitleBar { title: patch.details.title || "Patch details" }

    function detailEntries(data) {
        if (!data.id) return [];
        var installed = data.installed === true;
        var entries = [{ type: "section", title: "Version" }];
        entries.push({
            title: !installed ? data.installStatus || "Not checked" :
                data.installedVersion === "unknown" ? "Not recorded" : data.installedVersion,
            description: "On this phone", image: data.icon });
        entries.push({ title: data.version, description: "Latest available", image: data.icon });
        entries.push({ type: "section", title: "About" });
        entries.push({ type: "text", text: data.summary });
        var plan = data.planRows || [];
        if (!installed && (plan.length > 1 || data.blocked)) {
            entries.push({ type: "section", title: "Before installing" });
            for (var i = 0; i < plan.length; ++i) entries.push({
                title: plan[i].title, description: plan[i].description, status: plan[i].status });
        }
        entries.push({ type: "section", title: "What it changes" });
        entries.push({ type: "text", text: data.risk });
        entries.push({ type: "section", title: "More information" });
        entries.push({ type: "text", text: "Firmware: " + data.firmware + "\nDevices: " + data.devices +
            (data.requires ? "\nRequires: " + data.requires : "") + "\nAuthor: " + data.author +
            "\nMaintainer: " + data.maintainer + "\nLicense: " + data.license });
        return entries;
    }

    actions: [
        ActionItem {
            title: patch.details.actionTitle || "Review install"
            imageSource: "asset:///icons/install-patch.png"
            ActionBar.placement: ActionBarPlacement.Signature
            enabled: !manager.busy && !manager.communityBusy && patch.details.canApply === true
            onTriggered: { patch.acted = true; manager.installCommunity(patch.details.id); }
        },
        ActionItem {
            title: "Uninstall"
            imageSource: "asset:///icons/uninstall.png"
            ActionBar.placement: ActionBarPlacement.OnBar
            enabled: !manager.busy && !manager.communityBusy && patch.details.installed === true
            onTriggered: { patch.acted = true; manager.uninstallCommunity(patch.details.packageId); }
        },
        ActionItem {
            title: "Source"
            imageSource: "asset:///icons/source.png"
            ActionBar.placement: ActionBarPlacement.InOverflow
            enabled: !!patch.details.source
            onTriggered: Qt.openUrlExternally(patch.details.source)
        },
        ActionItem {
            title: "Support"
            imageSource: "asset:///icons/support.png"
            ActionBar.placement: ActionBarPlacement.InOverflow
            enabled: !!patch.details.support
            onTriggered: Qt.openUrlExternally(patch.details.support)
        }
    ]
    Container {
        Container {
            visible: manager.busy || manager.error.length > 0 || patch.acted
            leftPadding: ui.du(2)
            rightPadding: ui.du(2)
            topPadding: ui.du(1)
            Label {
                text: manager.error || manager.status
                multiline: true
                textFormat: TextFormat.Plain
                textStyle.base: SystemDefaults.TextStyles.SmallText
                horizontalAlignment: HorizontalAlignment.Fill
            }
            ProgressIndicator { value: manager.progress; visible: manager.busy; horizontalAlignment: HorizontalAlignment.Fill }
        }
        DetailRows {
            entries: patch.detailEntries(patch.details)
            layoutProperties: StackLayoutProperties { spaceQuota: 1 }
        }
    }
}
