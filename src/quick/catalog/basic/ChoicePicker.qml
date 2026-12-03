// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls as Controls
import A2UI.Contract

Controls.Control {
    id: root
    required property Node node
    readonly property real contractMargin: 8
    readonly property alias checkMessages: messages
    readonly property bool isValid: node.props.isValid !== false
    readonly property bool multiple: node.props.variant === "multipleSelection"
    readonly property bool chips: node.props.displayStyle === "chips"
    readonly property var options: node.props.options ?? []
    readonly property var selected: node.props.value ?? []
    readonly property var filtered: options.filter(option => String(option.label).toLocaleLowerCase().includes(filter.text.toLocaleLowerCase()))
    SystemPalette { id: applicationColors }
    readonly property bool usesApplicationBevel: Qt.colorEqual(palette.dark, applicationColors.dark)
    readonly property color activeText: Typography.contrastingText(palette.highlight,
        [palette.highlightedText, palette.windowText, palette.base, palette.shadow])
    implicitWidth: 280
    implicitHeight: content.implicitHeight
    activeFocusOnTab: true
    function choose(value) {
        let next = Array.from(selected)
        if (!multiple) next = [value]
        else if (next.includes(value)) next = next.filter(entry => entry !== value)
        else next.push(value)
        node.write("value", next)
    }
    function navigate(key) {
        if (!filtered.length) return
        let at = filtered.findIndex(option => selected.includes(option.value))
        at = key === Qt.Key_Home ? 0 : key === Qt.Key_End ? filtered.length - 1 : (at + (key === Qt.Key_Left || key === Qt.Key_Up ? -1 : 1) + filtered.length) % filtered.length
        if (!multiple) choose(filtered[at].value)
        const item = choices.itemAt(at)
        if (item && item.item) item.item.forceActiveFocus()
    }
    Keys.onPressed: event => {
        if ([Qt.Key_Left, Qt.Key_Right, Qt.Key_Up, Qt.Key_Down, Qt.Key_Home, Qt.Key_End].includes(event.key)) {
            navigate(event.key)
            event.accepted = true
        } else if (event.key === Qt.Key_Space || event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
            if (filtered.length) choose(filtered[0].value)
            event.accepted = true
        }
    }
    contentItem: Column {
        id: content
        spacing: 8
        Controls.Label {
            width: root.availableWidth
            text: root.node.props.label ?? ""
            visible: text.length > 0
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
        }
        Controls.TextField {
            id: filter
            objectName: "choiceFilter"
            width: root.availableWidth
            visible: root.node.props.filterable === true
            placeholderText: qsTr("Filter options")
            Accessible.name: qsTr("Filter options")
        }
        Flow {
            width: root.availableWidth
            spacing: root.chips ? 8 : 0
            Repeater {
                id: choices
                // Count, not the array: changed options must not rebuild the
                // focused control.
                model: root.filtered.length
                Loader {
                    id: optionLoader
                    required property int index
                    readonly property var modelData: root.filtered[index] ?? ({label: "", value: ""})
                    readonly property bool chosen: root.selected.includes(modelData.value)
                    // The control toggles itself on click; show the model's state
                    // even when the write changes nothing or is refused.
                    function pick(control) {
                        root.choose(modelData.value)
                        control.checked = Qt.binding(() => optionLoader.chosen)
                    }
                    width: root.chips ? Math.min(implicitWidth, parent.width) : parent.width
                    sourceComponent: root.chips ? chip : root.multiple ? checkbox : radio
                    Component {
                        id: checkbox
                        Controls.CheckBox {
                            id: optionCheck
                            contentItem: PlainControlText {
                                control: optionCheck
                                reserveIndicator: true
                                centered: false
                                wrapMode: Text.Wrap
                                elide: Text.ElideNone
                            }
                            readonly property string optionValue: optionLoader.modelData.value
                            text: String(optionLoader.modelData.label)
                            Accessible.name: text
                            Accessible.checkable: true
                            checked: optionLoader.chosen
                            onClicked: optionLoader.pick(this)
                            Keys.onReturnPressed: root.choose(optionLoader.modelData.value)
                            Keys.onEnterPressed: root.choose(optionLoader.modelData.value)
                        }
                    }
                    Component {
                        id: radio
                        Controls.RadioButton {
                            id: optionRadio
                            Accessible.role: Accessible.RadioButton
                            contentItem: PlainControlText {
                                control: optionRadio
                                reserveIndicator: true
                                centered: false
                                wrapMode: Text.Wrap
                                elide: Text.ElideNone
                            }
                            readonly property string optionValue: optionLoader.modelData.value
                            text: String(optionLoader.modelData.label)
                            Accessible.name: text
                            Accessible.checkable: true
                            autoExclusive: false
                            checked: optionLoader.chosen
                            onClicked: optionLoader.pick(this)
                            Keys.onReturnPressed: root.choose(optionLoader.modelData.value)
                            Keys.onEnterPressed: root.choose(optionLoader.modelData.value)
                        }
                    }
                    Component {
                        id: chip
                        Controls.Button {
                            id: optionChip
                            palette.dark: root.usesApplicationBevel ? root.palette.highlight : root.palette.dark
                            palette.brightText: root.usesApplicationBevel ? root.activeText : root.palette.brightText
                            contentItem: PlainControlText {
                                control: optionChip
                                reserveIndicator: false
                                centered: true
                                wrapMode: Text.Wrap
                                elide: Text.ElideNone
                                readonly property color preferredColor: optionChip.checked || optionChip.highlighted
                                    ? optionChip.palette.brightText : optionChip.palette.buttonText
                                color: optionChip.enabled ? Typography.contrastingText(optionChip.background?.color ?? optionChip.palette.button,
                                    [preferredColor, optionChip.palette.highlightedText, optionChip.palette.buttonText,
                                        optionChip.palette.windowText, optionChip.palette.text, optionChip.palette.base, optionChip.palette.shadow]) : preferredColor
                            }
                            readonly property string optionValue: optionLoader.modelData.value
                            text: String(optionLoader.modelData.label)
                            Accessible.name: text
                            Accessible.checkable: true
                            checkable: true
                            checked: optionLoader.chosen
                            highlighted: checked
                            onClicked: optionLoader.pick(this)
                        }
                    }
                }
            }
        }
        CheckMessages {
            id: messages
            width: root.availableWidth
            errors: root.node.props.validationErrors ?? []
            results: root.node.props.validationResults ?? []
        }
    }
}
