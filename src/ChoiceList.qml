import QtQuick
import QtQuick.Controls

// The programs in an archive that doesn't say which of them is the app.
ListView {
    id: root
    clip: true
    focus: visible
    boundsBehavior: Flickable.StopAtBounds
    keyNavigationEnabled: true
    highlightMoveDuration: 0
    model: backend.choices
    onModelChanged: currentIndex = 0
    ScrollBar.vertical: ScrollBar { policy: root.contentHeight > root.height ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded }
    highlight: Rectangle { color: Qt.alpha(theme.foreground, 0.12); radius: theme.radius }
    delegate: Item {
        id: row
        required property int index
        required property string modelData
        width: ListView.view.width
        height: 40
        Label {
            anchors { fill: parent; leftMargin: 14; rightMargin: 14 }
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideMiddle
            textFormat: Text.PlainText
            text: row.modelData
        }
        MouseArea {
            anchors.fill: parent
            onClicked: root.currentIndex = row.index
            onDoubleClicked: backend.choose(row.index)
        }
    }
}
