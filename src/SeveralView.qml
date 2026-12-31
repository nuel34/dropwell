import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Several files that were dropped together, approved in one go.
Item {
    id: root
    readonly property bool ready: backend.state === "several"
    readonly property bool done: backend.state === "finished"
    readonly property int chosen: backend.several.filter(app => app.chosen).length
    readonly property int installed: backend.several.filter(app => app.done).length

    // What the main button does, and Enter.
    function goOn() {
        if (root.done)
            backend.showApplications();
        else if (root.ready && root.chosen > 0)
            backend.installSeveral();
    }

    Label {
        id: heading
        objectName: "severalHeading"
        anchors { top: parent.top; topMargin: 32; left: parent.left; right: parent.right; margins: 32 }
        horizontalAlignment: Text.AlignHCenter
        elide: Text.ElideRight
        font.pixelSize: 20
        text: backend.state === "looking" ? qsTr("Looking at the apps…")
            : backend.state === "putting" ? qsTr("Installing the apps…")
            : root.done ? qsTr("Installed: %1 of %2").arg(root.installed).arg(backend.several.length)
            : qsTr("Install these apps?")
    }

    ListView {
        id: list
        objectName: "severalList"
        anchors { top: heading.bottom; topMargin: 16; bottom: footer.top; bottomMargin: 12; left: parent.left; right: parent.right; leftMargin: 32; rightMargin: 32 }
        clip: true
        focus: root.visible
        boundsBehavior: Flickable.StopAtBounds
        keyNavigationEnabled: true
        highlightMoveDuration: 0
        // By number, or each change would scroll back to the top.
        model: backend.several.length
        ScrollBar.vertical: ScrollBar { policy: list.contentHeight > list.height ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded }
        highlight: Rectangle { color: Qt.alpha(theme.foreground, 0.12); radius: theme.radius }
        Keys.onSpacePressed: backend.toggle(list.currentIndex)
        delegate: Item {
            id: row
            required property int index
            readonly property var app: backend.several[index] || ({})
            width: ListView.view.width - 12
            height: Math.max(56, texts.implicitHeight + 16)
            MouseArea {
                anchors.fill: parent
                onClicked: { list.currentIndex = row.index; backend.toggle(row.index); }
            }
            RowLayout {
                anchors { fill: parent; leftMargin: 8; rightMargin: 8 }
                spacing: 12
                CheckBox {
                    objectName: "choose-" + row.index
                    visible: !root.done
                    enabled: root.ready && !!row.app.ok
                    focusPolicy: Qt.NoFocus
                    checked: !!row.app.chosen
                    // The backend decides, and the box follows.
                    nextCheckState: () => checkState
                    onClicked: { list.currentIndex = row.index; backend.toggle(row.index); }
                }
                AppIcon {
                    Layout.preferredWidth: 36; Layout.preferredHeight: 36
                    opacity: row.app.ok ? 1 : 0.4
                    source: row.app.icon || ""
                    name: row.app.name || ""
                }
                ColumnLayout {
                    id: texts
                    Layout.fillWidth: true
                    spacing: 2
                    Label {
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                        textFormat: Text.PlainText
                        text: row.app.name || ""
                    }
                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        maximumLineCount: 3
                        elide: Text.ElideRight
                        textFormat: Text.PlainText
                        font.pixelSize: 12
                        opacity: row.app.careful ? 1 : 0.65
                        color: row.app.careful && theme.colors.red ? theme.colors.red : theme.foreground
                        text: row.app.note || ""
                    }
                }
                Label {
                    opacity: 0.65
                    font.pixelSize: 12
                    text: row.app.done ? qsTr("Installed") : (row.app.size || "")
                }
            }
        }
    }

    ColumnLayout {
        id: footer
        anchors { bottom: parent.bottom; bottomMargin: 24; left: parent.left; right: parent.right; leftMargin: 32; rightMargin: 32 }
        spacing: 12
        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            opacity: 0.65
            textFormat: Text.PlainText
            visible: root.ready || backend.error !== ""
            text: backend.error || qsTr("Nobody has checked these apps, so install only those from makers you trust.")
        }
        RowLayout {
            Layout.alignment: Qt.AlignHCenter
            spacing: 12
            Button {
                flat: true
                focusPolicy: Qt.NoFocus
                Material.roundedScale: theme.radius
                visible: root.ready
                text: qsTr("Cancel")
                onClicked: backend.showApplications()
            }
            AccentButton {
                objectName: "severalButton"
                visible: root.done || (root.ready && root.chosen > 0)
                text: root.done ? qsTr("Applications") : qsTr("Install")
                onClicked: root.goOn()
            }
            BusyIndicator {
                visible: !root.ready && !root.done
                running: visible
                implicitWidth: 32; implicitHeight: 32
            }
        }
    }
}
