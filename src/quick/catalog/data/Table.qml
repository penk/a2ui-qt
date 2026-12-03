// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import A2UI.Data
import QtQuick.Controls as Controls
import A2UI.Contract

Controls.Control {
    id: root
    required property Node node
    readonly property real contractMargin: 8
    readonly property real contractMinimumWidth: 160
    readonly property var columns: node.props.columns ?? []
    readonly property alias model: dataModel
    readonly property alias tableView: table
    property int currentRow: 0
    readonly property var selectedKey: node.props.selected
    onSelectedKeyChanged: {
        const row = dataModel.indexOf(selectedKey)
        if (row >= 0) currentRow = row
    }
    property int sortColumn: -1
    property bool descending: false
    property var topKey: null
    property real topOffset: 0
    readonly property real rowHeight: Math.max(32, fontMetrics.height + 12)
    implicitWidth: 600
    implicitHeight: 360
    padding: 1
    activeFocusOnTab: true
    background: Rectangle { color: root.palette.base; border.color: root.palette.mid }
    FontMetrics { id: fontMetrics; font: root.font }
    function choose(row, activate) {
        if (row < 0 || row >= dataModel.count) return
        currentRow = row
        const key = dataModel.keyAt(row)
        table.positionViewAtRow(row, TableView.Contain)
        if (activate && (node.props.rowAction ?? false)) {
            node.invokeAction("rowAction", {metadata: {extensions: {rowKey: key}}})
        } else if (node.props.selectable ?? false) {
            node.write("selected", key)
        }
    }
    Keys.onDownPressed: choose(Math.min(dataModel.count - 1, currentRow + 1), false)
    Keys.onUpPressed: choose(Math.max(0, currentRow - 1), false)
    Keys.onPressed: event => {
        if (event.key === Qt.Key_Home) { choose(0, false); event.accepted = true }
        else if (event.key === Qt.Key_End) { choose(dataModel.count - 1, false); event.accepted = true }
    }
    Keys.onReturnPressed: choose(currentRow, true)
    Keys.onSpacePressed: choose(currentRow, false)
    TableModel {
        id: dataModel
        columns: root.node.props.columns ?? []
        rowKey: root.node.props.rowKey ?? "id"
        rows: root.node.props.rows ?? []
        filter: search.text
        locale: Qt.locale()
        onColumnsChanged: { root.sortColumn = -1; root.descending = false }
        onContentsChanging: {
            const row = Math.max(0, Math.floor(table.contentY / root.rowHeight))
            root.topKey = keyAt(row)
            root.topOffset = table.contentY - row * root.rowHeight
        }
        onCountChanged: {
            const row = indexOf(root.topKey)
            if (row >= 0) {
                table.forceLayout()
                table.contentY = Math.max(0, row * root.rowHeight + root.topOffset)
            }
            const selectedRow = indexOf(root.selectedKey)
            root.currentRow = selectedRow >= 0 ? selectedRow : Math.max(0, Math.min(root.currentRow, count - 1))
        }
    }
    contentItem: Item {
        Accessible.role: Accessible.Table
        Accessible.name: qsTr("Table, %1 rows, %2 columns").arg(dataModel.count).arg(dataModel.columns.length)
        Controls.TextField {
            id: search
            width: parent.width
            visible: root.node.props.filter ?? false
            placeholderText: qsTr("Filter rows")
            Accessible.name: placeholderText
        }
        Controls.HorizontalHeaderView {
            id: header
            objectName: "tableHeader"
            anchors.top: search.visible ? search.bottom : parent.top
            width: parent.width
            syncView: table
            clip: true
            resizableColumns: true
            delegate: Controls.Button {
                id: heading
                required property int index
                required property var model
                readonly property string title: String(model.display ?? "")
                implicitWidth: root.columns[index]?.width ?? 160
                implicitHeight: root.rowHeight
                text: title + (root.sortColumn === index ? (root.descending ? " ▼" : " ▲") : "")
                Accessible.name: title
                Accessible.description: root.sortColumn !== index ? qsTr("Not sorted")
                    : root.descending ? qsTr("Sorted descending") : qsTr("Sorted ascending")
                contentItem: PlainControlText { control: heading }
                onClicked: {
                    root.descending = root.sortColumn === index ? !root.descending : false
                    root.sortColumn = index
                    dataModel.sortColumn(index, root.descending)
                }
            }
        }
        TableView {
            id: table
            objectName: "dataTableView"
            anchors.top: header.bottom
            anchors.bottom: parent.bottom
            width: parent.width
            clip: true
            LayoutMirroring.enabled: root.mirrored
            LayoutMirroring.childrenInherit: true
            model: dataModel
            reuseItems: true
            resizableColumns: true
            columnWidthProvider: column => explicitColumnWidth(column) >= 0 ? explicitColumnWidth(column) : root.columns[column]?.width ?? 160
            rowHeightProvider: row => root.rowHeight
            Controls.ScrollBar.vertical: Controls.ScrollBar {}
            Controls.ScrollBar.horizontal: Controls.ScrollBar {}
            delegate: Controls.ItemDelegate {
                id: cell
                required property int row
                required property int column
                required property var model
                readonly property string cellText: model.display
                readonly property int alignment: model.alignment
                readonly property var rowIdentity: model.rowIdentity
                readonly property bool selected: (root.node.props.selectable ?? false) && rowIdentity === root.node.props.selected
                objectName: "tableCell"
                implicitWidth: 160
                implicitHeight: root.rowHeight
                text: cellText
                contentItem: Controls.Label {
                    text: cell.cellText
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    horizontalAlignment: cell.alignment
                    verticalAlignment: Text.AlignVCenter
                    color: cell.selected ? root.palette.highlightedText : root.palette.text
                }
                leftPadding: 8
                rightPadding: 8
                background: Rectangle { color: cell.selected ? root.palette.highlight : cell.row % 2 ? root.palette.alternateBase : root.palette.base }
                Accessible.role: Accessible.Cell
                Accessible.name: String(root.columns[column]?.title ?? "") + ": " + cellText
                Accessible.selected: selected
                onClicked: {
                    root.forceActiveFocus()
                    root.choose(row, false)
                }
                TapHandler { onDoubleTapped: root.choose(cell.row, true) }
                HoverHandler { id: hover }
                Controls.ToolTip {
                    id: cellTip
                    visible: hover.hovered && cell.contentItem.truncated
                    text: cell.cellText
                    font: Typography.resolved(root.font)
                    palette: root.palette
                    contentItem: Controls.Label {
                        text: cellTip.text
                        textFormat: Text.PlainText
                        color: cellTip.palette.toolTipText
                    }
                }
            }
        }
        Controls.Label {
            anchors.centerIn: parent
            width: parent.width
            visible: text.length > 0
            text: dataModel.error
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
        }
    }
}
