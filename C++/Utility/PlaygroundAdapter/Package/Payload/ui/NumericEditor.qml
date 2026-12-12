// Typed numeric parameter editor for the Heliotis full panel.
//
// Editing lifecycle follows the host demo editors: editing starts at the
// first user text edit, which captures the rendered token and value; the
// captured pair is kept until commit and bridge updates during the edit
// never refresh it. Enter/Return, focus loss (editingFinished) and the
// spin arrows each commit at most once through devicePanel.write() with
// the captured token. Escape, losing the connection/entry/writability, or
// a row identity change discards the draft, and the visible value always
// comes back from the bridge (no optimistic readback). The unit suffix is
// part of the displayed text, as in the native spin box, and is stripped
// again before parsing. Display precision follows the native spin box:
// decimals derive from the float increment, otherwise two places.
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Item {
    id: root

    property string scopeName: ""
    property string paramName: ""
    property string paramLabel: ""
    property bool integerMode: true

    readonly property color ink: sysPalette.text
    readonly property color borderInk: "#d9d9d8"
    readonly property color hoverInk: "#8eafd1"
    readonly property color focusInk: "#15487f"
    readonly property color disabledInk: "#9b9b9a"

    SystemPalette {
        id: sysPalette
    }

    implicitHeight: 24

    property var entry: {
        devicePanel.parameters;
        var current = devicePanel.parameter(root.scopeName, root.paramName);
        return current ? current : {};
    }
    readonly property bool canEdit: devicePanel.connected
        && root.entry && root.entry.available === true
        && root.entry.exists === true && root.entry.readable === true
        && root.entry.writable === true
    readonly property string unitText: (root.entry && root.entry.unit)
        ? String(root.entry.unit) : ""
    readonly property bool showArrows: {
        if (!root.integerMode)
            return true;
        var values = [root.entry ? root.entry.minimum : undefined,
                      root.entry ? root.entry.maximum : undefined,
                      root.entry ? root.entry.value : undefined];
        for (var i = 0; i < values.length; ++i) {
            if (values[i] !== undefined && values[i] !== null
                    && Math.abs(Number(values[i])) > 2147483647)
                return false;
        }
        return true;
    }
    readonly property string displayText: {
        if (!devicePanel.connected || !root.entry || root.entry.available !== true
                || root.entry.exists !== true || root.entry.readable !== true
                || root.entry.value === undefined || root.entry.value === null)
            return "";
        var text = root.integerMode
            ? String(Math.trunc(Number(root.entry.value)))
            : Number(root.entry.value).toFixed(root.decimalPlaces());
        return root.unitText !== "" ? text + " " + root.unitText : text;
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

    function decimalPlaces() {
        var increment = root.entry ? root.entry.increment : undefined;
        if (increment === undefined || increment === null || Number(increment) <= 0)
            return 2;
        increment = Number(increment);
        for (var places = 0; places <= 6; ++places) {
            var scaled = increment * Math.pow(10, places);
            if (Math.abs(scaled - Math.round(scaled)) < 1e-9)
                return places;
        }
        return 2;
    }

    function parseDraft(text) {
        var trimmed = String(text).trim();
        if (root.unitText !== "" && trimmed.endsWith(root.unitText))
            trimmed = trimmed.slice(0, trimmed.length - root.unitText.length).trim();
        if (trimmed === "")
            return undefined;
        var parsed = Number(trimmed);
        if (isNaN(parsed) || !isFinite(parsed))
            return undefined;
        if (root.integerMode && Math.floor(parsed) !== parsed)
            return undefined;
        return root.integerMode ? Math.trunc(parsed) : parsed;
    }

    function stepAmount() {
        var increment = root.entry ? root.entry.increment : undefined;
        if (increment !== undefined && increment !== null && Number(increment) > 0)
            return Number(increment);
        return 1;
    }

    function clampValue(value) {
        if (root.entry && root.entry.minimum !== undefined && root.entry.minimum !== null)
            value = Math.max(value, Number(root.entry.minimum));
        if (root.entry && root.entry.maximum !== undefined && root.entry.maximum !== null)
            value = Math.min(value, Number(root.entry.maximum));
        return value;
    }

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

    function commitParsed(parsed, token, original) {
        root.editing = false;
        root.capturedToken = undefined;
        root.capturedValue = undefined;
        root.draftText = "";
        if (parsed === undefined || parsed === Number(original)) {
            root.refreshFieldText();
            return;
        }
        devicePanel.write(root.scopeName, root.paramName, token, parsed);
        root.refreshFieldText();
    }

    function commitCaptured() {
        if (!root.editing)
            return;
        var parsed = root.parseDraft(field.text);
        root.commitParsed(parsed, root.capturedToken, root.capturedValue);
    }

    function stepNow(sign) {
        if (!root.canEdit)
            return;
        var base;
        var token;
        var original;
        if (root.editing) {
            var parsedDraft = root.parseDraft(field.text);
            if (parsedDraft === undefined)
                return;
            base = parsedDraft;
            token = root.capturedToken;
            original = root.capturedValue;
        } else {
            if (!root.entry || root.entry.value === undefined || root.entry.value === null)
                return;
            base = Number(root.entry.value);
            token = root.entry.token;
            original = root.entry.value;
        }
        var stepped = root.clampValue(base + sign * root.stepAmount());
        if (root.integerMode)
            stepped = Math.trunc(stepped);
        else
            stepped = Number(stepped.toFixed(10));
        root.commitParsed(stepped, token, original);
    }

    onCanEditChanged: {
        if (!root.canEdit && root.editing)
            root.cancelEdit();
        upArrowCanvas.requestPaint();
        downArrowCanvas.requestPaint();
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
        palette.base: sysPalette.base
        palette.text: sysPalette.text
        palette.windowText: sysPalette.windowText
        palette.highlight: sysPalette.highlight
        palette.highlightedText: sysPalette.highlightedText
        color: enabled ? root.ink : root.disabledInk
        font.pixelSize: 12
        verticalAlignment: Text.AlignVCenter
        text: root.editing ? root.draftText : root.displayText
        enabled: root.canEdit
        selectByMouse: true
        rightPadding: root.showArrows ? 22 : 8
        Accessible.name: root.paramLabel
        Accessible.description: root.disabledReasonText
        ToolTip.visible: hovered && root.disabledReasonText.length > 0
        ToolTip.text: root.disabledReasonText

        background: Rectangle {
            color: field.enabled ? sysPalette.base : "#f7f7f7"
            radius: 8
            border.color: !field.enabled ? root.borderInk
                : (field.visualFocus ? root.focusInk
                                     : (field.hovered ? root.hoverInk : root.borderInk))
            border.width: 1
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
        Keys.onUpPressed: function (event) {
            if (root.showArrows) {
                root.stepNow(1);
                event.accepted = true;
            }
        }
        Keys.onDownPressed: function (event) {
            if (root.showArrows) {
                root.stepNow(-1);
                event.accepted = true;
            }
        }
    }

    Column {
        visible: root.showArrows
        anchors.right: parent.right
        anchors.rightMargin: 2
        anchors.verticalCenter: parent.verticalCenter
        spacing: 0

        Button {
            width: 16
            height: 11
            enabled: root.canEdit
            focusPolicy: Qt.NoFocus
            Accessible.name: root.paramLabel
            background: Item {}
            Canvas {
                id: upArrowCanvas
                anchors.centerIn: parent
                width: 16
                height: 11
                onPaint: {
                    var ctx = getContext("2d");
                    ctx.reset();
                    ctx.fillStyle = root.canEdit ? root.ink : root.disabledInk;
                    ctx.beginPath();
                    ctx.moveTo(4, 8);
                    ctx.lineTo(8, 3);
                    ctx.lineTo(12, 8);
                    ctx.closePath();
                    ctx.fill();
                }
            }
            onPressed: root.stepNow(1)
            onCanceled: {}
        }

        Button {
            width: 16
            height: 11
            enabled: root.canEdit
            focusPolicy: Qt.NoFocus
            Accessible.name: root.paramLabel
            background: Item {}
            Canvas {
                id: downArrowCanvas
                anchors.centerIn: parent
                width: 16
                height: 11
                onPaint: {
                    var ctx = getContext("2d");
                    ctx.reset();
                    ctx.fillStyle = root.canEdit ? root.ink : root.disabledInk;
                    ctx.beginPath();
                    ctx.moveTo(4, 3);
                    ctx.lineTo(12, 3);
                    ctx.lineTo(8, 8);
                    ctx.closePath();
                    ctx.fill();
                }
            }
            onPressed: root.stepNow(-1)
            onCanceled: {}
        }
    }
}
