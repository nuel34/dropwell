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
    // One more thing to say yes to, which starts as no.
    property string extra
    property string extraNote
    readonly property bool extraChosen: extra !== "" && box.checked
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
    onAboutToShow: { answered = false; box.checked = false; }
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
        CheckBox {
            id: box
            objectName: "extra"
            Layout.maximumWidth: 380
            Layout.leftMargin: -8
            visible: root.extra !== ""
            focusPolicy: Qt.NoFocus
            text: root.extra
        }
        Label {
            Layout.maximumWidth: 380
            Layout.topMargin: -12
            visible: root.extra !== "" && text !== ""
            wrapMode: Text.WrapAnywhere
            maximumLineCount: 6
            elide: Text.ElideRight
            textFormat: Text.PlainText
            opacity: 0.65
            font.pixelSize: 12
            text: root.extraNote
        }
        Shortcut { sequence: "Space"; enabled: root.opened && root.extra !== ""; onActivated: box.toggle() }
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
