// Typed boolean (toggle representation) parameter editor: the native
// 36x20 DIP switch artwork, copied into this package's assets.
//
// The press captures the rendered token and observed value; the release
// inside the switch (or a keyboard activation) commits the opposite
// value through devicePanel.write() with the captured token. The shown
// state always comes from the bridge entry (no optimistic shadow state):
// an invalid or unreadable value shows the mixed switch, and losing
// writability between press and release cancels the commit.
import QtQuick

Item {
    id: root

    property string scopeName: ""
    property string paramName: ""
    property string paramLabel: ""

    readonly property color focusInk: "#15487f"

    SystemPalette {
        id: sysPalette
    }

    implicitWidth: 36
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
    readonly property bool hasValue: devicePanel.connected && root.entry
        && root.entry.exists === true && root.entry.readable === true
        && root.entry.value !== undefined && root.entry.value !== null
    readonly property bool isChecked: root.hasValue
        && (root.entry.value === true || Number(root.entry.value) === 1)
    readonly property string faceSource: {
        var face = !root.hasValue ? "mixed" : (root.isChecked ? "on" : "off");
        if (!root.canEdit)
            face += "-disabled";
        else if (pressArea.containsMouse)
            face += "-hover";
        return "assets/switch-outline-" + face + ".svg";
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

    property bool pressCaptured: false
    property var capturedToken: undefined
    property var capturedChecked: undefined
    property string capturedKind: ""

    function capturePress() {
        if (!root.canEdit)
            return;
        root.capturedToken = root.entry ? root.entry.token : undefined;
        root.capturedChecked = root.isChecked;
        root.capturedKind = root.entry && root.entry.kind ? String(root.entry.kind) : "";
        root.pressCaptured = true;
    }

    function clearPress() {
        root.pressCaptured = false;
        root.capturedToken = undefined;
        root.capturedChecked = undefined;
        root.capturedKind = "";
    }

    function commitToggle() {
        if (!root.pressCaptured)
            return;
        var token = root.capturedToken;
        var wasChecked = root.capturedChecked;
        var kind = root.capturedKind;
        root.clearPress();
        if (!root.canEdit || token === undefined || wasChecked === undefined)
            return;
        var desired = !wasChecked;
        devicePanel.write(root.scopeName, root.paramName, token,
                          kind === "integer" ? (desired ? 1 : 0) : desired);
    }

    function isActivationKey(key) {
        return key === Qt.Key_Return || key === Qt.Key_Enter || key === Qt.Key_Space;
    }

    onCanEditChanged: {
        if (!root.canEdit)
            root.clearPress();
    }
    onScopeNameChanged: root.clearPress()
    onParamNameChanged: root.clearPress()

    Item {
        id: switchFace
        width: 36
        height: 20
        x: 0
        anchors.verticalCenter: parent.verticalCenter
        activeFocusOnTab: true
        Accessible.role: Accessible.Button
        Accessible.name: root.paramLabel
        Accessible.description: root.disabledReasonText
        Accessible.value: root.hasValue
            ? (root.isChecked ? qsTr("On") : qsTr("Off")) : qsTr("Unknown")

        Image {
            anchors.fill: parent
            source: root.faceSource
            sourceSize.width: 36
            sourceSize.height: 20
            smooth: true
        }

        Rectangle {
            anchors.fill: parent
            radius: 10
            color: "transparent"
            border.width: 1
            border.color: (switchFace.activeFocus && root.canEdit)
                          ? root.focusInk : "transparent"
        }

        MouseArea {
            id: pressArea
            anchors.fill: parent
            enabled: root.canEdit
            hoverEnabled: true
            onPressed: {
                switchFace.forceActiveFocus();
                root.capturePress();
            }
            onReleased: {
                if (pressArea.containsMouse)
                    root.commitToggle();
                else
                    root.clearPress();
            }
            onCanceled: root.clearPress()
        }

        Keys.onPressed: function (event) {
            if (root.isActivationKey(event.key) && root.canEdit) {
                root.capturePress();
                root.commitToggle();
                event.accepted = true;
            }
        }

    }
}
