import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 640
    height: 440
    // One size only, which tiling desktops take as a wish to float.
    minimumWidth: 640
    minimumHeight: 440
    maximumWidth: 640
    maximumHeight: 440
    visible: true
    title: backend.app.name || qsTr("Applications")
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property bool installing: backend.state !== ""
    readonly property bool several: ["looking", "several", "putting", "finished"].includes(backend.state)
    readonly property bool asking: help.visible || ask.visible || askDownloads.visible || askDownload.visible || info.visible

    Shortcut { sequence: "?"; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Q"; onActivated: Qt.quit() }
    Shortcut { sequence: "Esc"; enabled: !win.asking; onActivated: win.installing ? backend.showApplications() : Qt.quit() }
    Shortcut {
        sequences: ["Return", "Enter"]
        enabled: !win.asking
        onActivated: {
            if (win.several) several.goOn();
            else if (win.installing) install.goOn();
            else if (applications.chosen) backend.open(applications.chosen.id);
        }
    }
    Shortcut {
        sequences: ["Space", "Ctrl+I"]
        enabled: !win.installing && !win.asking && applications.chosen !== undefined
        onActivated: info.show(applications.chosen.id)
    }
    Shortcut { sequence: "F5"; enabled: !win.installing && !win.asking; onActivated: updates.check(true) }
    Shortcut {
        sequence: "D"
        enabled: !win.installing && !win.asking && applications.canGetDropwell
        onActivated: applications.getDropwell()
    }
    Shortcut {
        sequence: "Delete"
        enabled: !win.installing && !win.asking && applications.chosen !== undefined
        onActivated: ask.askAbout(applications.chosen)
    }

    // What was deleted or added elsewhere shows when the window is used again.
    onActiveChanged: if (active) backend.refresh()
    onInstallingChanged: if (!installing) updates.check()
    Component.onCompleted: if (!installing) updates.check()

    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        InstallView { id: install; anchors.fill: parent; visible: win.installing && !win.several; focus: visible }
        SeveralView { id: several; anchors.fill: parent; visible: win.several; focus: visible }
        ApplicationsView {
            id: applications
            anchors.fill: parent
            visible: !win.installing
            focus: visible
            onRemoveAsked: app => ask.askAbout(app)
            onInfoAsked: id => info.show(id)
        }
    }

    // Files from a file manager.
    DropArea {
        anchors.fill: parent
        keys: ["text/uri-list"]
        onDropped: drop => { if (drop.hasUrls) backend.readAll(drop.urls) }
    }

    Question {
        id: ask
        objectName: "ask"
        property var app: ({ id: "", name: "" })
        readonly property bool found: backend.leftovers.id !== undefined && backend.leftovers.id === ask.app.id
        function askAbout(app) { ask.app = app; backend.findLeftovers(app.id); ask.open(); }
        text: qsTr("Move %1 to the trash?").arg(ask.app.name) + (ask.found ? "" : " " + qsTr("Its settings and documents stay."))
        extra: ask.found ? qsTr("Also its settings and data (%1)").arg(backend.leftovers.size) : ""
        extraNote: ask.found ? backend.leftovers.folders.join("\n") : ""
        action: qsTr("Move to trash")
        onAccepted: backend.remove(ask.app.id, ask.extraChosen)
    }

    Question {
        id: askDownload
        objectName: "askDownload"
        text: qsTr("Move the file you downloaded to the trash? %1 is installed, so it is no longer needed (%2).").arg(backend.app.name || "").arg(backend.app.size || "")
        action: qsTr("Move to trash")
        refusal: qsTr("Keep")
        onAccepted: backend.answerDownload(true)
        onRejected: backend.answerDownload(false)
    }
    Question {
        id: askDownloads
        objectName: "askDownloads"
        text: qsTr("Move the files you downloaded to the trash? The apps are installed, so they are no longer needed (%1).").arg(backend.downloads)
        action: qsTr("Move to trash")
        refusal: qsTr("Keep")
        onAccepted: backend.answerDownloads(true)
        onRejected: backend.answerDownloads(false)
    }
    Connections {
        target: backend
        function onPassedOn() { Qt.quit(); }
        function onChanged() {
            if (backend.state === "done" && backend.app.leftover && !askDownload.visible)
                askDownload.open();
            if (backend.state === "finished" && backend.downloads && !askDownloads.visible)
                askDownloads.open();
        }
    }

    InfoPanel { id: info; objectName: "info" }

    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        Overlay.modal: Rectangle { color: "#99000000" }
        focus: true
        padding: 24
        background: Rectangle { color: theme.background; border.color: theme.colors.selection || theme.foreground; radius: theme.radius }

        ColumnLayout {
            spacing: 8
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true
            Repeater {
                model: [
                    { keys: "Enter", action: qsTr("Install the app, or open it") },
                    { keys: "Space", action: qsTr("Show what is known about the chosen app") },
                    { keys: "F5", action: qsTr("Look for updates now") },
                    { keys: "D", action: qsTr("Open the download page of a newer Dropwell") },
                    { keys: "Delete", action: qsTr("Move the chosen app to the trash") },
                    { keys: "Esc", action: qsTr("Back to Applications, or close") },
                    { keys: "?", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Q", action: qsTr("Quit") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    spacing: 24
                    Label { Layout.preferredWidth: 64; text: modelData.keys; color: theme.accent; font.bold: true }
                    Label { text: modelData.action }
                }
            }
        }
    }
}
