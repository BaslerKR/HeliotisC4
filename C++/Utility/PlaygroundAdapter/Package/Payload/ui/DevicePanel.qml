// Heliotis C4 full device panel (playgroundPanelContract 2).
//
// This is the plugin-owned QML port of the approved #884 V3 DevicePanel
// layout, not a redesign: compact package title, target selector with the
// re-discover/connect/single/live glyph group, the separator, then the
// stage-init and light toolbar glyphs; the outlined observation frame
// (thermometer/position telemetry over the compact status indicators);
// the feature/value category tree in the 10 DIP radius scope card with
// search and favorites; and the native bottom counter strip. All device
// data and intents go through the public host `devicePanel` bridge only:
// lifecycle via request() with the press-captured controls token,
// parameters via write() with the token captured when editing starts,
// command rows via execute(scope, name, token) when the entry is
// executable, stage-init via invokeAction("stage-init", token), and the
// light switch via its dedicated invokeSwitchAction("light", token)
// path, offered only while the action is a switch backed by a fresh,
// available boolean light observation (no desired argument in either
// case - the bridge reads the authoritative state). Favorites go
// through setFavorite(). Prompts,
// faults and in-progress operations stay with the host native fallback,
// which replaces this surface while they are active.
//
// Geometry follows the native panel and its Resources theme: content-v3
// body insets 8/12 DIP with 8 DIP row spacing, 24 DIP control height,
// 10 DIP card/frame radius, 26 DIP tree rows in a 60/40 Feature/Value
// split, a 29 DIP telemetry row, a 1 DIP separator and a 28 DIP search
// strip. Colors, fonts and shared metric tokens come from the host
// devicePanel.theme bridge (Resources palette roles and active QSS
// metrics, never the OS button role); plugin-specific V3 geometry
// (columns, rows, separators) stays local.
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Rectangle {
    id: root

    objectName: "DevicePanel"
    readonly property int playgroundPanelContract: 2
    color: root.surface

    property var themeNow: devicePanel.theme ? devicePanel.theme : ({ colors: {}, metrics: {} })
    readonly property var themeColors: root.themeNow.colors ? root.themeNow.colors : ({})
    readonly property var themeMetrics: root.themeNow.metrics ? root.themeNow.metrics : ({})
    readonly property string themeFontFamily: root.themeNow.fontFamily
        ? String(root.themeNow.fontFamily) : ""

    readonly property color ink: root.themeColors.text
    readonly property color surface: root.themeColors.surface
    readonly property color secondaryInk: root.themeColors.secondaryText
    readonly property color borderInk: root.themeColors.border
    readonly property color controlBorderInk: root.themeColors.controlBorder
    readonly property color hoverInk: root.themeColors.hoverBorder
    readonly property color focusInk: root.themeColors.focusBorder
    readonly property color selectionAccentInk: root.themeColors.selectionAccent
    readonly property color selectionInk: root.themeColors.selection
    readonly property color successInk: root.themeColors.success
    readonly property color warningInk: root.themeColors.warning
    readonly property color errorInk: root.themeColors.error
    readonly property color disabledInk: root.themeColors.disabledText
    readonly property color disabledSurfaceInk: root.themeColors.disabledSurface

    readonly property real controlBorderWidth: root.themeMetrics.CONTROL_BORDER_WIDTH
    readonly property real controlRadius: root.themeMetrics.CONTROL_RADIUS
    readonly property real fieldBoxHeight: root.themeMetrics.FIELD_CONTENT_HEIGHT
        + 2 * root.themeMetrics.CONTROL_BORDER_WIDTH
    readonly property real controlBoxHeight: root.themeMetrics.CONTROL_HEIGHT
    readonly property real treeFrameRadius: root.themeMetrics.TREE_FRAME_RADIUS
    readonly property real treeFrameBorderWidth: root.themeMetrics.TREE_FRAME_BORDER_WIDTH
    readonly property real disclosureIconSize: root.themeMetrics.DISCLOSURE_ICON_SIZE
    readonly property real searchInsetX: root.themeMetrics.LAYOUT_SEARCH_INSET_X
    readonly property real fontBodySize: root.themeMetrics.FONT_BODY
    readonly property real fontCaptionSize: root.themeMetrics.FONT_CAPTION
    readonly property real fontCompactSize: root.themeMetrics.FONT_COMPACT
    readonly property real fontTitleSize: root.themeMetrics.FONT_TITLE
    readonly property real spaceRow: root.themeMetrics.SPACE_ROW
    readonly property real spaceTight: root.themeMetrics.SPACE_TIGHT

    property var controlsNow: devicePanel.controls ? devicePanel.controls : {}
    property var observationsNow: devicePanel.observations ? devicePanel.observations : {}
    property var actionsNow: devicePanel.actions ? devicePanel.actions : {}
    property var parametersNow: devicePanel.parameters ? devicePanel.parameters : {}

    readonly property var targetsList: (root.controlsNow && root.controlsNow.targets)
                                        ? root.controlsNow.targets : []
    readonly property bool isLive: root.controlsNow ? root.controlsNow.live === true : false
    readonly property var stageInitAction: root.actionsNow ? (root.actionsNow["stage-init"] || null) : null
    readonly property var lightAction: root.actionsNow ? (root.actionsNow["light"] || null) : null
    readonly property var lightObs: root.observationsNow ? (root.observationsNow["light"] || null) : null
    readonly property bool lightSwitchReady: root.lightAction !== null
        && root.lightAction.isSwitch === true
        && root.lightObs !== null && root.lightObs.kind === "boolean"
        && root.lightObs.quality === "fresh" && root.lightObs.available === true
    readonly property bool lightEnabled: root.lightSwitchReady
        && root.lightAction.enabled === true

    property string selectedTargetId: devicePanel.selectedTargetId ? String(devicePanel.selectedTargetId) : ""
    property bool targetEditing: false
    property bool selectorReady: false
    property var capturedTargetToken: undefined

    property int ageTick: 0
    Timer {
        interval: 1000
        running: true
        repeat: true
        onTriggered: root.ageTick++
    }

    // --- bridge helpers -------------------------------------------------

    function flag(name) {
        return root.controlsNow ? root.controlsNow[name] === true : false;
    }

    function isActivationKey(key) {
        return key === Qt.Key_Return || key === Qt.Key_Enter || key === Qt.Key_Space;
    }

    function isSelectionKey(key) {
        return key === Qt.Key_Up || key === Qt.Key_Down
            || key === Qt.Key_PageUp || key === Qt.Key_PageDown
            || key === Qt.Key_Home || key === Qt.Key_End
            || root.isActivationKey(key);
    }

    // --- lifecycle press capture (demo lifecycle) ------------------------

    function capturePress(button, action) {
        var controls = root.controlsNow;
        button.pressToken = controls ? controls.token : undefined;
        button.pressTargetId = devicePanel.selectedTargetId;
        button.pressAction = action;
        button.pressCaptured = true;
    }

    function clearPress(button) {
        if (button.pressCaptured === undefined)
            return;
        button.pressCaptured = false;
        button.pressToken = undefined;
        if ("pressTargetId" in button)
            button.pressTargetId = "";
        if ("pressAction" in button)
            button.pressAction = "";
        if ("pressActionId" in button)
            button.pressActionId = "";
    }

    function executePress(button) {
        if (!button.pressCaptured)
            return;
        var action = button.pressAction;
        var token = button.pressToken;
        var identity = button.pressTargetId;
        root.clearPress(button);
        devicePanel.request(action, token, identity);
    }

    function captureActionPress(button, actionId) {
        var entry = root.actionsNow ? root.actionsNow[actionId] : null;
        button.pressToken = entry ? entry.token : undefined;
        button.pressActionId = actionId;
        button.pressCaptured = true;
    }

    function executeActionPress(button) {
        if (!button.pressCaptured)
            return;
        var actionId = button.pressActionId;
        var token = button.pressToken;
        root.clearPress(button);
        if (actionId === "stage-init" && devicePanel.invokeAction)
            devicePanel.invokeAction("stage-init", token);
    }

    function executeSwitchPress(button) {
        if (!button.pressCaptured)
            return;
        var actionId = button.pressActionId;
        var token = button.pressToken;
        root.clearPress(button);
        if (actionId === "light" && root.lightSwitchReady && devicePanel.invokeSwitchAction)
            devicePanel.invokeSwitchAction("light", token);
    }

    // --- target selector sync ---------------------------------------------

    function syncTargetIndex() {
        if (!root.selectorReady || root.targetEditing)
            return;
        for (var i = 0; i < root.targetsList.length; ++i) {
            var target = root.targetsList[i];
            if (target && String(target.id) === String(root.selectedTargetId)) {
                if (targetCombo.currentIndex !== i)
                    targetCombo.currentIndex = i;
                return;
            }
        }
        if (targetCombo.currentIndex !== -1)
            targetCombo.currentIndex = -1;
    }

    function beginTargetEdit() {
        if (root.targetEditing)
            return;
        var controls = root.controlsNow;
        root.capturedTargetToken = controls ? controls.token : undefined;
        root.targetEditing = true;
    }

    function cancelTargetEdit() {
        root.targetEditing = false;
        root.capturedTargetToken = undefined;
        root.syncTargetIndex();
    }

    function commitTargetSelection(index) {
        if (!root.targetEditing) {
            root.syncTargetIndex();
            return;
        }
        var chosen = root.targetsList[index];
        var token = root.capturedTargetToken;
        root.targetEditing = false;
        root.capturedTargetToken = undefined;
        if (!chosen || chosen.id === undefined) {
            root.syncTargetIndex();
            return;
        }
        devicePanel.request("select", token, chosen.id);
        root.syncTargetIndex();
    }

    onSelectedTargetIdChanged: root.syncTargetIndex()
    onTargetsListChanged: root.syncTargetIndex()

    // --- observations ------------------------------------------------------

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

    function dotFill(entry) {
        var style = root.dotStyle(entry);
        return style[0];
    }

    function dotBorder(entry) {
        var style = root.dotStyle(entry);
        return style[1];
    }

    function dotStyle(entry) {
        if (!entry || entry.quality !== "fresh" || entry.available !== true)
            return ["transparent", root.borderInk];
        var active = entry.kind === "boolean"
            ? (entry.value === true || Number(entry.value) === 1) : true;
        if (entry.tone === "positive")
            return active ? [root.successInk, root.successInk]
                          : [root.secondaryInk, root.secondaryInk];
        if (entry.tone === "attention")
            return [root.warningInk, root.warningInk];
        return active ? [root.focusInk, root.focusInk]
                      : [root.secondaryInk, root.secondaryInk];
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

    // --- parameters / scope tree -------------------------------------------

    property var scopeNames: []
    property string currentScope: ""
    property var flatRows: []
    property string structureSignature: ""
    property string searchText: ""
    property bool favoritesOnly: false
    property var collapsedCategories: ({})
    property var scopeViewState: ({})
    property int matchCount: 0
    property int totalCount: 0
    readonly property bool filtering: root.searchText.trim() !== "" || root.favoritesOnly

    function entryFor(scope, name) {
        var byScope = root.parametersNow ? root.parametersNow[scope] : null;
        if (!byScope)
            return {};
        var entry = byScope[name];
        return entry ? entry : {};
    }

    function disabledReasonFor(entry) {
        if (!entry || entry.available === true
                && (entry.writable === true || entry.executable === true))
            return "";
        var reason = entry.disabledReason ? String(entry.disabledReason) : "";
        if (reason === "")
            reason = entry.available === true
                     ? qsTr("This feature is read-only.")
                     : qsTr("This feature is unavailable.");
        return reason;
    }

    function editorKindFor(entry) {
        var kind = entry && entry.kind ? String(entry.kind) : "string";
        var representation = entry && entry.representation
                             ? String(entry.representation) : "automatic";
        if (kind === "command")
            return "command";
        if (representation === "toggle" || kind === "boolean")
            return "toggle";
        if (representation === "choice" || kind === "enumeration")
            return "choice";
        if (representation === "text" || representation === "file-path" || kind === "string")
            return "text";
        return "numeric";
    }

    function syncScopes() {
        var names = root.parametersNow ? Object.keys(root.parametersNow).sort() : [];
        var changed = names.join("|") !== root.scopeNames.join("|");
        root.scopeNames = names;
        if (names.length === 0) {
            root.currentScope = "";
        } else if (names.indexOf(root.currentScope) < 0) {
            root.currentScope = names[0];
            root.searchText = "";
            root.favoritesOnly = false;
            root.collapsedCategories = ({});
            root.syncSearchField();
        }
        return changed;
    }

    function computeSignature(scope) {
        var byName = root.parametersNow ? root.parametersNow[scope] : null;
        var parts = [scope];
        if (byName) {
            var names = Object.keys(byName).sort();
            for (var i = 0; i < names.length; ++i) {
                var entry = byName[names[i]];
                var path = entry && entry.categoryPath ? entry.categoryPath : [];
                parts.push(names[i] + "\x1f" + (entry.label ? String(entry.label) : "")
                    + "\x1f" + path.join("/")
                    + "\x1f" + (entry.kind ? String(entry.kind) : "")
                    + "\x1f" + (entry.representation ? String(entry.representation) : "")
                    + "\x1f" + (entry.unit ? String(entry.unit) : "")
                    + "\x1f" + (entry.order !== undefined && entry.order !== null
                                ? String(entry.order) : ""));
            }
        }
        return parts.join("\x1e");
    }

    function buildFlatRowsOnly() {
        var scope = root.currentScope;
        root.matchCount = 0;
        root.totalCount = 0;
        if (scope === "" || scope === null || scope === undefined) {
            root.flatRows = [];
            return;
        }
        var byName = root.parametersNow ? root.parametersNow[scope] : null;
        if (!byName) {
            root.flatRows = [];
            return;
        }
        var names = Object.keys(byName);
        // Preserve the model order carried by entry.order; the label/name
        // tie-break only applies when order is absent or equal.
        names.sort(function (a, b) {
            var entryA = byName[a];
            var entryB = byName[b];
            var orderA = entryA && entryA.order !== undefined && entryA.order !== null
                         ? Number(entryA.order) : null;
            var orderB = entryB && entryB.order !== undefined && entryB.order !== null
                         ? Number(entryB.order) : null;
            if (orderA !== null && orderB !== null && orderA !== orderB)
                return orderA < orderB ? -1 : 1;
            if (orderA !== null && orderB === null)
                return -1;
            if (orderA === null && orderB !== null)
                return 1;
            var la = String(byName[a].label || a);
            var lb = String(byName[b].label || b);
            if (la < lb)
                return -1;
            if (la > lb)
                return 1;
            return a < b ? -1 : (a > b ? 1 : 0);
        });

        var treeRoot = { label: "", path: [], children: [] };
        var categories = {};
        function categoryNode(path) {
            var key = JSON.stringify(path);
            var node = categories[key];
            if (node)
                return node;
            node = { label: path[path.length - 1], path: path.slice(), children: [] };
            categories[key] = node;
            var parent = path.length > 1 ? categoryNode(path.slice(0, -1)) : treeRoot;
            parent.children.push(node);
            return node;
        }

        var i;
        for (i = 0; i < names.length; ++i) {
            var entry = byName[names[i]];
            var rawPath = entry && entry.categoryPath ? entry.categoryPath : [];
            var path = [];
            for (var p = 0; p < rawPath.length; ++p)
                path.push(String(rawPath[p]));
            var parentNode = path.length > 0 ? categoryNode(path) : treeRoot;
            parentNode.children.push({
                isRow: true,
                name: names[i],
                label: entry && entry.label ? String(entry.label) : names[i],
                path: path,
                entry: entry,
                children: []
            });
        }

        var toks = root.searchText.trim().toLowerCase().split(/\s+/).filter(function (t) {
            return t.length > 0;
        });
        function ownMatch(ancestorText, ownText) {
            var text = (ancestorText + " " + ownText).toLowerCase();
            for (var t = 0; t < toks.length; ++t) {
                if (text.indexOf(toks[t]) < 0)
                    return false;
            }
            return true;
        }

        // First pass: visibility and counts, mirroring the native filter.
        function analyze(node, ancestorText) {
            var ownText = node.isRow
                ? (node.label + " " + node.name + " "
                   + (node.entry && node.entry.unit ? String(node.entry.unit) : ""))
                : node.label;
            var text = ancestorText === "" ? ownText : ancestorText + " " + ownText;
            var matches = ownMatch(ancestorText, ownText);
            var counted = false;
            var matched = false;
            if (node.isRow) {
                counted = true;
                matched = matches && (!root.favoritesOnly
                                      || (node.entry && node.entry.favorite === true));
            } else if (node !== treeRoot) {
                counted = true;
                matched = matches && !root.favoritesOnly;
            }
            if (counted) {
                root.totalCount++;
                if (matched)
                    root.matchCount++;
            }
            var childVisible = false;
            if (!node.isRow && node.children) {
                for (var c = 0; c < node.children.length; ++c) {
                    if (analyze(node.children[c], text))
                        childVisible = true;
                }
            }
            node._ownText = text;
            node._visible = !root.filtering || childVisible || matched;
            return node._visible;
        }
        analyze(treeRoot, "");

        var rows = [];
        function flatten(node, depth) {
            for (var c = 0; c < node.children.length; ++c) {
                var child = node.children[c];
                if (!child._visible)
                    continue;
                if (child.isRow) {
                    rows.push({
                        nodeType: "row",
                        depth: child.path.length,
                        label: child.label,
                        scope: scope,
                        name: child.name,
                        pathKey: JSON.stringify(child.path),
                        kind: child.entry && child.entry.kind ? String(child.entry.kind) : "string",
                        editor: root.editorKindFor(child.entry)
                    });
                } else {
                    var pathKey = JSON.stringify(child.path);
                    rows.push({
                        nodeType: "category",
                        depth: child.path.length - 1,
                        label: child.label,
                        scope: scope,
                        name: "",
                        pathKey: pathKey,
                        kind: "",
                        editor: ""
                    });
                    var collapsed = !root.filtering && root.collapsedCategories[pathKey] === true;
                    if (!collapsed)
                        flatten(child, depth + 1);
                }
            }
        }
        flatten(treeRoot, 0);

        // Keep the existing model (and its delegates/editors) only when
        // the visible structure is unchanged: scope, name, category path,
        // kind, label and editor are all part of the comparison, so a
        // scope or type change rebuilds instead of retaining editors
        // bound to the previous row identity. Pure observation value
        // changes are not structural and preserve the delegates.
        function structuralKey(list) {
            return JSON.stringify(list.map(function (r) {
                return [r.nodeType, r.scope, r.name, r.pathKey, r.kind, r.label, r.editor];
            }));
        }
        if (structuralKey(rows) !== structuralKey(root.flatRows))
            root.flatRows = rows;
    }

    function rowKeyOf(item) {
        if (!item)
            return "";
        return item.nodeType === "category" ? "cat:" + item.pathKey
                                           : "row:" + item.scope + "/" + item.name;
    }

    function findRowIndex(key) {
        for (var i = 0; i < root.flatRows.length; ++i) {
            if (root.rowKeyOf(root.flatRows[i]) === key)
                return i;
        }
        return -1;
    }

    function rebuildFlatRows() {
        var savedY = featureList.contentY;
        var savedKey = root.rowKeyOf(root.flatRows[featureList.currentIndex]);
        root.buildFlatRowsOnly();
        var idx = root.findRowIndex(savedKey);
        if (idx < 0)
            idx = root.flatRows.length > 0 ? 0 : -1;
        featureList.currentIndex = idx;
        Qt.callLater(function () {
            if (featureList.contentHeight > featureList.height)
                featureList.contentY = Math.min(savedY, featureList.contentHeight - featureList.height);
            else
                featureList.contentY = 0;
        });
    }

    function toggleCategory(pathKey) {
        var copy = {};
        for (var k in root.collapsedCategories)
            copy[k] = root.collapsedCategories[k];
        if (copy[pathKey])
            delete copy[pathKey];
        else
            copy[pathKey] = true;
        root.collapsedCategories = copy;
        root.rebuildFlatRows();
    }

    function saveViewState() {
        if (root.currentScope === "")
            return;
        var state = {};
        for (var k in root.scopeViewState)
            state[k] = root.scopeViewState[k];
        state[root.currentScope] = {
            search: root.searchText,
            favoritesOnly: root.favoritesOnly,
            collapsed: root.collapsedCategories,
            currentKey: root.rowKeyOf(root.flatRows[featureList.currentIndex])
        };
        root.scopeViewState = state;
    }

    function restoreViewState(scope) {
        var state = scope ? root.scopeViewState[scope] : null;
        root.searchText = state && state.search ? String(state.search) : "";
        root.favoritesOnly = state ? state.favoritesOnly === true : false;
        root.collapsedCategories = state && state.collapsed ? state.collapsed : ({});
        root.syncSearchField();
        return state && state.currentKey ? String(state.currentKey) : "";
    }

    function syncSearchField() {
        if (searchField.text !== root.searchText)
            searchField.text = root.searchText;
    }

    function selectScope(scope) {
        if (!scope || scope === root.currentScope)
            return;
        root.saveViewState();
        root.currentScope = scope;
        var key = root.restoreViewState(scope);
        root.structureSignature = root.computeSignature(scope);
        root.rebuildFlatRows();
        var idx = root.findRowIndex(key);
        if (idx >= 0)
            featureList.currentIndex = idx;
    }

    function setFavorite(scope, name, value) {
        if (devicePanel.setFavorite)
            devicePanel.setFavorite(scope, name, value);
    }

    function toggleFavoriteCurrent() {
        var item = root.flatRows[featureList.currentIndex];
        if (!item || item.nodeType !== "row")
            return;
        var entry = root.entryFor(item.scope, item.name);
        root.setFavorite(item.scope, item.name, !(entry && entry.favorite === true));
    }

    // Feature/Value column boundary relative to the card's left edge.
    // The native tree starts at a 6:4 split; once the user drags the
    // header divider, featureSplitRatio keeps that proportion on resize.
    property real featureSplitRatio: -1

    function columnSplitX() {
        var viewport = scopeCard.width - 8;
        var split = root.featureSplitRatio >= 0
            ? 4 + root.featureSplitRatio * viewport
            : Math.round(9.4 + viewport * 0.6);
        return Math.max(74, Math.min(scopeCard.width - 74, split));
    }

    // Header section boundary: 6 DIP left of the editor column edge,
    // and only the header strip carries this vertical line.
    function headerSplitX() {
        return root.columnSplitX() - 6;
    }

    function textX(depth) {
        return 31 + depth * 18;
    }

    onParametersNowChanged: {
        var scopesChanged = root.syncScopes();
        if (root.currentScope !== "") {
            var signature = root.computeSignature(root.currentScope);
            if (signature !== root.structureSignature || scopesChanged) {
                root.structureSignature = signature;
                root.rebuildFlatRows();
            }
        } else {
            root.flatRows = [];
            root.structureSignature = "";
        }
    }

    // --- counters ------------------------------------------------------------

    readonly property var countersNow: root.controlsNow ? root.controlsNow : {}
    readonly property real deliveredCount: Number(root.countersNow.delivered || 0)
    readonly property real dropsCount: Number(root.countersNow.drops !== undefined && root.countersNow.drops !== null
        ? root.countersNow.drops
        : (root.countersNow.dropped || 0))
    readonly property real failedCount: Number(root.countersNow.failed || 0)

    function localeNumber(value) {
        return Number(value).toLocaleString();
    }

    function estimateWidth(text) {
        return text.length * 7 + 2;
    }

    readonly property bool showDelivered: {
        if (!root.isLive || root.deliveredCount <= 0)
            return false;
        var budget = root.width * 0.9;
        var total = 10 + root.estimateWidth(root.localeNumber(root.deliveredCount));
        if (root.isLive && root.dropsCount > 0)
            total += 8 + 10 + root.estimateWidth(root.localeNumber(root.dropsCount));
        if (root.failedCount > 0)
            total += 8 + 10 + root.estimateWidth(root.localeNumber(root.failedCount));
        return total <= budget;
    }
    readonly property bool showDropped: {
        if (!root.isLive || root.dropsCount <= 0)
            return false;
        if (root.showDelivered)
            return true;
        var budget = root.width * 0.9;
        var total = 10 + root.estimateWidth(root.localeNumber(root.dropsCount));
        if (root.failedCount > 0)
            total += 8 + 10 + root.estimateWidth(root.localeNumber(root.failedCount));
        return total <= budget;
    }
    readonly property bool showFailed: root.failedCount > 0
    readonly property bool showFailedText: {
        if (!root.showFailed)
            return false;
        var budget = root.width * 0.9;
        var total = 10 + root.estimateWidth(root.localeNumber(root.failedCount));
        if (root.showDelivered)
            total += 8 + 10 + root.estimateWidth(root.localeNumber(root.deliveredCount));
        if (root.showDropped)
            total += 8 + 10 + root.estimateWidth(root.localeNumber(root.dropsCount));
        return total <= budget;
    }
    readonly property string countersTip: {
        var parts = [];
        if (root.isLive) {
            parts.push(qsTr("Delivered") + ": " + root.localeNumber(root.deliveredCount));
            parts.push(qsTr("Dropped") + ": " + root.localeNumber(root.dropsCount));
        }
        if (root.failedCount > 0)
            parts.push(qsTr("Failed") + ": " + root.localeNumber(root.failedCount));
        return parts.join(" · ");
    }
    readonly property bool showCounters: root.showDelivered || root.showDropped || root.showFailed

    // --- layout ---------------------------------------------------------------

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            Layout.topMargin: 12
            Layout.bottomMargin: 13
            spacing: root.spaceRow

            Label {
                objectName: "DevicePanelPackage"
                text: root.controlsNow && root.controlsNow.package
                      ? String(root.controlsNow.package) : qsTr("Heliotis C4")
                color: root.ink
                font.pixelSize: root.fontBodySize
                font.family: root.themeFontFamily
                font.bold: true
                verticalAlignment: Text.AlignVCenter
                Accessible.name: text
                Layout.fillWidth: true
                Layout.preferredHeight: root.controlBoxHeight
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.preferredHeight: root.controlBoxHeight
                spacing: root.spaceRow

                PanelComboBox {
                    id: targetCombo
                    objectName: "DevicePanelSelector"
                    model: root.targetsList
                    textRole: "label"
                    displayText: currentIndex === -1
                                 ? (root.targetsList.length === 0 ? qsTr("No device") : "—")
                                 : currentText
                    enabled: root.targetsList.length > 0 && !devicePanel.busy
                    Accessible.name: qsTr("Device")
                    ToolTip.visible: hovered && currentText !== ""
                    ToolTip.text: currentText
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignVCenter

                    onActivated: function (index) {
                        root.commitTargetSelection(index);
                    }
                    onEnabledChanged: {
                        if (!enabled && root.targetEditing)
                            root.cancelTargetEdit();
                    }

                    Keys.onPressed: function (event) {
                        if (root.isSelectionKey(event.key)) {
                            root.beginTargetEdit();
                            event.accepted = false;
                        }
                    }

                    Connections {
                        target: targetCombo.popup
                        function onOpened() {
                            root.beginTargetEdit();
                        }
                        function onClosed() {
                            if (root.targetEditing)
                                root.cancelTargetEdit();
                        }
                    }
                }

                GlyphButton {
                    id: rediscoverButton
                    objectName: "DevicePanelRediscover"
                    property var pressToken: undefined
                    property string pressTargetId: ""
                    property string pressAction: ""
                    property bool pressCaptured: false
                    glyphSource: "assets/refresh-48.png"
                    enabled: root.flag("canDiscover")
                    Accessible.name: qsTr("Re-discover devices")
                    ToolTip.visible: hovered
                    ToolTip.text: enabled ? qsTr("Re-discover devices")
                                          : qsTr("Re-discover unavailable")
                    Layout.alignment: Qt.AlignVCenter
                    onPressed: root.capturePress(rediscoverButton, "discover")
                    onCanceled: root.clearPress(rediscoverButton)
                    onClicked: root.executePress(rediscoverButton)
                    onEnabledChanged: {
                        if (!enabled)
                            root.clearPress(rediscoverButton);
                    }
                    Keys.onPressed: function (event) {
                        if (root.isActivationKey(event.key)) {
                            root.capturePress(rediscoverButton, "discover");
                            event.accepted = false;
                        }
                    }
                }

                GlyphButton {
                    id: connectButton
                    objectName: "DevicePanelConnect"
                    property var pressToken: undefined
                    property string pressTargetId: ""
                    property string pressAction: ""
                    property bool pressCaptured: false
                    glyphSource: devicePanel.connected ? "assets/connect-48.png" : "assets/disconnected-48.png"
                    hoverGlyphSource: devicePanel.connected ? "assets/disconnected-48.png" : "assets/connect-48.png"
                    stateOn: devicePanel.connected
                    enabled: devicePanel.connected ? root.flag("canDisconnect") : root.flag("canConnect")
                    Accessible.name: devicePanel.connected ? qsTr("Disconnect") : qsTr("Connect")
                    ToolTip.visible: hovered
                    ToolTip.text: devicePanel.connected ? qsTr("Disconnect") : qsTr("Connect")
                    Layout.alignment: Qt.AlignVCenter
                    onPressed: root.capturePress(connectButton, devicePanel.connected ? "disconnect" : "connect")
                    onCanceled: root.clearPress(connectButton)
                    onClicked: root.executePress(connectButton)
                    onEnabledChanged: {
                        if (!enabled)
                            root.clearPress(connectButton);
                    }
                    Keys.onPressed: function (event) {
                        if (root.isActivationKey(event.key)) {
                            root.capturePress(connectButton, devicePanel.connected ? "disconnect" : "connect");
                            event.accepted = false;
                        }
                    }
                }

                GlyphButton {
                    id: singleButton
                    objectName: "DevicePanelSingle"
                    property var pressToken: undefined
                    property string pressTargetId: ""
                    property string pressAction: ""
                    property bool pressCaptured: false
                    glyphSource: "assets/camera-48.png"
                    enabled: root.flag("canSingle")
                    Accessible.name: qsTr("Single grab")
                    ToolTip.visible: hovered
                    ToolTip.text: enabled ? qsTr("Single grab")
                        : (root.isLive ? qsTr("Single unavailable\nStop Live before a single grab.")
                                       : qsTr("Single unavailable"))
                    Layout.alignment: Qt.AlignVCenter
                    onPressed: root.capturePress(singleButton, "single")
                    onCanceled: root.clearPress(singleButton)
                    onClicked: root.executePress(singleButton)
                    onEnabledChanged: {
                        if (!enabled)
                            root.clearPress(singleButton);
                    }
                    Keys.onPressed: function (event) {
                        if (root.isActivationKey(event.key)) {
                            root.capturePress(singleButton, "single");
                            event.accepted = false;
                        }
                    }
                }

                GlyphButton {
                    id: liveButton
                    objectName: "DevicePanelLive"
                    property var pressToken: undefined
                    property string pressTargetId: ""
                    property string pressAction: ""
                    property bool pressCaptured: false
                    glyphSource: root.isLive ? "assets/stop-48.png" : "assets/cameras-48.png"
                    stateOn: root.isLive
                    enabled: root.isLive ? root.flag("canStop") : root.flag("canStart")
                    Accessible.name: root.isLive ? qsTr("Stop Live") : qsTr("Start Live")
                    ToolTip.visible: hovered
                    ToolTip.text: enabled
                        ? (root.isLive ? qsTr("Stop Live") : qsTr("Start Live"))
                        : qsTr("Live unavailable")
                    Layout.alignment: Qt.AlignVCenter
                    onPressed: root.capturePress(liveButton, root.isLive ? "stop" : "start")
                    onCanceled: root.clearPress(liveButton)
                    onClicked: root.executePress(liveButton)
                    onEnabledChanged: {
                        if (!enabled)
                            root.clearPress(liveButton);
                    }
                    Keys.onPressed: function (event) {
                        if (root.isActivationKey(event.key)) {
                            root.capturePress(liveButton, root.isLive ? "stop" : "start");
                            event.accepted = false;
                        }
                    }
                }

                Item {
                    objectName: "DevicePanelActionSeparator"
                    visible: root.stageInitAction !== null || root.lightAction !== null
                    Layout.preferredWidth: 13
                    Layout.preferredHeight: root.controlBoxHeight
                    Layout.alignment: Qt.AlignVCenter

                    Rectangle {
                        objectName: "DevicePanelActionSeparatorLine"
                        width: 1
                        height: 16
                        x: 6
                        anchors.verticalCenter: parent.verticalCenter
                        color: root.borderInk
                    }
                }

                GlyphButton {
                    id: stageInitButton
                    objectName: "DevicePanelAction_stage-init"
                    property var pressToken: undefined
                    property string pressActionId: ""
                    property bool pressCaptured: false
                    visible: root.stageInitAction !== null
                    glyphSource: "assets/stage-init-48.png"
                    enabled: root.stageInitAction ? root.stageInitAction.enabled === true : false
                    Accessible.name: root.stageInitAction && root.stageInitAction.label
                                     ? String(root.stageInitAction.label) : qsTr("Initialize stage")
                    ToolTip.visible: hovered
                    ToolTip.text: {
                        var label = root.stageInitAction && root.stageInitAction.label
                            ? String(root.stageInitAction.label) : qsTr("Initialize stage");
                        if (enabled)
                            return label;
                        var tip = label + " " + qsTr("unavailable");
                        if (root.stageInitAction && root.stageInitAction.reason)
                            tip += "\n" + String(root.stageInitAction.reason);
                        return tip;
                    }
                    Layout.alignment: Qt.AlignVCenter
                    onPressed: root.captureActionPress(stageInitButton, "stage-init")
                    onCanceled: root.clearPress(stageInitButton)
                    onClicked: root.executeActionPress(stageInitButton)
                    onEnabledChanged: {
                        if (!enabled)
                            root.clearPress(stageInitButton);
                    }
                    Keys.onPressed: function (event) {
                        if (root.isActivationKey(event.key)) {
                            root.captureActionPress(stageInitButton, "stage-init");
                            event.accepted = false;
                        }
                    }
                }

                GlyphButton {
                    id: lightButton
                    objectName: "DevicePanelAction_light"
                    property var pressToken: undefined
                    property string pressActionId: ""
                    property bool pressCaptured: false
                    visible: root.lightAction !== null
                    glyphSource: "assets/light-48.png"
                    stateOn: root.lightAction ? root.lightAction.checked === true : false
                    enabled: root.lightEnabled
                    Accessible.name: {
                        var label = root.lightAction && root.lightAction.label
                            ? String(root.lightAction.label) : qsTr("Light");
                        var word = "Unknown";
                        if (root.lightObs && root.lightObs.available === true)
                            word = root.lightAction && root.lightAction.checked === true
                                   ? qsTr("On") : qsTr("Off");
                        return label + " " + word;
                    }
                    ToolTip.visible: hovered
                    ToolTip.text: {
                        var label2 = root.lightAction && root.lightAction.label
                            ? String(root.lightAction.label) : qsTr("Light");
                        var word2 = "Unknown";
                        if (root.lightObs && root.lightObs.available === true)
                            word2 = root.lightAction && root.lightAction.checked === true
                                   ? qsTr("On") : qsTr("Off");
                        var tip = label2 + " " + word2;
                        var detail = root.lightObs ? root.obsDetail(root.lightObs) : "";
                        if (detail !== "")
                            tip += "\n" + detail;
                        if (!enabled && root.lightAction && root.lightAction.reason)
                            tip += "\n" + String(root.lightAction.reason);
                        return tip;
                    }
                    Layout.alignment: Qt.AlignVCenter
                    onPressed: root.captureActionPress(lightButton, "light")
                    onCanceled: root.clearPress(lightButton)
                    onClicked: root.executeSwitchPress(lightButton)
                    onEnabledChanged: {
                        if (!enabled)
                            root.clearPress(lightButton);
                    }
                    Keys.onPressed: function (event) {
                        if (root.isActivationKey(event.key)) {
                            root.captureActionPress(lightButton, "light");
                            event.accepted = false;
                        }
                    }
                }
            }

            Rectangle {
                id: observationFrame
                objectName: "DevicePanelObservations"
                visible: root.anyTelemetry || root.anyIndicator
                color: root.surface
                radius: root.treeFrameRadius
                border.width: root.treeFrameBorderWidth
                border.color: root.borderInk
                Layout.fillWidth: true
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
                                        color: root.borderInk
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

                                    Label {
                                        objectName: "DevicePanelTelemetryName_" + modelData.id
                                        visible: !(modelData.id === "temperature"
                                                   && (!modelData.compactLabel || String(modelData.compactLabel) === ""))
                                        text: modelData.compactLabel ? String(modelData.compactLabel)
                                              : (modelData.label ? String(modelData.label) : String(modelData.id))
                                        color: root.secondaryInk
                                        font.pixelSize: root.fontBodySize
                                        font.family: root.themeFontFamily
                                        Accessible.name: modelData.label ? String(modelData.label) : ""
                                        Layout.alignment: Qt.AlignVCenter
                                    }

                                    Label {
                                        objectName: "DevicePanelTelemetry_" + modelData.id
                                        text: root.obsText(modelData)
                                        color: root.secondaryInk
                                        font.pixelSize: root.fontBodySize
                                        font.family: root.themeFontFamily
                                        Accessible.name: modelData.label ? String(modelData.label) : ""
                                        Accessible.description: root.obsDetail(modelData)
                                        ToolTip.visible: telemetryValueHover.hovered
                                        ToolTip.text: root.obsDetail(modelData)
                                        Layout.alignment: Qt.AlignVCenter

                                        HoverHandler {
                                            id: telemetryValueHover
                                        }
                                    }
                                }
                            }

                            Item {
                                Layout.fillWidth: true
                            }

                            Label {
                                objectName: "DevicePanelObservationAge"
                                text: root.ageInfo().text
                                color: root.secondaryInk
                                font.pixelSize: root.fontCompactSize
                                font.family: root.themeFontFamily
                                Accessible.name: qsTr("Sample age")
                                Accessible.description: root.ageInfo().tip
                                ToolTip.visible: ageHover.hovered
                                ToolTip.text: root.ageInfo().tip
                                Layout.alignment: Qt.AlignVCenter

                                HoverHandler {
                                    id: ageHover
                                }
                            }
                        }
                    }

                    Rectangle {
                        objectName: "DevicePanelObservationSeparator"
                        visible: root.anyTelemetry && root.anyIndicator
                        color: root.borderInk
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        Layout.maximumHeight: 1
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

                                        Label {
                                            objectName: "DevicePanelIndicatorLabel_" + modelData.id
                                            text: modelData.compactLabel ? String(modelData.compactLabel)
                                                  : (modelData.label ? String(modelData.label) : String(modelData.id))
                                            color: root.secondaryInk
                                            font.pixelSize: root.fontCompactSize
                                            font.family: root.themeFontFamily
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
                                                color: root.dotFill(modelData)
                                                border.width: 1
                                                border.color: root.dotBorder(modelData)
                                                Layout.alignment: Qt.AlignVCenter
                                            }

                                            Label {
                                                objectName: "DevicePanelIndicatorState_" + modelData.id
                                                text: root.indicatorWord(modelData)
                                                color: root.secondaryInk
                                                font.pixelSize: root.fontCompactSize
                                                font.family: root.themeFontFamily
                                                font.bold: modelData.quality !== "unknown"
                                                Accessible.name: modelData.label ? String(modelData.label) : ""
                                                Accessible.description: root.obsDetail(modelData)
                                                ToolTip.visible: indicatorStateHover.hovered
                                                ToolTip.text: root.obsDetail(modelData)
                                                Layout.fillWidth: true
                                                Layout.alignment: Qt.AlignVCenter

                                                HoverHandler {
                                                    id: indicatorStateHover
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

            Rectangle {
                id: scopeCard
                objectName: "DevicePanelScopes"
                color: root.surface
                radius: root.treeFrameRadius
                border.width: root.treeFrameBorderWidth
                border.color: root.borderInk
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 0

                    TabBar {
                        id: scopeTabs
                        visible: root.scopeNames.length > 1
                        Layout.fillWidth: true
                        background: Item {}
                        currentIndex: Math.max(0, root.scopeNames.indexOf(root.currentScope))
                        onCurrentIndexChanged: {
                            if (currentIndex >= 0 && currentIndex < root.scopeNames.length)
                                root.selectScope(root.scopeNames[currentIndex]);
                        }

                        Repeater {
                            model: root.scopeNames

                            TabButton {
                                id: scopeTabButton
                                required property string modelData
                                text: modelData
                                padding: 6
                                contentItem: Label {
                                    text: scopeTabButton.text
                                    color: scopeTabButton.checked ? root.selectionAccentInk : root.ink
                                    font.pixelSize: root.fontBodySize
                                    font.family: root.themeFontFamily
                                    font.bold: scopeTabButton.checked
                                    horizontalAlignment: Text.AlignHCenter
                                }
                                background: Item {
                                    Rectangle {
                                        visible: scopeTabButton.checked
                                        anchors.bottom: parent.bottom
                                        width: parent.width
                                        height: 2
                                        color: root.selectionAccentInk
                                    }
                                }
                            }
                        }
                    }

                    Rectangle {
                        visible: root.scopeNames.length > 1
                        color: root.borderInk
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        Layout.maximumHeight: 1
                    }

                    Item {
                        id: headerRow
                        Layout.fillWidth: true
                        Layout.preferredHeight: 26

                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            anchors.leftMargin: 4
                            anchors.rightMargin: 4
                            anchors.topMargin: 4
                            radius: 9
                            color: root.surface
                            border.width: root.treeFrameBorderWidth
                            border.color: root.borderInk

                            Rectangle {
                                width: 1
                                x: root.headerSplitX() - 4
                                anchors.top: parent.top
                                anchors.bottom: parent.bottom
                                color: root.borderInk
                            }

                            Label {
                                x: 7
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Feature")
                                color: root.ink
                                font.pixelSize: root.fontBodySize
                                font.family: root.themeFontFamily
                                font.bold: true
                            }

                            Label {
                                x: root.headerSplitX() - 4 + 8
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Value")
                                color: root.ink
                                font.pixelSize: root.fontBodySize
                                font.family: root.themeFontFamily
                                font.bold: true
                            }

                            MouseArea {
                                id: headerDividerDrag
                                x: root.headerSplitX() - 4 - 6
                                width: 12
                                anchors.top: parent.top
                                anchors.bottom: parent.bottom
                                cursorShape: Qt.SizeHorCursor
                                property real pressHeaderX: 0
                                property real pressSplit: 0
                                onPressed: function (mouse) {
                                    pressHeaderX = headerDividerDrag.mapToItem(
                                        headerRow, mouse.x, mouse.y).x;
                                    pressSplit = root.columnSplitX();
                                }
                                onPositionChanged: function (mouse) {
                                    if (pressed) {
                                        var headerX = headerDividerDrag.mapToItem(
                                            headerRow, mouse.x, mouse.y).x;
                                        var viewport = scopeCard.width - 8;
                                        var split = Math.max(74, Math.min(
                                            scopeCard.width - 74,
                                            pressSplit + (headerX - pressHeaderX)));
                                        root.featureSplitRatio = (split - 4) / viewport;
                                    }
                                }
                                onDoubleClicked: root.featureSplitRatio = -1
                            }
                        }
                    }

                    Item {
                        visible: root.scopeNames.length === 0
                        Layout.fillWidth: true
                        Layout.fillHeight: true

                        Label {
                            x: 12
                            y: 12
                            text: qsTr("No parameter scopes are published for this connection.")
                            color: root.secondaryInk
                            font.pixelSize: root.fontBodySize
                            font.family: root.themeFontFamily
                        }
                    }

                    ListView {
                        id: featureList
                        visible: root.scopeNames.length > 0
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        model: root.flatRows
                        currentIndex: -1
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: ScrollBar {
                            policy: ScrollBar.AsNeeded
                            palette.window: root.surface
                            palette.mid: root.borderInk
                        }

                        Keys.onPressed: function (event) {
                            if ((event.modifiers & Qt.ControlModifier) && event.key === Qt.Key_F) {
                                searchField.forceActiveFocus();
                                searchField.selectAll();
                                event.accepted = true;
                            } else if ((event.modifiers & Qt.ControlModifier) && event.key === Qt.Key_D) {
                                root.toggleFavoriteCurrent();
                                event.accepted = true;
                            } else if (event.key === Qt.Key_Escape && root.searchText !== "") {
                                searchField.clear();
                                event.accepted = true;
                            }
                        }

                        delegate: Component {
                            Item {
                                id: rowItem
                                required property var modelData
                                required property int index
                                readonly property bool isCategory: rowItem.modelData.nodeType === "category"
                                readonly property var rowEntry: rowItem.isCategory
                                    ? null : root.entryFor(rowItem.modelData.scope, rowItem.modelData.name)
                                readonly property bool isFavorite: !rowItem.isCategory
                                    && rowItem.rowEntry && rowItem.rowEntry.favorite === true
                                width: featureList.width
                                height: 26

                                HoverHandler {
                                    id: rowHover
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    onPressed: {
                                        featureList.currentIndex = rowItem.index;
                                        featureList.forceActiveFocus();
                                    }
                                }

                                Item {
                                    visible: rowItem.isCategory
                                    x: root.textX(rowItem.modelData.depth) - 28
                                    width: root.disclosureIconSize
                                    anchors.verticalCenter: parent.verticalCenter
                                    height: 26

                                    Image {
                                        anchors.centerIn: parent
                                        width: 16
                                        height: 16
                                        source: (root.collapsedCategories[rowItem.modelData.pathKey] === true
                                                 && !root.filtering)
                                                ? "assets/forward-48.png"
                                                : "assets/drop-down-arrow-48.png"
                                        sourceSize.width: 16
                                        sourceSize.height: 16
                                    }

                                    MouseArea {
                                        anchors.fill: parent
                                        onClicked: root.toggleCategory(rowItem.modelData.pathKey)
                                    }
                                }

                                Label {
                                    x: root.textX(rowItem.modelData.depth)
                                    width: Math.max(0, root.columnSplitX() - x
                                                   - (rowItem.isCategory ? 0 : 26))
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: rowItem.modelData.label
                                    color: root.ink
                                    font.pixelSize: root.fontBodySize
                                    font.family: root.themeFontFamily
                                    elide: Text.ElideRight
                                    Accessible.name: rowItem.isCategory
                                        ? String(rowItem.modelData.label)
                                        : (rowItem.rowEntry && rowItem.rowEntry.label
                                           ? String(rowItem.rowEntry.label)
                                           : String(rowItem.modelData.name))
                                    Accessible.description: rowItem.isCategory
                                        ? "" : root.disabledReasonFor(rowItem.rowEntry)
                                    ToolTip.visible: rowHover.hovered && !rowItem.isCategory
                                        && root.disabledReasonFor(rowItem.rowEntry).length > 0
                                    ToolTip.text: rowItem.isCategory
                                        ? "" : root.disabledReasonFor(rowItem.rowEntry)
                                }

                                Button {
                                    id: rowStar
                                    visible: !rowItem.isCategory
                                             && (rowItem.isFavorite || rowHover.hovered)
                                    x: root.columnSplitX() - 23
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 20
                                    height: 20
                                    padding: 0
                                    background: Item {}
                                    text: rowItem.isFavorite ? "★" : "☆"
                                    font.pixelSize: 16
                                    palette.button: root.surface
                                    palette.buttonText: rowItem.isFavorite ? root.focusInk : root.secondaryInk
                                    Accessible.name: String(rowItem.modelData.label)
                                                     + " - " + qsTr("favorite")
                                    onPressed: {
                                        featureList.currentIndex = rowItem.index;
                                    }
                                    onClicked: {
                                        var entryNow = root.entryFor(rowItem.modelData.scope,
                                                                     rowItem.modelData.name);
                                        root.setFavorite(rowItem.modelData.scope,
                                                         rowItem.modelData.name,
                                                         !(entryNow && entryNow.favorite === true));
                                    }
                                }

                                Item {
                                    visible: !rowItem.isCategory
                                    x: root.columnSplitX()
                                    width: Math.max(0, scopeCard.width - root.columnSplitX() - 10)
                                    height: 26
                                    anchors.verticalCenter: parent.verticalCenter

                                    Button {
                                        id: commandButton
                                        objectName: "DevicePanelParameterCommand"
                                        visible: rowItem.modelData.editor === "command"
                                        anchors.left: parent.left
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: 84
                                        height: root.fieldBoxHeight
                                        padding: 0
                                        property var pressToken: undefined
                                        property bool pressCaptured: false
                                        text: qsTr("Execute")
                                        palette.button: root.surface
                                        palette.buttonText: root.ink
                                        palette.window: root.surface
                                        palette.windowText: root.ink
                                        palette.base: root.surface
                                        palette.text: root.ink
                                        palette.highlight: root.selectionInk
                                        enabled: rowItem.rowEntry
                                                 && rowItem.rowEntry.available === true
                                                 && rowItem.rowEntry.executable === true
                                        opacity: enabled ? 1.0 : 0.45
                                        Accessible.name: String(rowItem.modelData.label) + " execute"
                                        Accessible.description: root.disabledReasonFor(rowItem.rowEntry)
                                        ToolTip.visible: hovered
                                            && root.disabledReasonFor(rowItem.rowEntry).length > 0
                                        ToolTip.text: root.disabledReasonFor(rowItem.rowEntry)
                                        background: Rectangle {
                                            color: commandButton.enabled ? root.surface : root.disabledSurfaceInk
                                            radius: root.controlRadius
                                            border.width: root.controlBorderWidth
                                            border.color: (commandButton.visualFocus)
                                                ? root.focusInk
                                                : (commandButton.hovered ? root.hoverInk : root.controlBorderInk)
                                        }
                                        font.pixelSize: root.fontBodySize
                                        font.family: root.themeFontFamily
                                        font.bold: true
                                        onPressed: {
                                            commandButton.pressToken = rowItem.rowEntry
                                                ? rowItem.rowEntry.token : undefined;
                                            commandButton.pressCaptured = true;
                                        }
                                        onCanceled: {
                                            commandButton.pressCaptured = false;
                                            commandButton.pressToken = undefined;
                                        }
                                        onClicked: {
                                            if (!commandButton.pressCaptured)
                                                return;
                                            var token = commandButton.pressToken;
                                            commandButton.pressCaptured = false;
                                            commandButton.pressToken = undefined;
                                            if (devicePanel.execute)
                                                devicePanel.execute(rowItem.modelData.scope,
                                                                    rowItem.modelData.name, token);
                                        }
                                        onEnabledChanged: {
                                            if (!enabled) {
                                                commandButton.pressCaptured = false;
                                                commandButton.pressToken = undefined;
                                            }
                                        }
                                    }

                                    Loader {
                                        id: editorLoader
                                        anchors.fill: parent
                                        anchors.topMargin: 0
                                        anchors.bottomMargin: 2
                                        active: !rowItem.isCategory
                                                && rowItem.modelData.editor !== "command"
                                                && rowItem.modelData.editor !== ""
                                        source: rowItem.modelData.editor === "toggle"
                                                ? "ToggleEditor.qml"
                                                : (rowItem.modelData.editor === "choice"
                                                   ? "ChoiceEditor.qml"
                                                   : (rowItem.modelData.editor === "numeric"
                                                      ? "NumericEditor.qml" : "TextEditor.qml"))
                                    }

                                    Binding {
                                        target: editorLoader.item
                                        property: "scopeName"
                                        value: rowItem.modelData.scope
                                        when: editorLoader.item !== null
                                    }
                                    Binding {
                                        target: editorLoader.item
                                        property: "paramName"
                                        value: rowItem.modelData.name
                                        when: editorLoader.item !== null
                                    }
                                    Binding {
                                        target: editorLoader.item
                                        property: "paramLabel"
                                        value: rowItem.modelData.label
                                        when: editorLoader.item !== null
                                    }
                                    Binding {
                                        target: editorLoader.item
                                        property: "integerMode"
                                        value: rowItem.modelData.kind === "integer"
                                        when: editorLoader.item !== null
                                              && "integerMode" in editorLoader.item
                                    }
                                    Binding {
                                        target: editorLoader.item
                                        property: "objectName"
                                        value: "DevicePanelParameterEditor"
                                        when: editorLoader.item !== null
                                    }
                                    Binding {
                                        target: editorLoader.item
                                        property: "width"
                                        value: editorLoader.width
                                        when: editorLoader.item !== null
                                    }
                                    Binding {
                                        target: editorLoader.item
                                        property: "height"
                                        value: editorLoader.height
                                        when: editorLoader.item !== null
                                    }
                                }
                            }
                        }
                    }

                    Rectangle {
                        id: searchSeparator
                        objectName: "DeviceScopeCardSearchSeparator"
                        color: root.borderInk
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        Layout.maximumHeight: 1
                    }

                    Item {
                        objectName: "DeviceScopeCardSearchStrip"
                        Layout.fillWidth: true
                        Layout.preferredHeight: 28
                        Layout.maximumHeight: 28

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: root.searchInsetX
                            anchors.rightMargin: root.searchInsetX + 8
                            spacing: 6

                            TextField {
                                id: searchField
                                objectName: "DeviceFeatureSearchInput"
                                Layout.fillWidth: true
                                Layout.preferredHeight: 26
                                Layout.alignment: Qt.AlignVCenter
                                palette.base: root.surface
                                palette.text: root.ink
                                palette.windowText: root.ink
                                palette.highlight: root.selectionInk
                                palette.highlightedText: root.ink
                                color: root.ink
                                font.pixelSize: root.fontBodySize
                                font.family: root.themeFontFamily
                                verticalAlignment: Text.AlignVCenter
                                placeholderText: qsTr("Search features")
                                placeholderTextColor: root.disabledInk
                                selectByMouse: true
                                background: Item {}
                                Accessible.name: qsTr("Search features")
                                Accessible.description: qsTr("Search item names and categories (Ctrl+F). Escape clears the search.")

                                onTextChanged: {
                                    root.searchText = text;
                                    root.rebuildFlatRows();
                                }
                                Keys.onEscapePressed: function (event) {
                                    clear();
                                    event.accepted = true;
                                }
                                Keys.onPressed: function (event) {
                                    if ((event.modifiers & Qt.ControlModifier) && event.key === Qt.Key_F) {
                                        selectAll();
                                        event.accepted = true;
                                    } else if ((event.modifiers & Qt.ControlModifier) && event.key === Qt.Key_D) {
                                        root.toggleFavoriteCurrent();
                                        event.accepted = true;
                                    }
                                }
                            }

                            Button {
                                id: searchClearButton
                                objectName: "DeviceFeatureSearchClear"
                                visible: searchField.text.length > 0
                                Layout.preferredWidth: 20
                                Layout.preferredHeight: 20
                                Layout.alignment: Qt.AlignVCenter
                                padding: 0
                                background: Item {}
                                icon.source: "assets/search-clear.svg"
                                icon.width: 16
                                icon.height: 16
                                palette.button: root.surface
                                palette.buttonText: root.ink
                                Accessible.name: qsTr("Clear search")
                                ToolTip.visible: hovered
                                ToolTip.text: qsTr("Clear search")
                                onClicked: {
                                    searchField.clear();
                                    searchField.forceActiveFocus();
                                }
                            }

                            Label {
                                objectName: "DeviceFeatureSearchCount"
                                visible: root.filtering
                                text: root.matchCount > 0
                                      ? root.matchCount + "/" + root.totalCount
                                      : qsTr("No results")
                                color: root.secondaryInk
                                font.pixelSize: root.fontCompactSize
                                font.family: root.themeFontFamily
                                Accessible.name: qsTr("Matching items")
                                Accessible.description: qsTr("%1 of %2 items match")
                                    .arg(root.matchCount).arg(root.totalCount)
                                Layout.alignment: Qt.AlignVCenter
                            }

                            Button {
                                id: favoritesButton
                                objectName: "DeviceFeatureFavoritesOnly"
                                checkable: true
                                checked: root.favoritesOnly
                                Layout.preferredWidth: 20
                                Layout.preferredHeight: 20
                                Layout.alignment: Qt.AlignVCenter
                                Layout.topMargin: -1
                                padding: 0
                                background: Item {}
                                text: favoritesButton.checked ? "★" : "☆"
                                font.pixelSize: 16
                                palette.button: root.surface
                                palette.buttonText: favoritesButton.checked ? root.focusInk : root.secondaryInk
                                Accessible.name: qsTr("Show favorites only")
                                ToolTip.visible: hovered
                                ToolTip.text: qsTr("Show favorites only")
                                onCheckedChanged: {
                                    root.favoritesOnly = checked;
                                    root.rebuildFlatRows();
                                }
                            }
                        }
                    }
                }
            }
        }

        Item {
            id: statusStrip
            objectName: "DevicePanelStatusBar"
            Layout.fillWidth: true
            Layout.preferredHeight: 39
            Layout.maximumHeight: 39

            Rectangle {
                width: parent.width
                height: 1
                color: root.borderInk
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 12
                anchors.topMargin: 4
                anchors.bottomMargin: 3
                spacing: root.spaceRow

                Item {
                    Layout.fillWidth: true
                }

                Control {
                    id: countersControl
                    visible: root.showCounters
                    padding: 0
                    background: Item {}
                    Accessible.description: root.countersTip
                    ToolTip.visible: hovered && root.countersTip.length > 0
                    ToolTip.text: root.countersTip

                    contentItem: RowLayout {
                        spacing: root.spaceRow

                        RowLayout {
                            visible: root.showDelivered
                            spacing: root.spaceTight

                            Rectangle {
                                width: 6
                                height: 6
                                radius: 3
                                color: root.successInk
                                Layout.alignment: Qt.AlignVCenter
                            }
                            Label {
                                text: root.localeNumber(root.deliveredCount)
                                color: root.ink
                                font.pixelSize: root.fontCaptionSize
                                font.family: "JetBrains Mono"
                                Layout.alignment: Qt.AlignVCenter
                            }
                        }

                        RowLayout {
                            visible: root.showDropped
                            spacing: root.spaceTight

                            Rectangle {
                                width: 6
                                height: 6
                                radius: 3
                                color: root.warningInk
                                Layout.alignment: Qt.AlignVCenter
                            }
                            Label {
                                text: root.localeNumber(root.dropsCount)
                                color: root.ink
                                font.pixelSize: root.fontCaptionSize
                                font.family: "JetBrains Mono"
                                Layout.alignment: Qt.AlignVCenter
                            }
                        }

                        RowLayout {
                            visible: root.showFailed
                            spacing: root.spaceTight

                            Rectangle {
                                width: 6
                                height: 6
                                radius: 3
                                color: root.errorInk
                                Layout.alignment: Qt.AlignVCenter
                            }
                            Label {
                                visible: root.showFailedText
                                text: root.localeNumber(root.failedCount)
                                color: root.ink
                                font.pixelSize: root.fontCaptionSize
                                font.family: "JetBrains Mono"
                                Layout.alignment: Qt.AlignVCenter
                            }
                        }
                    }
                }
            }
        }
    }

    Component.onCompleted: {
        root.selectorReady = true;
        root.syncTargetIndex();
        root.syncScopes();
        root.structureSignature = root.currentScope !== ""
            ? root.computeSignature(root.currentScope) : "";
        root.rebuildFlatRows();
    }
}
