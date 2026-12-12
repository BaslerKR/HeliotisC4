// Shared panel combo box at the native 24 DIP control height with an
// 8 DIP control radius. Its face is painted from the paired SystemPalette
// base/text roles instead of the host control palette's OS button
// surface; the popup palette stays on the same system roles and the Basic
// drop arrow is recoloured through the dark role pinned to the text role
// so it remains readable on the base face. Hover and open/focus show the
// hover/focus border inks (Resources factory values); the whole control
// dims while disabled.
import QtQuick
import QtQuick.Controls.Basic

ComboBox {
    id: control

    readonly property color ink: sysPalette.text
    readonly property color borderInk: "#d9d9d8"
    readonly property color hoverInk: "#8eafd1"
    readonly property color focusInk: "#15487f"

    SystemPalette {
        id: sysPalette
    }

    implicitHeight: 24
    palette.button: sysPalette.base
    palette.buttonText: sysPalette.text
    palette.base: sysPalette.base
    palette.text: sysPalette.text
    palette.windowText: sysPalette.windowText
    palette.window: sysPalette.window
    palette.highlight: sysPalette.highlight
    palette.highlightedText: sysPalette.highlightedText
    palette.mid: sysPalette.mid
    palette.dark: sysPalette.text
    opacity: enabled ? 1.0 : 0.45

    background: Rectangle {
        implicitWidth: 120
        implicitHeight: 24
        color: sysPalette.base
        radius: 8
        border.color: (((control.popup && control.popup.visible) || control.visualFocus)
                       ? control.focusInk
                       : (control.hovered ? control.hoverInk : control.borderInk))
        border.width: 1
    }
}
