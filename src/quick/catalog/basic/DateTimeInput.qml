// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls as Controls
import QtQuick.Layouts
import A2UI.Contract

Controls.Control {
    id: root
    required property Node node
    readonly property real contractMargin: 8
    readonly property real contractMinimumWidth: Math.max(dateEnabled ? dateField.contentWidth + dateField.leftPadding + dateField.rightPadding : 0,
                                                         timeEnabled ? timeField.contentWidth + timeField.leftPadding + timeField.rightPadding : 0)
    readonly property bool dateEnabled: node.props.enableDate === true
    readonly property bool timeEnabled: node.props.enableTime === true
    readonly property string wire: String(node.props.value ?? "")
    readonly property string minimum: String(node.props.min ?? "")
    readonly property string maximum: String(node.props.max ?? "")
    readonly property var state: TemporalValue.describe(wire, dateEnabled, timeEnabled, minimum, maximum)
    readonly property alias checkMessages: messages
    readonly property bool isValid: node.props.isValid !== false
    readonly property var input: dateEnabled ? dateField : timeField
    property string editError: ""
    implicitWidth: 300
    implicitHeight: content.implicitHeight
    function sync() {
        dateField.text = state.dateText
        timeField.text = state.timeText
        editError = ""
    }
    onStateChanged: sync()
    Component.onCompleted: sync()
    function accept() {
        const result = TemporalValue.edit(dateField.text, timeField.text, dateEnabled, timeEnabled, wire, minimum, maximum)
        editError = result.message ?? ""
        if (result.valid) node.write("value", result.value)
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
        GridLayout {
            id: dateGroup
            width: root.availableWidth
            columns: width >= Math.max(160, dateField.implicitWidth) + calendarButton.implicitWidth + columnSpacing ? 2 : 1
            visible: root.dateEnabled
            Controls.TextField {
                id: dateField
                Layout.minimumWidth: Math.min(dateGroup.width, Math.max(160, contentWidth + leftPadding + rightPadding))
                objectName: root.dateEnabled ? "input" : "dateInput"
                Layout.fillWidth: true
                placeholderText: Qt.locale().dateFormat(Locale.ShortFormat)
                Accessible.name: (root.node.props.label ?? qsTr("Date")) + qsTr(" date")
                onEditingFinished: if (text !== root.state.dateText) root.accept()
            }
            Controls.Button {
                id: calendarButton
                Layout.fillWidth: dateGroup.columns === 1
                objectName: "calendarButton"
                text: qsTr("Choose date")
                Accessible.name: text
                onClicked: calendar.open()
                Controls.Popup {
                    id: calendar
                    objectName: "datePopup"
                    font: Typography.resolved(root.font)
                    palette: root.palette
                    x: Math.min(0, root.width - width - calendarButton.x)
                    y: calendarButton.height
                    width: Math.min(320, root.width, root.ViewContext.popupArea?.width ?? root.width)
                    height: Math.min(implicitHeight, root.ViewContext.popupArea?.height ?? implicitHeight)
                    padding: 12
                    modal: false
                    focus: true
                    closePolicy: Controls.Popup.CloseOnEscape | Controls.Popup.CloseOnPressOutside
                    property date selectedDate: new Date()
                    function select(date) {
                        dateField.text = TemporalValue.dateText(date.getFullYear(), date.getMonth() + 1, date.getDate())
                        root.accept()
                        close()
                    }
                    onOpened: {
                        selectedDate = new Date(root.state.year, root.state.month - 1, root.state.day)
                        grid.year = root.state.year; grid.month = root.state.month - 1
                        grid.forceActiveFocus()
                    }
                    contentItem: ColumnLayout {
                        RowLayout {
                            Controls.Button { text: "‹"; Accessible.name: qsTr("Previous month"); onClicked: { if (grid.month === 0) { grid.year--; grid.month = 11 } else grid.month-- } }
                            Controls.Label { text: grid.title; Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter }
                            Controls.Button { text: "›"; Accessible.name: qsTr("Next month"); onClicked: { if (grid.month === 11) { grid.year++; grid.month = 0 } else grid.month++ } }
                        }
                        Controls.DayOfWeekRow { Layout.fillWidth: true; locale: grid.locale }
                        Controls.MonthGrid {
                            id: grid
                            objectName: "calendarGrid"
                            Layout.fillWidth: true
                            locale: Qt.locale()
                            activeFocusOnTab: true
                            onClicked: date => calendar.select(date)
                            Keys.onPressed: event => {
                                const delta = event.key === Qt.Key_Left ? -1 : event.key === Qt.Key_Right ? 1 : event.key === Qt.Key_Up ? -7 : event.key === Qt.Key_Down ? 7 : 0
                                if (delta) {
                                    let date = new Date(calendar.selectedDate)
                                    date.setDate(date.getDate() + delta)
                                    calendar.selectedDate = date
                                    grid.year = date.getFullYear(); grid.month = date.getMonth()
                                    event.accepted = true
                                } else if ([Qt.Key_Return, Qt.Key_Enter, Qt.Key_Space].includes(event.key)) {
                                    calendar.select(calendar.selectedDate)
                                    event.accepted = true
                                }
                            }
                            delegate: Controls.ItemDelegate {
                                required property var model
                                text: String(model.day)
                                highlighted: model.year === calendar.selectedDate.getFullYear() && model.month === calendar.selectedDate.getMonth() && model.day === calendar.selectedDate.getDate()
                                opacity: model.month === grid.month ? 1 : 0.5
                                Accessible.name: TemporalValue.dateText(model.year, model.month + 1, model.day)
                                onClicked: calendar.select(model.date)
                            }
                        }
                    }
                }
            }
        }
        GridLayout {
            id: timeGroup
            width: root.availableWidth
            columns: width >= Math.max(140, timeField.implicitWidth) + timeButton.implicitWidth + columnSpacing ? 2 : 1
            visible: root.timeEnabled
            Controls.TextField {
                id: timeField
                Layout.minimumWidth: Math.min(timeGroup.width, Math.max(140, contentWidth + leftPadding + rightPadding))
                objectName: root.dateEnabled ? "timeInput" : "input"
                Layout.fillWidth: true
                placeholderText: Qt.locale().timeFormat(Locale.ShortFormat)
                Accessible.name: (root.node.props.label ?? qsTr("Time")) + qsTr(" time")
                onEditingFinished: if (text !== root.state.timeText) root.accept()
            }
            Controls.Button {
                id: timeButton
                Layout.fillWidth: timeGroup.columns === 1
                objectName: "timePickerButton"
                text: qsTr("Choose time")
                onClicked: timePopup.open()
                Controls.Popup {
                    id: timePopup
                    objectName: "timePopup"
                    font: Typography.resolved(root.font)
                    palette: root.palette
                    x: Math.min(0, root.width - width - timeButton.x)
                    y: timeButton.height
                    width: Math.min(300, root.width, root.ViewContext.popupArea?.width ?? root.width)
                    height: Math.min(implicitHeight, root.ViewContext.popupArea?.height ?? implicitHeight)
                    padding: 12
                    focus: true
                    onOpened: { hours.value = root.state.hour; minutes.value = root.state.minute; seconds.value = root.state.second; hours.forceActiveFocus() }
                    contentItem: ColumnLayout {
                        RowLayout {
                            Controls.SpinBox { id: hours; objectName: "hours"; from: 0; to: 23; editable: true; Accessible.name: qsTr("Hours"); Layout.fillWidth: true }
                            Controls.SpinBox { id: minutes; from: 0; to: 59; editable: true; Accessible.name: qsTr("Minutes"); Layout.fillWidth: true }
                            Controls.SpinBox { id: seconds; from: 0; to: 59; editable: true; Accessible.name: qsTr("Seconds"); Layout.fillWidth: true }
                        }
                        Controls.Button {
                            text: qsTr("Apply time")
                            onClicked: {
                                timeField.text = TemporalValue.timeText(hours.value, minutes.value, seconds.value)
                                root.accept()
                                timePopup.close()
                            }
                        }
                    }
                }
            }
        }
        Controls.Label {
            width: root.availableWidth
            text: root.editError || root.state.message
            visible: text.length > 0
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
        }
        CheckMessages {
            id: messages
            width: root.availableWidth
            errors: root.node.props.validationErrors ?? []
            results: root.node.props.validationResults ?? []
        }
    }
}
