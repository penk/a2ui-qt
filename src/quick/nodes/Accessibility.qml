// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import A2UI.Contract

Item {
    id: bridge
    required property Item target
    required property Item implementation
    required property Node node
    required property var view
    readonly property var attached: target ? target.Accessible : null
    property var attributes: ({})
    readonly property bool hidden: view.accessibilityHidden
    readonly property string live: attributes.live ?? "off"
    readonly property string inferred: String(node.props.label ?? node.props.child?.props.text ?? node.props.text ?? node.props.description ?? implementation.title ?? "")
    readonly property string label: String(attributes.label ?? inferred)
    property string lastAnnouncement: ""
    visible: false
    Binding {
        target: bridge.attached
        when: !!bridge.attached && ((bridge.attributes.label !== undefined && bridge.attributes.label !== null)
            || bridge.inferred.length > 0)
        property: "name"
        value: bridge.label
    }
    Binding { target: bridge.attached; when: !!bridge.attached; property: "description"; value: bridge.attributes.description ?? bridge.node.props.description ?? "" }
    Binding { target: bridge.attached; when: !!bridge.attached; property: "ignored"; value: bridge.hidden }
    readonly property var roles: ({Button: Accessible.Button, TextField: Accessible.EditableText,
        Text: Accessible.StaticText, Image: Accessible.Graphic, CheckBox: Accessible.CheckBox,
        ChoicePicker: Accessible.Grouping, Slider: Accessible.Slider, DateTimeInput: Accessible.EditableText,
        List: Accessible.List, Tabs: Accessible.PageTabList, Modal: Accessible.Grouping,
        Video: Accessible.Grouping, AudioPlayer: Accessible.Grouping})
    Binding {
        target: bridge.attached
        property: "role"
        when: !!bridge.attached && bridge.roles[bridge.node.type] !== undefined
        value: bridge.roles[bridge.node.type] ?? Accessible.NoRole
    }
    Binding { target: bridge.target; property: "activeFocusOnTab"; when: !!bridge.target && bridge.hidden; value: false }
    property var hiddenItems: []
    function restoreHidden() {
        const entries = hiddenItems
        hiddenItems = []
        for (let entry of entries) if (entry.item) {
            entry.item.Accessible.ignored = entry.ignored
            entry.item.activeFocusOnTab = entry.tab
        }
    }
    function updateHidden() {
        if (hidden && hiddenItems.length === 0) {
            let entries = []
            function visit(item) {
                if (!item) return
                if (item !== target) {
                    entries.push({item: item, ignored: item.Accessible.ignored, tab: item.activeFocusOnTab})
                    item.Accessible.ignored = true
                    item.activeFocusOnTab = false
                    item.focus = false
                }
                for (let child of item.children) if (child.logicalNodeView !== true) visit(child)
            }
            visit(implementation)
            hiddenItems = entries
        } else if (!hidden) {
            restoreHidden()
        }
        if (hidden && target) target.focus = false
    }
    onHiddenChanged: updateHidden()
    function announce() {
        if (!target || live === "off" || hidden || !label || label === lastAnnouncement) return
        lastAnnouncement = label
        target.Accessible.announce(label, live === "assertive" ? Accessible.Assertive : Accessible.Polite)
    }
    onLabelChanged: announce()
    onLiveChanged: announce()
    Component.onCompleted: { updateHidden(); announce() }
    Component.onDestruction: restoreHidden()
}
