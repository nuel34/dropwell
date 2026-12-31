import QtQuick
import QtQuick.Controls

// The picture of an app, or its first letter when it has none.
Item {
    id: root
    property string source
    property string name

    Image {
        id: picture
        anchors.fill: parent
        source: root.source
        sourceSize: Qt.size(256, 256)
        fillMode: Image.PreserveAspectFit
        asynchronous: true
        smooth: true
        mipmap: true
    }
    Rectangle {
        anchors.fill: parent
        visible: picture.status !== Image.Ready && picture.status !== Image.Loading
        radius: width * 0.22
        color: theme.accent
        Label {
            anchors.centerIn: parent
            text: root.name.charAt(0).toUpperCase()
            textFormat: Text.PlainText
            color: theme.accentForeground
            font.pixelSize: Math.round(parent.width * 0.5)
            font.bold: true
        }
    }
}
