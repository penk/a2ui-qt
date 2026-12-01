// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls as Controls
import A2UI.Contract

Controls.Control {
    id: root
    required property Node node
    readonly property real contractMargin: 8
    readonly property var input: editor.item
    readonly property alias checkMessages: messages
    readonly property bool isValid: node.props.isValid !== false
    readonly property string variant: node.props.variant ?? "shortText"
    property bool syncing: false
    implicitWidth: Math.max(240, label.implicitWidth)
    implicitHeight: content.implicitHeight

    function syncValue() {
        if (!editor.item) return
        const value = String(node.props.value ?? "")
        const field = editor.item
        if (field.text === value) return
        const cursor = field.cursorPosition
        const start = field.selectionStart
        const end = field.selectionEnd
        syncing = true
        field.text = value
        if (start !== end) {
            if (cursor === start) field.select(Math.min(end, value.length), Math.min(start, value.length))
            else field.select(Math.min(start, value.length), Math.min(end, value.length))
        } else field.cursorPosition = Math.min(cursor, value.length)
        syncing = false
    }
    function writeValue(value) {
        if (syncing) return
        node.write("value", value)
        syncValue()
    }
    Connections {
        target: root.node
        function onPropsChanged() { root.syncValue() }
    }
    onNodeChanged: syncValue()
    contentItem: Column {
        id: content
        spacing: 8
        Controls.Label {
            id: label
            width: root.availableWidth
            text: root.node.props.label ?? ""
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
        }
        Loader {
            id: editor
            width: root.availableWidth
            sourceComponent: root.variant === "longText" ? longInput : shortInput
            onLoaded: root.syncValue()
        }
        CheckMessages {
            id: messages
            width: root.availableWidth
            errors: root.node.props.validationErrors ?? []
            results: root.node.props.validationResults ?? []
        }
    }
    Component {
        id: shortInput
        Controls.TextField {
            id: shortField
            objectName: "input"
            implicitHeight: 44
            placeholderText: ""
            echoMode: root.variant === "obscured" ? TextInput.Password : TextInput.Normal
            inputMethodHints: root.variant === "number" ? Qt.ImhFormattedNumbersOnly
                : root.variant === "obscured" ? Qt.ImhHiddenText | Qt.ImhSensitiveData : Qt.ImhNone
            validator: root.variant === "number" ? numberValidator : null
            selectByMouse: true
            Text {
                objectName: "plainPlaceholder"
                x: shortField.leftPadding
                y: shortField.topPadding
                width: Math.max(0, shortField.width - shortField.leftPadding - shortField.rightPadding)
                height: Math.max(0, shortField.height - shortField.topPadding - shortField.bottomPadding)
                text: root.node.props.placeholder ?? ""
                textFormat: Text.PlainText
                font: shortField.font
                color: shortField.placeholderTextColor
                horizontalAlignment: shortField.horizontalAlignment
                verticalAlignment: shortField.verticalAlignment
                visible: !shortField.length && !shortField.preeditText
                    && (!shortField.activeFocus || shortField.horizontalAlignment !== Text.AlignHCenter)
                elide: Text.ElideRight
                renderType: shortField.renderType
            }
            onTextEdited: root.writeValue(text)
        }
    }
    DoubleValidator { id: numberValidator; locale: "C" }
    Component {
        id: longInput
        Controls.TextArea {
            id: area
            objectName: "input"
            implicitHeight: Math.max(120, contentHeight + topPadding + bottomPadding)
            placeholderText: ""
            textFormat: TextEdit.PlainText
            wrapMode: TextEdit.Wrap
            selectByMouse: true
            Text {
                objectName: "plainPlaceholder"
                x: area.leftPadding
                y: area.topPadding
                width: Math.max(0, area.width - area.leftPadding - area.rightPadding)
                height: Math.max(0, area.height - area.topPadding - area.bottomPadding)
                text: root.node.props.placeholder ?? ""
                textFormat: Text.PlainText
                font: area.font
                color: area.placeholderTextColor
                horizontalAlignment: area.horizontalAlignment
                verticalAlignment: area.verticalAlignment
                visible: !area.length && !area.preeditText
                    && (!area.activeFocus || area.horizontalAlignment !== Text.AlignHCenter)
                elide: Text.ElideRight
                renderType: area.renderType
            }
            // TextEdit's textEdited omits input-method commits and menu paste,
            // undo and redo. Assigning text clears the undo history; editing
            // never does, so an empty history means nobody edited.
            function commit() {
                if (!inputMethodComposing && (canUndo || canRedo)
                    && text !== String(root.node.props.value ?? "")) root.writeValue(text)
            }
            onTextChanged: commit()
            onInputMethodComposingChanged: commit()
        }
    }
}
