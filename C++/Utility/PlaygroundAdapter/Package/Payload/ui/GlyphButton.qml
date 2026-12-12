// Compact 18 DIP icon-only toolbar glyph (16 DIP artwork), matching the
// native DevicePanel compact QToolButton geometry. The glyph ink follows
// the native state rule: neutral at rest, hoverBorder on pointer hover,
// focusBorder while pressed or in the on state; keyboard focus draws the
// thin focus outline. Surface and text come from the host SystemPalette
// (base/window roles, never the OS button role, whose Basic-style pairing
// renders dark-on-dark in this host); the semantic ink constants below are
// the Resources factory palette values for the roles SystemPalette does
// not expose.
import QtQuick
import QtQuick.Controls.Basic

Button {
    id: control

    property string glyphSource: ""
    property string hoverGlyphSource: ""
    property bool stateOn: false

    readonly property color ink: sysPalette.text
    readonly property color hoverInk: "#8eafd1"
    readonly property color focusInk: "#15487f"
    readonly property color disabledInk: "#9b9b9a"

    SystemPalette {
        id: sysPalette
    }

    implicitWidth: 18
    implicitHeight: 18
    padding: 0
    icon.source: (control.hovered && control.hoverGlyphSource !== "")
                 ? control.hoverGlyphSource : control.glyphSource
    icon.width: 16
    icon.height: 16
    palette.button: sysPalette.base
    palette.buttonText: !control.enabled ? control.disabledInk
        : (control.down ? control.focusInk
                        : (control.hovered ? control.hoverInk
                                           : (control.stateOn ? control.focusInk
                                                              : control.ink)))
    palette.window: sysPalette.window
    palette.windowText: sysPalette.windowText
    palette.base: sysPalette.base
    palette.text: sysPalette.text
    opacity: control.enabled ? 1.0 : 0.45

    background: Rectangle {
        color: "transparent"
        radius: 6
        border.width: 1
        border.color: (control.visualFocus && control.enabled)
                      ? control.focusInk : "transparent"
    }
}
