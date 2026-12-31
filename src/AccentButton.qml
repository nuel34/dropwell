import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

Button {
    id: control
    highlighted: true
    focusPolicy: Qt.NoFocus
    Material.roundedScale: theme.radius
    // A highlighted button colors its caption by Material's own rule, which
    // can't be read on every accent.
    contentItem: Label {
        text: control.text
        textFormat: Text.PlainText
        font: control.font
        color: theme.accentForeground
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
    }
}
