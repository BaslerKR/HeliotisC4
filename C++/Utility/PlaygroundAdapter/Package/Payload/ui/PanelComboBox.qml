// Shared panel combo box at the native 24 DIP control height with an
// 8 DIP control radius and a single small down arrow, as in the native
// combo box. Its face is painted from the paired SystemPalette
// base/text roles instead of the host control palette's OS button
// surface; the popup palette stays on the same system roles. Hover and
// open/focus show the hover/focus border inks (Resources factory
// values); the whole control dims while disabled.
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
    font.pixelSize: 12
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
        color: control.enabled ? sysPalette.base : "#f7f7f7"
        radius: 8
        border.color: (((control.popup && control.popup.visible) || control.visualFocus)
                       ? control.focusInk
                       : (control.hovered ? control.hoverInk : control.borderInk))
        border.width: 1
    }

    indicator: Canvas {
        implicitWidth: 10
        implicitHeight: 6
        anchors.right: parent.right
        anchors.rightMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        onPaint: {
            var ctx = getContext("2d");
            ctx.reset();
            ctx.fillStyle = control.enabled ? control.ink : "#9b9b9a";
            ctx.beginPath();
            ctx.moveTo(0, 0);
            ctx.lineTo(10, 0);
            ctx.lineTo(5, 6);
            ctx.closePath();
            ctx.fill();
        }
        Connections {
            target: control
            function onEnabledChanged() {
                parent.requestPaint();
            }
        }
    }
}
