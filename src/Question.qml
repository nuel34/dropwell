import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Asks one thing. Closing it any other way than with the button means no.
Popup {
    id: root
    property alias text: label.text
    property string action
    property string refusal: qsTr("Cancel")
    property bool answered: false
    signal accepted
    signal rejected

    function accept() {
        if (root.answered)
            return;
        root.answered = true;
        root.close();
        root.accepted();
    }

    anchors.centerIn: Overlay.overlay
    modal: true
    Overlay.modal: Rectangle { color: "#99000000" }
    focus: true
    padding: 24
    background: Rectangle { color: theme.background; border.color: theme.colors.selection || theme.foreground; radius: theme.radius }
    onAboutToShow: answered = false
    onAboutToHide: if (!answered) { answered = true; rejected(); }

    ColumnLayout {
        LayoutMirroring.enabled: Qt.application.layoutDirection === Qt.RightToLeft
        LayoutMirroring.childrenInherit: true
        spacing: 16
        Label {
            id: label
            Layout.maximumWidth: 380
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
        }
        RowLayout {
            Layout.alignment: Qt.AlignRight
            Button {
                flat: true
                focusPolicy: Qt.NoFocus
                Material.roundedScale: theme.radius
                text: root.refusal
                onClicked: root.close()
            }
            AccentButton { text: root.action; onClicked: root.accept() }
        }
        Shortcut { sequences: ["Return", "Enter"]; enabled: root.opened; onActivated: root.accept() }
    }
}
