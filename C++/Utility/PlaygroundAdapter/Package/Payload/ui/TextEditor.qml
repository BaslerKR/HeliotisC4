// Typed text parameter editor (string and file-path representations use
// the native plain line edit, not a file dialog).
//
// Editing lifecycle follows the demo editors: editing starts at the
// first user text edit, which captures the rendered token and value; the
// captured pair is kept until commit and bridge updates during the edit
// never refresh it. Enter/Return and focus loss (editingFinished) commit
// at most once through devicePanel.write() with the captured token.
// Escape, losing the connection/entry/writability, or a row identity
// change discards the draft, and the visible value always comes back
// from the bridge (no optimistic readback).
import QtQuick
import QtQuick.Controls.Basic

Item {
    id: root

    property string scopeName: ""
    property string paramName: ""
    property string paramLabel: ""

    property var themeNow: devicePanel.theme ? devicePanel.theme : ({ colors: {}, metrics: {} })
    readonly property var themeColors: root.themeNow.colors ? root.themeNow.colors : ({})
    readonly property var themeMetrics: root.themeNow.metrics ? root.themeNow.metrics : ({})
    readonly property string themeFontFamily: root.themeNow.fontFamily
        ? String(root.themeNow.fontFamily) : ""
    readonly property color ink: root.themeColors.text
    readonly property color surface: root.themeColors.surface
    readonly property color borderInk: root.themeColors.controlBorder
    readonly property color hoverInk: root.themeColors.hoverBorder
    readonly property color focusInk: root.themeColors.focusBorder
    readonly property color disabledInk: root.themeColors.disabledText
    readonly property color disabledSurfaceInk: root.themeColors.disabledSurface
    readonly property color selectionInk: root.themeColors.selection
    readonly property real controlBorderWidth: root.themeMetrics.CONTROL_BORDER_WIDTH
    readonly property real controlRadius: root.themeMetrics.CONTROL_RADIUS
    readonly property real fieldBoxHeight: root.themeMetrics.FIELD_CONTENT_HEIGHT
        + 2 * root.themeMetrics.CONTROL_BORDER_WIDTH
    readonly property real fontBodySize: root.themeMetrics.FONT_BODY

    implicitHeight: root.fieldBoxHeight

    property var entry: {
        devicePanel.parameters;
        var current = devicePanel.parameter(root.scopeName, root.paramName);
        return current ? current : {};
    }
    readonly property bool canEdit: devicePanel.connected
        && root.entry && root.entry.available === true
        && root.entry.exists === true && root.entry.readable === true
        && root.entry.writable === true
    readonly property string displayText: {
        if (!devicePanel.connected || !root.entry || root.entry.available !== true
                || root.entry.exists !== true || root.entry.readable !== true
                || root.entry.value === undefined || root.entry.value === null)
            return "";
        return String(root.entry.value);
    }
    readonly property string disabledReasonText: {
        if (root.canEdit || !root.entry)
            return "";
        var reason = root.entry.disabledReason ? String(root.entry.disabledReason) : "";
        if (reason === "")
            reason = (root.entry.available === true)
                ? qsTr("This feature is read-only.")
                : qsTr("This feature is unavailable.");
        return reason;
    }

    property bool editing: false
    property bool fieldReady: false
    property var capturedToken: undefined
    property var capturedValue: undefined
    property string draftText: ""

    function refreshFieldText() {
        if (!root.fieldReady)
            return;
        field.text = root.displayText;
    }

    function beginEdit(editedText) {
        if (root.editing || !root.canEdit)
            return;
        root.capturedToken = root.entry ? root.entry.token : undefined;
        root.capturedValue = root.entry ? root.entry.value : undefined;
        root.draftText = editedText;
        root.editing = true;
        field.text = editedText;
    }

    function cancelEdit() {
        root.editing = false;
        root.capturedToken = undefined;
        root.capturedValue = undefined;
        root.draftText = "";
        root.refreshFieldText();
    }

    function commitCaptured() {
        if (!root.editing)
            return;
        var committed = field.text;
        var token = root.capturedToken;
        var original = root.capturedValue;
        root.editing = false;
        root.capturedToken = undefined;
        root.capturedValue = undefined;
        root.draftText = "";
        if (committed === String(original)) {
            root.refreshFieldText();
            return;
        }
        devicePanel.write(root.scopeName, root.paramName, token, committed);
        root.refreshFieldText();
    }

    onCanEditChanged: {
        if (!root.canEdit && root.editing)
            root.cancelEdit();
    }
    onDisplayTextChanged: {
        if (!root.editing)
            root.refreshFieldText();
    }
    onScopeNameChanged: root.cancelEdit()
    onParamNameChanged: root.cancelEdit()

    Component.onCompleted: {
        root.fieldReady = true;
        root.refreshFieldText();
    }

    TextField {
        id: field
        anchors.fill: parent
        palette.base: root.surface
        palette.text: root.ink
        palette.windowText: root.ink
        palette.highlight: root.selectionInk
        palette.highlightedText: root.ink
        color: enabled ? root.ink : root.disabledInk
        font.pixelSize: root.fontBodySize
        font.family: root.themeFontFamily
        verticalAlignment: Text.AlignVCenter
        text: root.editing ? root.draftText : root.displayText
        enabled: root.canEdit
        selectByMouse: true
        leftPadding: root.themeMetrics.FIELD_TEXT_INSET + 2 * root.controlBorderWidth
        rightPadding: root.themeMetrics.FIELD_PADDING_X + root.controlBorderWidth
        topPadding: 2
        Accessible.name: root.paramLabel
        Accessible.description: root.disabledReasonText
        ToolTip.visible: hovered && root.disabledReasonText.length > 0
        ToolTip.text: root.disabledReasonText

        background: Rectangle {
            color: field.enabled ? root.surface : root.disabledSurfaceInk
            radius: root.controlRadius
            border.color: !field.enabled ? root.borderInk
                : (field.visualFocus ? root.focusInk
                                     : (field.hovered ? root.hoverInk : root.borderInk))
            border.width: root.controlBorderWidth
        }

        onTextEdited: {
            if (root.editing)
                root.draftText = text;
            else
                root.beginEdit(text);
        }
        onEditingFinished: {
            if (root.editing)
                root.commitCaptured();
        }

        Keys.onReturnPressed: function (event) {
            if (root.editing) {
                root.commitCaptured();
                event.accepted = true;
            }
        }
        Keys.onEnterPressed: function (event) {
            if (root.editing) {
                root.commitCaptured();
                event.accepted = true;
            }
        }
        Keys.onEscapePressed: function (event) {
            root.cancelEdit();
            event.accepted = true;
        }
    }
}
