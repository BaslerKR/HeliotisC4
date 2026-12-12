// Shared panel combo box at the native field height
// (FIELD_CONTENT_HEIGHT plus the control border) with the control
// radius and a single small down chevron, as in the native combo box.
// Colors, fonts and metrics come from the host devicePanel.theme
// bridge; the popup palette stays on the same theme roles. Hover and
// open/focus show the hover/focus border inks; the whole control dims
// while disabled.
import QtQuick
import QtQuick.Controls.Basic

ComboBox {
    id: control

    property var themeNow: devicePanel.theme ? devicePanel.theme : ({ colors: {}, metrics: {} })
    readonly property var themeColors: control.themeNow.colors ? control.themeNow.colors : ({})
    readonly property var themeMetrics: control.themeNow.metrics ? control.themeNow.metrics : ({})
    readonly property color ink: control.themeColors.text
    readonly property color surface: control.themeColors.surface
    readonly property color borderInk: control.themeColors.controlBorder
    readonly property color hoverInk: control.themeColors.hoverBorder
    readonly property color focusInk: control.themeColors.focusBorder
    readonly property color selectionInk: control.themeColors.selection
    readonly property color disabledSurfaceInk: control.themeColors.disabledSurface
    readonly property color disabledInk: control.themeColors.disabledText
    readonly property real controlBorderWidth: control.themeMetrics.CONTROL_BORDER_WIDTH
    readonly property real controlRadius: control.themeMetrics.CONTROL_RADIUS
    readonly property real fieldBoxHeight: control.themeMetrics.FIELD_CONTENT_HEIGHT
        + 2 * control.themeMetrics.CONTROL_BORDER_WIDTH

    implicitHeight: control.fieldBoxHeight
    font.pixelSize: control.themeMetrics.FONT_BODY
    font.family: control.themeNow.fontFamily ? String(control.themeNow.fontFamily) : ""
    leftPadding: control.themeMetrics.FIELD_TEXT_INSET + 2 * control.controlBorderWidth
    rightPadding: 14
    palette.button: control.surface
    palette.buttonText: control.ink
    palette.base: control.surface
    palette.text: control.ink
    palette.windowText: control.ink
    palette.window: control.surface
    palette.highlight: control.selectionInk
    palette.highlightedText: control.ink
    palette.mid: control.themeColors.border
    palette.dark: control.ink
    opacity: enabled ? 1.0 : 0.45

    background: Rectangle {
        implicitWidth: 120
        implicitHeight: control.fieldBoxHeight
        color: control.enabled ? control.surface : control.disabledSurfaceInk
        radius: control.controlRadius
        border.color: (((control.popup && control.popup.visible) || control.visualFocus)
                       ? control.focusInk
                       : (control.hovered ? control.hoverInk : control.borderInk))
        border.width: control.controlBorderWidth
    }

    contentItem: Text {
        text: control.displayText
        font: control.font
        color: control.enabled ? control.ink : control.disabledInk
        elide: Text.ElideRight
        horizontalAlignment: Text.AlignLeft
        verticalAlignment: Text.AlignVCenter
    }

    indicator: Image {
        width: control.themeMetrics.INDICATOR_WIDTH
        height: control.themeMetrics.INDICATOR_HEIGHT
        anchors.right: parent.right
        anchors.rightMargin: 7
        anchors.verticalCenter: parent.verticalCenter
        source: !control.enabled ? "assets/chevron-down-disabled.svg"
            : ((control.popup && control.popup.visible)
               ? "assets/chevron-down-blue.svg"
               : (control.hovered ? "assets/chevron-down-hover.svg"
                                  : "assets/chevron-down-neutral.svg"))
        sourceSize.width: control.themeMetrics.INDICATOR_WIDTH
        sourceSize.height: control.themeMetrics.INDICATOR_HEIGHT
    }
}
