import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// All there is to know about an installed app, and its newer version.
Popup {
    id: root
    property string appId
    readonly property var app: backend.apps.find(one => one.id === root.appId) || ({})
    readonly property var newer: updates.found[root.appId]
    readonly property bool updating: updates.progress[root.appId] !== undefined
    readonly property string problem: updates.problems[root.appId] || ""

    readonly property string download: !root.newer ? ""
        : !root.newer.prepared ? qsTr("working out how much…")
        : root.newer.part ? qsTr("%1 instead of %2").arg(root.newer.part).arg(root.newer.size)
        : root.newer.size

    property string backProblem
    function show(id) { root.appId = id; root.backProblem = ""; root.open(); }
    // Only once someone looks: it takes a small download of its own.
    onNewerChanged: if (opened && newer) updates.prepare(appId)
    onOpened: if (newer) updates.prepare(appId)
    function date(value) {
        return value && !isNaN(value.getTime()) ? value.toLocaleString(Qt.locale(), Locale.ShortFormat) : "";
    }

    anchors.centerIn: Overlay.overlay
    width: 460
    modal: true
    Overlay.modal: Rectangle { color: "#99000000" }
    focus: true
    padding: 24
    background: Rectangle { color: theme.background; border.color: theme.colors.selection || theme.foreground; radius: theme.radius }

    Shortcut { sequence: "Space"; enabled: root.opened; onActivated: root.close() }

    ColumnLayout {
        width: root.availableWidth
        LayoutMirroring.enabled: Qt.application.layoutDirection === Qt.RightToLeft
        LayoutMirroring.childrenInherit: true
        spacing: 14

        RowLayout {
            spacing: 16
            AppIcon { Layout.preferredWidth: 56; Layout.preferredHeight: 56; source: root.app.icon || ""; name: root.app.name || "" }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Label { Layout.fillWidth: true; elide: Text.ElideRight; textFormat: Text.PlainText; font.pixelSize: 18; text: root.app.name || "" }
                Label {
                    Layout.fillWidth: true
                    visible: text !== ""
                    elide: Text.ElideRight
                    maximumLineCount: 2
                    wrapMode: Text.Wrap
                    textFormat: Text.PlainText
                    opacity: 0.65
                    text: root.app.comment || ""
                }
            }
        }

        GridLayout {
            columns: 2
            columnSpacing: 16
            rowSpacing: 4
            Repeater {
                model: [
                    [qsTr("Version"), root.app.version], [qsTr("Size"), root.app.size], [qsTr("Came from"), root.app.origin],
                    [qsTr("Installed"), root.date(root.app.installed)], [qsTr("Updated"), root.date(root.app.updated)],
                    [qsTr("Kept as well"), root.app.old ? (root.app.oldVersion ? qsTr("version %1, %2").arg(root.app.oldVersion).arg(root.app.oldSize) : qsTr("the version before, %1").arg(root.app.oldSize)) : ""],
                    [qsTr("File"), root.app.file]
                ].filter(row => row[1]).reduce((all, row) => all.concat([{ text: row[0], name: true }, { text: row[1], name: false }]), [])
                delegate: Label {
                    required property var modelData
                    Layout.fillWidth: !modelData.name
                    Layout.maximumWidth: modelData.name ? 140 : 300
                    opacity: modelData.name ? 0.65 : 1
                    elide: Text.ElideMiddle
                    textFormat: Text.PlainText
                    text: modelData.text
                }
            }
        }

        Label {
            objectName: "updateText"
            Layout.fillWidth: true
            visible: text !== ""
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
            color: (root.problem || root.backProblem) && theme.colors.red ? theme.colors.red : theme.foreground
            text: root.updating ? qsTr("Updating…")
                : root.backProblem ? root.backProblem
                : root.problem ? root.problem
                : !root.newer ? ""
                : root.newer.version ? qsTr("A newer version is available: %1. Download: %2.").arg(root.newer.version).arg(root.download)
                : qsTr("A newer version is available. Download: %1.").arg(root.download)
        }
        ProgressBar {
            Layout.fillWidth: true
            visible: root.updating
            value: updates.progress[root.appId] || 0
            indeterminate: value >= 1
        }

        RowLayout {
            Layout.alignment: Qt.AlignRight
            Button {
                flat: true
                focusPolicy: Qt.NoFocus
                Material.roundedScale: theme.radius
                text: root.updating ? qsTr("Cancel") : qsTr("Close")
                enabled: !root.updating || updates.progress[root.appId] < 1
                onClicked: root.updating ? updates.cancel(root.appId) : root.close()
            }
            Button {
                flat: true
                focusPolicy: Qt.NoFocus
                Material.roundedScale: theme.radius
                visible: !root.updating
                text: qsTr("Open")
                onClicked: { root.close(); backend.open(root.appId) }
            }
            Button {
                objectName: "backButton"
                flat: true
                focusPolicy: Qt.NoFocus
                Material.roundedScale: theme.radius
                visible: !!root.app.old && !root.updating
                text: root.app.oldVersion && root.app.oldVersion.length < 13 ? qsTr("Switch to %1").arg(root.app.oldVersion) : qsTr("Switch back")
                onClicked: { root.backProblem = backend.goBack(root.appId); updates.check(); }
            }
            AccentButton {
                objectName: "updateButton"
                visible: root.newer !== undefined && !root.updating
                text: qsTr("Update")
                onClicked: updates.update(root.appId)
            }
        }
    }
}
