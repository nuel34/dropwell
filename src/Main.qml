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

    Shortcut { sequence: "?"; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Q"; onActivated: Qt.quit() }
    Shortcut { sequence: "Esc"; enabled: !help.opened && !ask.opened; onActivated: win.installing ? backend.showApplications() : Qt.quit() }
    Shortcut {
        sequences: ["Return", "Enter", "Space"]
        enabled: !help.opened && !ask.opened
        onActivated: {
            if (backend.state === "done") backend.openInstalled();
            else if (win.installing) install.install();
            else if (applications.chosen) backend.open(applications.chosen.id);
        }
    }
    Shortcut {
        sequence: "Delete"
        enabled: !win.installing && !ask.opened && applications.chosen !== undefined
        onActivated: ask.askAbout(applications.chosen)
    }

    // What was deleted or added elsewhere shows when the window is used again.
    onActiveChanged: if (active) backend.refresh()

    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        InstallView { id: install; anchors.fill: parent; visible: win.installing }
        ApplicationsView {
            id: applications
            anchors.fill: parent
            visible: !win.installing
            focus: visible
            onRemoveAsked: app => ask.askAbout(app)
        }
    }

    // Files from a file manager.
    DropArea {
        anchors.fill: parent
        keys: ["text/uri-list"]
        onDropped: drop => { if (drop.hasUrls) backend.read(drop.urls[0]) }
    }

    Popup {
        id: ask
        objectName: "ask"
        property var app: ({ id: "", name: "" })
        function askAbout(app) { ask.app = app; ask.open(); }
        anchors.centerIn: Overlay.overlay
        modal: true
        Overlay.modal: Rectangle { color: "#99000000" }
        focus: true
        padding: 24
        background: Rectangle { color: theme.background; border.color: theme.colors.selection || theme.foreground; radius: theme.radius }

        ColumnLayout {
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true
            spacing: 16
            Label {
                Layout.maximumWidth: 380
                wrapMode: Text.Wrap
                textFormat: Text.PlainText
                text: qsTr("Move %1 to the trash? Its settings and documents stay.").arg(ask.app.name)
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Button {
                    flat: true
                    Material.roundedScale: theme.radius
                    text: qsTr("Cancel")
                    onClicked: ask.close()
                }
                AccentButton {
                    objectName: "removeButton"
                    text: qsTr("Move to trash")
                    onClicked: { ask.close(); backend.remove(ask.app.id) }
                }
            }
            Shortcut { sequences: ["Return", "Enter"]; enabled: ask.opened; onActivated: { ask.close(); backend.remove(ask.app.id) } }
        }
    }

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
