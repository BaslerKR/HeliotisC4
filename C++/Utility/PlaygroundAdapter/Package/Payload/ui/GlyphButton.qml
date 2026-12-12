// Compact icon-only toolbar glyph (16 DIP artwork in a 20 DIP box:
// 18 DIP compact content plus both control borders), matching the
// native DevicePanel compact QToolButton geometry. The glyph ink follows
// the native state rule: neutral at rest, hoverBorder on pointer hover,
// focusBorder while pressed or in the on state; keyboard focus draws the
// thin focus outline. Colors come from the host devicePanel.theme
// bridge (never the OS button role, whose Basic-style pairing renders
// dark-on-dark in this host).
import QtQuick
import QtQuick.Controls.Basic

Button {
    id: control

    property string glyphSource: ""
    property string hoverGlyphSource: ""
    property bool stateOn: false

    property var themeNow: devicePanel.theme ? devicePanel.theme : ({ colors: {}, metrics: {} })
    readonly property var themeColors: control.themeNow.colors ? control.themeNow.colors : ({})
    readonly property var themeMetrics: control.themeNow.metrics ? control.themeNow.metrics : ({})
    readonly property color ink: control.themeColors.text
    readonly property color surface: control.themeColors.surface
    readonly property color hoverInk: control.themeColors.hoverBorder
    readonly property color focusInk: control.themeColors.focusBorder
    readonly property color disabledInk: control.themeColors.disabledText
    readonly property real controlBorderWidth: control.themeMetrics.CONTROL_BORDER_WIDTH

    implicitWidth: 18 + 2 * control.controlBorderWidth
    implicitHeight: 18 + 2 * control.controlBorderWidth
    padding: 0
    icon.source: (control.hovered && control.hoverGlyphSource !== "")
                 ? control.hoverGlyphSource : control.glyphSource
    icon.width: 16
    icon.height: 16
    palette.button: control.surface
    palette.buttonText: !control.enabled ? control.disabledInk
        : (control.down ? control.focusInk
                        : (control.hovered ? control.hoverInk
                                           : (control.stateOn ? control.focusInk
                                                              : control.ink)))
    palette.window: control.surface
    palette.windowText: control.ink
    palette.base: control.surface
    palette.text: control.ink
    opacity: control.enabled ? 1.0 : 0.45

    background: Rectangle {
        color: "transparent"
        radius: 6
        border.width: control.controlBorderWidth
        border.color: (control.visualFocus && control.enabled)
                      ? control.focusInk : "transparent"
    }
}
