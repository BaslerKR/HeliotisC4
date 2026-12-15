// Heliotis C4 full device panel (playgroundPanelContract 2, #910 Phase 4c).
//
// Thin package composition over the Host-owned standard panel: the
// bridge-aware layout, models and intents live in the linked
// Playground.DevicePanel 1.0 module (DevicePanelAdapter + SinglePanel);
// this file binds the container's `devicePanel` bridge, the package
// fallback title and the package-local glyphs for its two declared
// toolbar actions, and carries the one genuinely Heliotis-specific
// presentation as a `deviceSections` child: the outlined observation
// section of the approved V3 layout (telemetry in declaration order
// over the four-column indicator grid, stale values muted with their
// age, unknown showing no value). The generic observations strip is
// suppressed for this payload (`showObservations: false`); the
// declared Stage Init / Light toolbar glyphs render through the
// generic declared-actions row, with the Light switch offered only
// while the bridge reports it enabled from a fresh, available Boolean
// `action_state` observation and invoked through `invokeSwitchAction`
// with no desired-state argument. Prompts, faults, failures and
// active operations are Host safety-frame surfaces and are never
// rendered here; theme comes from Playground.UI, not the bridge.
import QtQuick
import QtQuick.Layouts
import Playground.DevicePanel 1.0
import Playground.UI as Ui

Item {
    id: root
    objectName: "devicePanelRoot"
    readonly property int playgroundPanelContract: 2

    readonly property var panelBridge: devicePanel
    readonly property var observationsNow: root.panelBridge && root.panelBridge.observations
        ? root.panelBridge.observations : ({})

    // --- observation section data (Heliotis V3 placement split) ---

    property int ageTick: 0
    Timer {
        interval: 1000
        running: true
        repeat: true
        onTriggered: root.ageTick++
    }

    function buildObsList(placement, preferred) {
        var result = [];
        var seen = {};
        var i;
        var id;
        var entry;
        for (i = 0; i < preferred.length; ++i) {
            id = preferred[i];
            entry = root.observationsNow ? root.observationsNow[id] : null;
            if (entry && entry.placement === placement) {
                result.push(entry);
                seen[id] = true;
            }
        }
        var keys = root.observationsNow ? Object.keys(root.observationsNow).sort() : [];
        for (i = 0; i < keys.length; ++i) {
            id = keys[i];
            entry = root.observationsNow[id];
            if (!seen[id] && entry && entry.placement === placement)
                result.push(entry);
        }
        return result;
    }

    readonly property var telemetryEntries: root.buildObsList(
        "telemetry", ["temperature", "position"])
    readonly property var indicatorEntries: root.buildObsList(
        "indicator", ["stage-initialized", "stage-motion", "frame-wait",
                      "recording-wait", "frame-active", "recording-active",
                      "streaming"])
    readonly property bool anyTelemetry: root.telemetryEntries.length > 0
    readonly property bool anyIndicator: root.indicatorEntries.length > 0

    function obsHasValue(entry) {
        return entry && entry.value !== undefined && entry.value !== null;
    }

    function obsText(entry) {
        if (!root.obsHasValue(entry))
            return qsTr("Unknown");
        var text;
        if (entry.kind === "integer")
            text = String(Math.trunc(Number(entry.value)));
        else if (entry.kind === "float") {
            text = Number(entry.value).toFixed(3);
            if (text.indexOf(".") >= 0) {
                while (text.endsWith("0"))
                    text = text.slice(0, -1);
                if (text.endsWith("."))
                    text = text.slice(0, -1);
            }
        } else if (entry.kind === "boolean")
            text = (entry.value === true || Number(entry.value) === 1)
                   ? qsTr("On") : qsTr("Off");
        else
            text = String(entry.value);
        if (entry.unit)
            text += " " + String(entry.unit);
        return text;
    }

    function obsDetail(entry) {
        if (!entry)
            return "";
        if (entry.detail)
            return String(entry.detail);
        var detail = entry.label ? String(entry.label) : "";
        if (entry.source)
            detail += (detail !== "" ? "\n" : "") + String(entry.source);
        return detail;
    }

    function indicatorWord(entry) {
        if (!entry)
            return qsTr("Unknown");
        if (entry.quality === "unknown")
            return qsTr("Unknown");
        var word = entry.stateLabel ? String(entry.stateLabel) : "";
        if (word === "") {
            if (entry.kind === "boolean" && root.obsHasValue(entry))
                word = (entry.value === true || Number(entry.value) === 1)
                       ? qsTr("On") : qsTr("Off");
            else
                word = qsTr("Unknown");
        }
        return word;
    }

    function dotStyle(entry) {
        if (!entry || entry.quality !== "fresh" || entry.available !== true)
            return ["transparent", Ui.Theme.colors.border];
        var active = entry.kind === "boolean"
            ? (entry.value === true || Number(entry.value) === 1) : true;
        if (entry.tone === "positive")
            return active ? [Ui.Theme.colors.success, Ui.Theme.colors.success]
                          : [Ui.Theme.colors.secondaryText,
                             Ui.Theme.colors.secondaryText];
        if (entry.tone === "attention")
            return [Ui.Theme.colors.warning, Ui.Theme.colors.warning];
        return active ? [Ui.Theme.colors.selectionAccent,
                         Ui.Theme.colors.selectionAccent]
                      : [Ui.Theme.colors.secondaryText,
                         Ui.Theme.colors.secondaryText];
    }

    function ageInfo() {
        root.ageTick;
        var anyValue = false;
        var anyStale = false;
        var observed = 0;
        var all = root.telemetryEntries.concat(root.indicatorEntries);
        for (var i = 0; i < all.length; ++i) {
            var entry = all[i];
            if (entry && entry.observedMsec > 0)
                observed = Number(entry.observedMsec);
            if (root.obsHasValue(entry))
                anyValue = true;
            if (entry && entry.quality === "stale")
                anyStale = true;
        }
        var ageSeconds = observed > 0
            ? Math.max(0, Math.floor((Date.now() - observed) / 1000)) : 0;
        return {
            text: !anyValue ? qsTr("Unknown")
                : (anyStale ? qsTr("Last %1 s").arg(ageSeconds)
                            : qsTr("%1 s").arg(ageSeconds)),
            tip: anyStale ? qsTr("Last observed sample; not current device state")
                          : qsTr("Observation sample age")
        };
    }

    SinglePanel {
        anchors.fill: parent
        bridge: root.panelBridge
        fallbackTitle: qsTr("Heliotis C4")
        showObservations: false
        declaredActionGlyphs: ({
            "stage-init": Qt.resolvedUrl("assets/stage-init-48.png").toString(),
            "light": Qt.resolvedUrl("assets/light-48.png").toString()
        })

        // Outlined observation section (approved V3 layout): telemetry
        // row over the four-column indicator grid, in declaration order.
        Rectangle {
            objectName: "DevicePanelObservations"
            visible: root.anyTelemetry || root.anyIndicator
            color: Ui.Theme.colors.surface
            radius: Ui.Theme.metrics["TREE_FRAME_RADIUS"]
            border.width: Ui.Theme.metrics["TREE_FRAME_BORDER_WIDTH"]
            border.color: Ui.Theme.colors.border
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            implicitHeight: obsColumn.implicitHeight

            ColumnLayout {
                id: obsColumn
                anchors.fill: parent
                spacing: 0

                Item {
                    objectName: "DevicePanelTelemetry"
                    visible: root.anyTelemetry || root.anyIndicator
                    Layout.fillWidth: true
                    Layout.minimumHeight: 29
                    Layout.preferredHeight: 29

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 7
                        anchors.rightMargin: 7
                        spacing: 7

                        Repeater {
                            model: root.telemetryEntries

                            RowLayout {
                                spacing: 4
                                Layout.alignment: Qt.AlignVCenter

                                Rectangle {
                                    visible: index > 0
                                    Layout.preferredWidth: 1
                                    Layout.preferredHeight: 16
                                    Layout.alignment: Qt.AlignVCenter
                                    color: Ui.Theme.colors.border
                                }

                                Image {
                                    objectName: "DevicePanelTelemetryIcon_" + modelData.id
                                    visible: modelData.id === "temperature"
                                    source: "assets/thermometer-48.png"
                                    sourceSize.width: 14
                                    sourceSize.height: 14
                                    width: 14
                                    height: 14
                                    Layout.alignment: Qt.AlignVCenter
                                    Accessible.name: modelData.label ? String(modelData.label) : ""
                                }

                                Ui.Label {
                                    objectName: "DevicePanelTelemetryName_" + modelData.id
                                    visible: !(modelData.id === "temperature"
                                               && (!modelData.compactLabel
                                                   || String(modelData.compactLabel) === ""))
                                    text: modelData.compactLabel ? String(modelData.compactLabel)
                                          : (modelData.label ? String(modelData.label)
                                                             : String(modelData.id))
                                    inkRole: "secondaryText"
                                    Accessible.name: modelData.label ? String(modelData.label) : ""
                                    Layout.alignment: Qt.AlignVCenter
                                }

                                Ui.Label {
                                    objectName: "DevicePanelTelemetry_" + modelData.id
                                    text: root.obsText(modelData)
                                    inkRole: modelData.quality === "stale"
                                        ? "disabledText" : "secondaryText"
                                    Accessible.name: modelData.label ? String(modelData.label) : ""
                                    Accessible.description: root.obsDetail(modelData)
                                    Layout.alignment: Qt.AlignVCenter
                                }
                            }
                        }

                        Item {
                            Layout.fillWidth: true
                        }

                        Ui.Label {
                            objectName: "DevicePanelObservationAge"
                            readonly property var observationAge: root.ageInfo()
                            text: observationAge.text
                            inkRole: "secondaryText"
                            sizeRole: "compact"
                            Accessible.name: qsTr("Sample age")
                            Accessible.description: observationAge.tip
                            Layout.alignment: Qt.AlignVCenter
                        }
                    }
                }

                Ui.Separator {
                    objectName: "DevicePanelObservationSeparator"
                    visible: root.anyTelemetry && root.anyIndicator
                    Layout.fillWidth: true
                }

                Item {
                    objectName: "DevicePanelIndicators"
                    visible: root.anyIndicator
                    Layout.fillWidth: true
                    implicitHeight: indicatorGrid.implicitHeight + 8

                    GridLayout {
                        id: indicatorGrid
                        anchors.fill: parent
                        anchors.leftMargin: 6
                        anchors.rightMargin: 6
                        anchors.topMargin: 4
                        anchors.bottomMargin: 4
                        columns: root.width >= 280 ? 4 : 2
                        columnSpacing: 6
                        rowSpacing: 5

                        Repeater {
                            model: root.indicatorEntries

                            Item {
                                objectName: "DevicePanelIndicator_" + modelData.id
                                Layout.fillWidth: true
                                implicitHeight: 34.5

                                ColumnLayout {
                                    anchors.fill: parent
                                    anchors.topMargin: 3
                                    anchors.bottomMargin: 4
                                    spacing: 3

                                    Ui.Label {
                                        objectName: "DevicePanelIndicatorLabel_" + modelData.id
                                        text: modelData.compactLabel ? String(modelData.compactLabel)
                                              : (modelData.label ? String(modelData.label)
                                                                 : String(modelData.id))
                                        inkRole: "secondaryText"
                                        sizeRole: "compact"
                                        elide: Text.ElideRight
                                        Accessible.name: modelData.label ? String(modelData.label) : ""
                                        Accessible.description: root.obsDetail(modelData)
                                        Layout.fillWidth: true
                                    }

                                    RowLayout {
                                        spacing: 5
                                        Layout.fillWidth: true

                                        Rectangle {
                                            objectName: "DevicePanelIndicatorDot_" + modelData.id
                                            visible: modelData.quality !== "unknown"
                                            width: 7
                                            height: 7
                                            radius: 3
                                            readonly property var indicatorStyle: root.dotStyle(modelData)
                                            color: indicatorStyle[0]
                                            border.width: 1
                                            border.color: indicatorStyle[1]
                                            Layout.alignment: Qt.AlignVCenter
                                        }

                                        Ui.Label {
                                            objectName: "DevicePanelIndicatorState_" + modelData.id
                                            text: root.indicatorWord(modelData)
                                            inkRole: modelData.quality === "stale"
                                                ? "disabledText" : "secondaryText"
                                            sizeRole: "compact"
                                            emphasis: modelData.quality !== "unknown"
                                            Accessible.name: modelData.label ? String(modelData.label) : ""
                                            Accessible.description: root.obsDetail(modelData)
                                            Layout.fillWidth: true
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
