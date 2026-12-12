// Typed enumeration parameter editor.
//
// Editing lifecycle follows the demo enum editor: editing starts at the
// actual user input (the popup opening, or a selection/navigation key
// press on the selector), capturing the rendered token then; the captured
// token is kept until activation commits it through devicePanel.write(),
// and bridge updates during the interaction never refresh it. Closing
// the popup without a choice, Escape, losing the connection/entry/
// writability, or a row identity change discards the interaction, and
// any delayed activation after cancellation is dropped instead of
// substituting the latest token. The shown selection always resyncs from
// the bridge (no optimistic readback).
import QtQuick
import QtQuick.Controls.Basic

Item {
    id: root

    property string scopeName: ""
    property string paramName: ""
    property string paramLabel: ""

    property var themeNow: devicePanel.theme ? devicePanel.theme : ({ colors: {}, metrics: {} })
    readonly property var themeMetrics: root.themeNow.metrics ? root.themeNow.metrics : ({})
    readonly property real fieldBoxHeight: root.themeMetrics.FIELD_CONTENT_HEIGHT
        + 2 * root.themeMetrics.CONTROL_BORDER_WIDTH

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
    property var choicesList: []

    property bool editing: false
    property bool comboReady: false
    property var capturedToken: undefined
    property var capturedValue: undefined

    // Replace the combo model only when the choice strings actually
    // change, so routine bridge updates never reset it mid-interaction.
    function refreshChoices() {
        var raw = root.entry && root.entry.choices ? root.entry.choices : [];
        var normalized = [];
        for (var i = 0; i < raw.length; ++i) {
            if (raw[i] !== undefined && raw[i] !== null)
                normalized.push(String(raw[i]));
        }
        if (normalized.join(",") !== root.choicesList.join(","))
            root.choicesList = normalized;
    }

    function syncIndex(force) {
        if (!root.comboReady)
            return;
        if (root.editing && !force)
            return;
        if (!devicePanel.connected || !root.entry || root.entry.available !== true
                || root.entry.exists !== true || root.entry.readable !== true) {
            if (combo.currentIndex !== -1)
                combo.currentIndex = -1;
            return;
        }
        var wanted = root.entry.value;
        for (var i = 0; i < root.choicesList.length; ++i) {
            if (String(root.choicesList[i]) === String(wanted)) {
                if (combo.currentIndex !== i)
                    combo.currentIndex = i;
                return;
            }
        }
        if (combo.currentIndex !== -1)
            combo.currentIndex = -1;
    }

    function beginEdit() {
        if (root.editing || !root.canEdit)
            return;
        root.capturedToken = root.entry ? root.entry.token : undefined;
        root.capturedValue = root.entry ? root.entry.value : undefined;
        root.editing = true;
    }

    function cancelEdit() {
        root.editing = false;
        root.capturedToken = undefined;
        root.capturedValue = undefined;
        root.syncIndex(true);
    }

    function commitSelection(index) {
        if (!root.editing) {
            root.syncIndex(true);
            return;
        }
        var chosen = root.choicesList[index];
        var token = root.capturedToken;
        var original = root.capturedValue;
        root.editing = false;
        root.capturedToken = undefined;
        root.capturedValue = undefined;
        if (chosen === undefined || String(chosen) === String(original)) {
            root.syncIndex(true);
            return;
        }
        devicePanel.write(root.scopeName, root.paramName, token, String(chosen));
        root.syncIndex(true);
    }

    function isSelectionKey(key) {
        return key === Qt.Key_Up || key === Qt.Key_Down
            || key === Qt.Key_PageUp || key === Qt.Key_PageDown
            || key === Qt.Key_Home || key === Qt.Key_End
            || key === Qt.Key_Return || key === Qt.Key_Enter
            || key === Qt.Key_Space;
    }

    onCanEditChanged: {
        if (!root.canEdit && root.editing)
            root.cancelEdit();
    }
    onEntryChanged: {
        root.refreshChoices();
        root.syncIndex(false);
    }
    onScopeNameChanged: root.cancelEdit()
    onParamNameChanged: root.cancelEdit()

    PanelComboBox {
        id: combo
        anchors.fill: parent
        model: root.choicesList
        displayText: currentIndex === -1 ? "—" : currentText
        enabled: root.canEdit
        Accessible.name: root.paramLabel
        Accessible.description: root.disabledReasonText
        ToolTip.visible: hovered && root.disabledReasonText.length > 0
        ToolTip.text: root.disabledReasonText

        onActivated: function (index) {
            root.commitSelection(index);
        }

        Keys.onPressed: function (event) {
            if (root.isSelectionKey(event.key)) {
                root.beginEdit();
                event.accepted = false;
            }
            if (event.key === Qt.Key_Escape && root.editing) {
                root.cancelEdit();
                event.accepted = false;
            }
        }

        Connections {
            target: combo.popup
            function onOpened() {
                root.beginEdit();
            }
            function onClosed() {
                if (root.editing)
                    root.cancelEdit();
            }
        }
    }

    Component.onCompleted: {
        root.comboReady = true;
        root.refreshChoices();
        root.syncIndex(true);
    }
}
