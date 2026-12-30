import QtQuick
import QtQuick.Shapes

// The Applications folder, which opens a little when an app is over it.
Item {
    id: root
    property bool open: false
    readonly property color front: Qt.tint(theme.background, Qt.alpha(theme.accent, 0.85))

    Rectangle {
        x: root.width * 0.06; y: root.height * 0.14
        width: root.width * 0.4; height: root.height * 0.2
        radius: root.width * 0.05
        color: Qt.darker(root.front, 1.35)
    }
    Rectangle {
        x: root.width * 0.06; y: root.height * 0.22
        width: root.width * 0.88; height: root.height * 0.62
        radius: root.width * 0.05
        color: Qt.darker(root.front, 1.35)
    }
    Rectangle {
        id: lid
        x: root.width * 0.06
        y: root.height * (root.open ? 0.42 : 0.3)
        width: root.width * 0.88; height: root.height * 0.84 - y
        radius: root.width * 0.05
        color: root.front
        Behavior on y { NumberAnimation { duration: 140; easing.type: Easing.OutCubic } }

        // An "A" of three strokes, as for "apps".
        Shape {
            anchors.centerIn: parent
            width: root.width * 0.3; height: root.width * 0.26
            preferredRendererType: Shape.CurveRenderer
            ShapePath {
                strokeColor: theme.accentForeground
                strokeWidth: root.width * 0.035
                fillColor: "transparent"
                capStyle: ShapePath.RoundCap
                PathMove { x: root.width * 0.05; y: root.width * 0.24 }
                PathLine { x: root.width * 0.15; y: root.width * 0.02 }
                PathLine { x: root.width * 0.25; y: root.width * 0.24 }
                PathMove { x: root.width * 0.02; y: root.width * 0.16 }
                PathLine { x: root.width * 0.28; y: root.width * 0.16 }
            }
        }
    }
}
