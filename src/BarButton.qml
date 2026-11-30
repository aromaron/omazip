import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// A button for the bar at the bottom of the window. A highlighted Material
// button colors its caption by Material's own rule, which can't be read on
// every accent, so the caption is drawn here in the theme's color for it.
Button {
    id: control
    Material.roundedScale: theme.radius
    focusPolicy: Qt.NoFocus
    contentItem: Label {
        text: control.text
        font: control.font
        color: control.highlighted ? theme.accentForeground : theme.foreground
        opacity: control.enabled ? 1 : 0.5
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
}
