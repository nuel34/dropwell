import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// The apps that are installed. Dragging one onto the trash removes it.
Item {
    id: root
    property alias current: grid.currentIndex
    readonly property var chosen: grid.currentIndex >= 0 ? backend.apps[grid.currentIndex] : undefined
    signal removeAsked(var app)
    signal infoAsked(string id)
    readonly property bool canGetDropwell: updates.newDropwell !== ""
    function getDropwell() { Qt.openUrlExternally("https://github.com/nuel34/dropwell/releases/latest"); }

    Label {
        id: heading
        anchors { top: parent.top; topMargin: 24; left: parent.left; leftMargin: 32 }
        text: qsTr("Applications")
        font.pixelSize: 20
    }
    Switch {
        objectName: "oldSwitch"
        anchors { verticalCenter: heading.verticalCenter; right: updatesSwitch.left; rightMargin: 4 }
        visible: backend.apps.length > 0
        focusPolicy: Qt.NoFocus
        text: qsTr("Keep old versions")
        checked: backend.keepsOld
        onToggled: backend.keepsOld = checked
    }
    Switch {
        id: updatesSwitch
        objectName: "updatesSwitch"
        anchors { verticalCenter: heading.verticalCenter; right: parent.right; rightMargin: 24 }
        focusPolicy: Qt.NoFocus
        text: qsTr("Look for updates")
        checked: updates.enabled
        onToggled: updates.enabled = checked
    }

    Label {
        objectName: "empty"
        anchors.centerIn: parent
        width: Math.min(parent.width - 64, 420)
        visible: backend.apps.length === 0
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
        opacity: 0.65
        text: qsTr("No apps yet. Drop an AppImage or an archive with an app here.")
    }

    GridView {
        id: grid
        objectName: "grid"
        anchors { top: heading.bottom; topMargin: 16; bottom: newDropwell.top; left: parent.left; right: parent.right; leftMargin: 24; rightMargin: 24 }
        cellWidth: Math.floor(width / Math.max(1, Math.floor(width / 132)))
        cellHeight: 132
        clip: !lifted
        focus: true
        keyNavigationEnabled: true
        property bool lifted: false
        model: backend.apps
        delegate: Item {
            id: cell
            required property var modelData
            required property int index
            objectName: "app-" + modelData.id
            width: grid.cellWidth
            height: grid.cellHeight
            z: grab.drag.active ? 10 : 0

            Rectangle {
                anchors { fill: parent; margins: 6 }
                radius: theme.radius
                color: theme.foreground
                opacity: cell.GridView.isCurrentItem ? 0.1 : 0
            }
            AppIcon {
                id: icon
                readonly property real homeX: (cell.width - width) / 2
                width: 64; height: 64
                x: homeX; y: 18
                source: cell.modelData.icon
                name: cell.modelData.name
                Drag.active: grab.drag.active
                Drag.keys: ["dropwell/installed"]
                // What counts is where the pointer is, wherever the app was grabbed.
                Drag.hotSpot: Qt.point(grab.mouseX - x, grab.mouseY - y)
            }
            Label {
                anchors { top: parent.top; topMargin: 90; left: parent.left; right: parent.right; margins: 8 }
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideRight
                textFormat: Text.PlainText
                text: cell.modelData.name
            }
            MouseArea {
                id: grab
                anchors.fill: parent
                preventStealing: true
                drag.target: icon
                drag.threshold: 6
                drag.onActiveChanged: grid.lifted = drag.active
                drag.smoothed: false
                onPressed: grid.currentIndex = cell.index
                acceptedButtons: Qt.LeftButton | Qt.RightButton
                onClicked: mouse => { if (mouse.button === Qt.RightButton) root.infoAsked(cell.modelData.id) }
                onDoubleClicked: mouse => { if (mouse.button === Qt.LeftButton) backend.open(cell.modelData.id) }
                onReleased: {
                    const app = cell.modelData;
                    const thrown = trash.containsDrag;
                    icon.x = Qt.binding(() => icon.homeX);
                    icon.y = 18;
                    if (thrown)
                        root.removeAsked(app);
                }
            }
            // A newer version waits.
            Rectangle {
                objectName: "badge-" + cell.modelData.id
                visible: updates.found[cell.modelData.id] !== undefined && !bar.visible && !grab.drag.active
                x: icon.homeX + 48; y: 8
                width: 26; height: 26; radius: 13
                color: theme.accent
                border { width: 2; color: theme.background }
                Label {
                    anchors.centerIn: parent
                    text: "↑"
                    color: theme.accentForeground
                    font { pixelSize: 14; bold: true }
                }
                MouseArea { anchors.fill: parent; onClicked: { grid.currentIndex = cell.index; root.infoAsked(cell.modelData.id) } }
            }
            ProgressBar {
                id: bar
                anchors { top: parent.top; topMargin: 114; horizontalCenter: parent.horizontalCenter }
                width: 72
                visible: updates.progress[cell.modelData.id] !== undefined
                value: updates.progress[cell.modelData.id] || 0
            }
        }
    }

    // Dropwell itself is updated by hand, from the page with its packages.
    Item {
        id: newDropwell
        objectName: "newDropwell"
        anchors { bottom: note.top; left: parent.left; leftMargin: 32; right: bin.left; rightMargin: 16 }
        visible: root.canGetDropwell
        height: visible ? 40 : 0
        Label {
            id: newDropwellText
            anchors { left: parent.left; verticalCenter: parent.verticalCenter }
            width: Math.min(implicitWidth, parent.width - getButton.width - 8)
            elide: Text.ElideRight
            textFormat: Text.PlainText
            text: qsTr("Dropwell %1 is available.").arg(updates.newDropwell)
        }
        Button {
            id: getButton
            objectName: "getDropwell"
            anchors { left: newDropwellText.right; leftMargin: 8; verticalCenter: parent.verticalCenter }
            flat: true
            focusPolicy: Qt.NoFocus
            Material.roundedScale: theme.radius
            Material.foreground: theme.accent
            text: qsTr("Download page")
            onClicked: root.getDropwell()
        }
    }

    Label {
        id: note
        anchors { bottom: parent.bottom; bottomMargin: 28; left: parent.left; leftMargin: 32; right: bin.left; rightMargin: 16 }
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        opacity: backend.error ? 1 : 0.65
        color: backend.error && theme.colors.red ? theme.colors.red : theme.foreground
        text: backend.error ? backend.error
            : backend.apps.length > 0 ? qsTr("Double-click an app to open it, right-click it for details, or drag it to the trash to remove it.") : ""
    }

    Item {
        id: bin
        objectName: "trash"
        visible: backend.apps.length > 0
        anchors { bottom: parent.bottom; right: parent.right; margins: 20 }
        width: 56; height: 56
        scale: trash.containsDrag ? 1.2 : 1
        Behavior on scale { NumberAnimation { duration: 140; easing.type: Easing.OutCubic } }
        readonly property color tone: trash.containsDrag && theme.colors.red ? theme.colors.red : theme.foreground
        Rectangle { x: 12; y: 12; width: 32; height: 3; radius: 1; color: bin.tone }
        Rectangle { x: 22; y: 7; width: 12; height: 5; radius: 2; color: "transparent"; border { width: 2; color: bin.tone } }
        Rectangle {
            x: 15; y: 18; width: 26; height: 30; radius: 3
            color: "transparent"
            border { width: 2; color: bin.tone }
            Repeater {
                model: 3
                Rectangle { required property int index; x: 6 + index * 6; y: 7; width: 2; height: 16; color: bin.tone }
            }
        }
        DropArea { id: trash; anchors { fill: parent; margins: -16 } keys: ["dropwell/installed"] }
    }
}
