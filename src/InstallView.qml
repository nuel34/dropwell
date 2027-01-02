import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import QtQuick.Shapes

// The app on the left, the Applications folder on the right.
Item {
    id: root
    readonly property bool ready: backend.state === "ready" || (backend.state === "failed" && hasApp)
    readonly property bool hasApp: backend.app.name !== undefined
    readonly property bool done: backend.state === "done"

    readonly property bool choosing: backend.state === "choosing"
    // The app that is here came from another place.
    readonly property bool warned: root.ready && !!backend.app.otherOrigin
    readonly property bool busy: ["installing", "reading", "unpacking"].includes(backend.state)

    readonly property string otherText: backend.otherProgram ? qsTr("Open with %1").arg(backend.otherProgram) : qsTr("Unpack it here")

    // What the main button does, and Enter.
    function goOn() {
        if (root.choosing)
            backend.choose(choiceList.currentIndex);
        else if (backend.otherArchive)
            backend.passOn();
        else if (root.done)
            backend.openInstalled();
        else
            root.install();
    }
    function install() {
        if (!root.ready)
            return;
        icon.x = Qt.binding(() => folder.x + (folder.width - icon.width) / 2);
        icon.y = Qt.binding(() => folder.y + (folder.height - icon.height) / 2);
        icon.scale = 0;
        backend.install();
    }
    function putBack() {
        icon.x = Qt.binding(() => icon.homeX);
        icon.y = Qt.binding(() => icon.homeY);
        icon.scale = 1;
    }

    Connections {
        target: backend
        function onChanged() {
            if (backend.state === "failed" || backend.state === "ready")
                root.putBack();
        }
    }

    Label {
        id: heading
        objectName: "heading"
        anchors { top: parent.top; topMargin: 40; left: parent.left; right: parent.right; margins: 32 }
        horizontalAlignment: Text.AlignHCenter
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        maximumLineCount: 2
        elide: Text.ElideRight
        font.pixelSize: 20
        text: !root.hasApp ? (backend.state === "reading" ? qsTr("Looking at the app…")
                            : backend.state === "unpacking" ? qsTr("Unpacking…") : root.choosing ? qsTr("Which of these starts the app?") : qsTr("This can't be installed"))
            : root.done ? qsTr("%1 is in Applications").arg(backend.app.name)
            : backend.state === "installing" ? qsTr("Installing %1…").arg(backend.app.name)
            : backend.app.installed ? qsTr("Drag %1 into Applications to replace the one you have").arg(backend.app.name)
            : qsTr("Drag %1 into Applications to install it").arg(backend.app.name)
    }

    Item {
        id: stage
        objectName: "stage"
        visible: root.hasApp
        anchors { top: heading.bottom; bottom: footer.top; left: parent.left; right: parent.right }

        // Points the way.
        Shape {
            anchors.centerIn: parent
            anchors.verticalCenterOffset: -14
            width: 72; height: 32
            opacity: root.ready ? 0.45 : 0.15
            transform: Scale { origin.x: 36; xScale: Qt.application.layoutDirection === Qt.RightToLeft ? -1 : 1 }
            preferredRendererType: Shape.CurveRenderer
            ShapePath {
                strokeColor: theme.foreground
                strokeWidth: 3
                fillColor: "transparent"
                capStyle: ShapePath.RoundCap
                joinStyle: ShapePath.RoundJoin
                PathMove { x: 4; y: 16 }
                PathLine { x: 68; y: 16 }
                PathMove { x: 56; y: 4 }
                PathLine { x: 68; y: 16 }
                PathLine { x: 56; y: 28 }
            }
        }

        FolderIcon {
            id: folder
            objectName: "folder"
            width: 128; height: 128
            x: Math.round(stage.width * (Qt.application.layoutDirection === Qt.RightToLeft ? 0.24 : 0.76) - width / 2)
            y: Math.round((stage.height - height) / 2 - 14)
            open: target.containsDrag
            scale: target.containsDrag ? 1.08 : 1
            Behavior on scale { NumberAnimation { duration: 140; easing.type: Easing.OutCubic } }
            DropArea {
                id: target
                anchors { fill: parent; margins: -16 }
                keys: ["dropwell/app"]
            }
        }
        Label {
            anchors { top: folder.bottom; topMargin: 4; horizontalCenter: folder.horizontalCenter }
            text: qsTr("Applications")
        }

        AppIcon {
            id: icon
            objectName: "icon"
            readonly property real homeX: Math.round(stage.width * (Qt.application.layoutDirection === Qt.RightToLeft ? 0.76 : 0.24) - width / 2)
            readonly property real homeY: folder.y
            width: 112; height: 112
            x: homeX; y: homeY
            z: 2
            source: backend.app.icon || ""
            name: backend.app.name || ""
            Drag.active: grab.drag.active
            Drag.keys: ["dropwell/app"]
            // What counts is where the pointer is, wherever the app was grabbed.
            Drag.hotSpot: Qt.point(grab.mouseX, grab.mouseY)
            Behavior on x { enabled: !grab.drag.active; NumberAnimation { duration: 220; easing.type: Easing.OutCubic } }
            Behavior on y { enabled: !grab.drag.active; NumberAnimation { duration: 220; easing.type: Easing.OutCubic } }
            Behavior on scale { NumberAnimation { duration: 260; easing.type: Easing.OutCubic } }

            MouseArea {
                id: grab
                anchors.fill: parent
                enabled: root.ready
                cursorShape: drag.active ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                drag.target: icon
                drag.threshold: 4
                drag.smoothed: false
                onReleased: target.containsDrag ? root.install() : root.putBack()
                onCanceled: root.putBack()
            }
        }
        Label {
            x: icon.homeX + icon.width / 2 - width / 2
            y: folder.y + folder.height + 4
            width: Math.min(implicitWidth, 200)
            elide: Text.ElideRight
            textFormat: Text.PlainText
            text: backend.app.name || ""
            opacity: root.ready ? 1 : 0.4
        }
    }

    ChoiceList {
        id: choiceList
        objectName: "choices"
        visible: root.choosing
        anchors { top: heading.bottom; topMargin: 20; bottom: footer.top; bottomMargin: 16; horizontalCenter: parent.horizontalCenter }
        width: 380
    }

    ColumnLayout {
        id: footer
        anchors { bottom: parent.bottom; bottomMargin: 28; left: parent.left; right: parent.right; leftMargin: 32; rightMargin: 32 }
        spacing: 12

        Label {
            objectName: "note"
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            opacity: backend.error || root.warned ? 1 : 0.65
            color: (backend.error || root.warned) && theme.colors.red ? theme.colors.red : theme.foreground
            text: backend.error ? backend.error
                : root.choosing ? qsTr("The archive doesn't say. It is often the one named like the app.")
                : root.done && backend.app.missing ? qsTr("It may not start, because this system doesn't have %1.").arg(backend.app.missing)
                : root.done ? qsTr("You can find it in your launcher.")
                : !root.hasApp ? ""
                : backend.app.toolMissing ? qsTr("Its real name and picture can't be shown until squashfs-tools is installed.")
                : root.warned ? (backend.app.origin && backend.app.origin === backend.app.otherOrigin
                    ? qsTr("Careful: anyone can put files on %1, and this may be from another maker than the one you have. Replace it only if you know why.").arg(backend.app.origin)
                    : backend.app.origin
                    ? qsTr("Careful: this is from %1, but the one you have came from %2. Replace it only if you know why.").arg(backend.app.origin).arg(backend.app.otherOrigin)
                    : qsTr("Careful: it is not known where this is from. The one you have came from %1.").arg(backend.app.otherOrigin))
                : (backend.app.origin ? qsTr("Downloaded from %1, %2.").arg(backend.app.origin).arg(backend.app.size)
                                      : qsTr("%1. It is not known where this came from.").arg(backend.app.size))
                  + " " + qsTr("Nobody has checked this app, so install it only if you trust its maker.")
        }
        RowLayout {
            Layout.alignment: Qt.AlignHCenter
            spacing: 12
            Button {
                objectName: "applicationsButton"
                flat: true
                focusPolicy: Qt.NoFocus
                Material.roundedScale: theme.radius
                visible: !root.busy
                text: qsTr("Applications")
                onClicked: backend.showApplications()
            }
            Button {
                objectName: "otherButton"
                flat: true
                focusPolicy: Qt.NoFocus
                Material.roundedScale: theme.radius
                visible: root.choosing
                text: root.otherText
                onClicked: backend.passOn()
            }
            AccentButton {
                objectName: "mainButton"
                visible: root.ready || root.done || root.choosing || backend.otherArchive
                text: root.choosing ? qsTr("Choose") : backend.otherArchive ? root.otherText
                    : root.done ? qsTr("Open") : backend.app.installed ? qsTr("Replace") : qsTr("Install")
                onClicked: root.goOn()
            }
        }
    }
    BusyIndicator {
        anchors { bottom: footer.top; bottomMargin: 0; horizontalCenter: parent.horizontalCenter }
        running: root.busy
        visible: running
        implicitWidth: 32; implicitHeight: 32
    }
}
