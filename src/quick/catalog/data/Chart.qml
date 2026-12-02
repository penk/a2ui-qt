// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import A2UI.Data
import QtQuick.Controls as Controls
import A2UI.Contract

Controls.Control {
    id: root
    required property Node node
    property string kind: "line"
    readonly property Component fallbackRenderer: Component { ShapePlot {} }
    readonly property bool compact: kind === "spark"
    readonly property bool pie: kind === "pie"
    readonly property bool horizontal: !pie && kind === "bar" && (node.props.horizontal ?? false)
    readonly property bool stacked: node.props.stacked ?? false
    readonly property string axis: node.props.axis ?? (kind === "bar" ? "category" : "number")
    readonly property var geometry: pie ? ChartGeometry.pie(node.props.values ?? [])
        : ChartGeometry.build(node.props.series ?? [], axis, kind === "bar", stacked)
    readonly property var points: geometry.points ?? []
    readonly property var names: geometry.names ?? []
    readonly property real contractMargin: 8
    readonly property real contractMinimumWidth: compact ? 80 : 200
    FontMetrics { id: metrics; font: root.font }
    readonly property real plotInset: Math.min(Math.max(8, metrics.height / 2 + 2), plot.width / 4, plot.height / 4)
    readonly property rect plotRect: Qt.rect(plot.x + plotInset, plot.y + plotInset,
        Math.max(0, plot.width - 2 * plotInset), Math.max(0, plot.height - 2 * plotInset))
    readonly property real pieRadius: Math.max(0, Math.min(plotRect.width, plotRect.height) / 2 - 2)
    property int currentPoint: -1
    readonly property string title: node.props.title ?? ""
    readonly property string summary: geometry.error || qsTr("%1. %2 series, %3 values. Use arrow keys to read values.").arg(title).arg(names.length).arg(points.length)
    readonly property string currentText: currentPoint >= 0 && currentPoint < points.length ? pointText(points[currentPoint]) : summary
    implicitWidth: compact ? 160 : 400
    implicitHeight: compact ? 48 : Math.max(300, topPadding + bottomPadding + 120
        + (heading.visible ? heading.implicitHeight + 4 : 0)
        + metrics.height + 4
        + (legend.visible ? legend.implicitHeight + 8 : 0) + (pie ? 0 : metrics.height + 4))
    padding: compact ? 2 : 8
    activeFocusOnTab: true
    background: Rectangle { color: root.palette.base }
    function seriesColor(index) { return ChartGeometry.color(index, palette.base) }
    function numeric(value) { return Number(value).toLocaleString(Qt.locale(), 'g', 6) }
    function axisText(value, full = false) {
        if (axis === "date") {
            const date = new Date(Number(value))
            const span = (geometry.xMaximum ?? 0) - (geometry.xMinimum ?? 0)
            if (full && span >= 3600000) return Qt.locale().toString(date, Locale.ShortFormat)
            const format = span < 60000 ? "HH:mm:ss.zzz" : span < 3600000 ? "HH:mm:ss"
                : span < 86400000 * 2 ? "HH:mm" : span < 86400000 * 365 ? "dd MMM" : "MMM yyyy"
            return Qt.locale().toString(date, full ? "dd MMM yyyy " + format : format)
        }
        return axis === "category" ? String(value) : numeric(value)
    }
    function pointText(point) {
        if (!point) return ""
        return pie ? (point.label + ": " + numeric(point.value))
             : ((point.series + 1) + ". " + names[point.series] + ", " + axisText(axis === "date" ? point.x : point.label, true) + ": " + numeric(point.value))
    }
    function pointCategory(point) {
        return kind === "bar" && !stacked
            ? point.nx + (0.8 * (point.series + 0.5) / names.length - 0.4) / geometry.slots : point.nx
    }
    function movePoint(delta) {
        if (points.length) currentPoint = Math.max(0, Math.min(points.length - 1, currentPoint + delta))
    }
    Keys.onLeftPressed: movePoint(mirrored ? 1 : -1)
    Keys.onRightPressed: movePoint(mirrored ? -1 : 1)
    Keys.onUpPressed: movePoint(-1)
    Keys.onDownPressed: movePoint(1)
    Keys.onPressed: event => {
        if (event.key === Qt.Key_Home) { currentPoint = points.length ? 0 : -1; event.accepted = true }
        else if (event.key === Qt.Key_End) { currentPoint = points.length - 1; event.accepted = true }
    }
    onCurrentPointChanged: {
        if (activeFocus && currentPoint >= 0) Accessible.announce(currentText, Accessible.Polite)
    }
    onPointsChanged: currentPoint = Math.min(currentPoint, points.length - 1)
    contentItem: Item {
        objectName: "chartSummary"
        Accessible.role: Accessible.Graphic
        Accessible.name: root.summary
        Accessible.description: root.currentText
        Controls.Label {
            id: heading
            objectName: "chartTitle"
            width: parent.width
            text: root.title
            textFormat: Text.PlainText
            elide: Text.ElideRight
            visible: !root.compact && text.length > 0
        }
        Controls.Label {
            id: readout
            objectName: "chartValueReadout"
            height: metrics.height
            y: heading.visible ? heading.height + 2 : 0
            width: parent.width
            text: root.currentText
            textFormat: Text.PlainText
            visible: !root.compact && root.activeFocus && root.currentPoint >= 0
            elide: Text.ElideRight
        }
        ChartAxes {
            anchors.fill: parent
            chart: root
            visible: !root.compact && !root.pie && !root.geometry.error
        }
        Item {
            id: plot
            objectName: "chartPlot"
            x: root.compact || root.pie ? 0 : 64
            y: root.compact ? 0 : readout.y + readout.height + 4
            width: Math.max(0, parent.width - x - 8)
            height: Math.max(0, parent.height - y - (legend.visible ? legend.height + 8 : 0)
                - (root.compact || root.pie ? 0 : metrics.height + 4))
            visible: !root.geometry.error
            clip: true
            Loader {
                objectName: "chartRenderer"
                x: root.plotInset
                y: root.plotInset
                width: root.plotRect.width
                height: root.plotRect.height
                clip: true
                property var chart: root
                sourceComponent: ChartBackend.renderer
            }
            Repeater {
                model: root.pie ? 0 : root.points.length
                delegate: Rectangle {
                    required property int index
                    readonly property var point: root.points[index]
                    objectName: "chartPoint"
                    x: root.plotInset + (root.horizontal ? 1 - point.ny : root.mirrored ? 1 - root.pointCategory(point) : root.pointCategory(point)) * root.plotRect.width - width / 2
                    y: root.plotInset + (root.horizontal ? root.pointCategory(point) : point.ny) * root.plotRect.height - height / 2
                    width: index === root.currentPoint ? 10 : 6
                    height: width
                    radius: point.series % 2 === 0 ? width / 2 : 0
                    color: ChartGeometry.color(point.series, root.palette.base)
                    border.color: root.palette.base
                    border.width: 1
                    Accessible.role: Accessible.StaticText
                    Accessible.name: root.pointText(point)
                }
            }
            MouseArea {
                anchors.fill: parent
                hoverEnabled: true
                onPositionChanged: mouse => {
                    if (root.pie) {
                        const angle = (Math.atan2(mouse.y - height / 2, mouse.x - width / 2) * 180 / Math.PI + 450) % 360 - 90
                        root.currentPoint = root.points.findIndex(p => angle >= p.start && angle < p.start + p.sweep)
                    } else {
                        let nearest = -1
                        let distance = 144
                        for (let i = 0; i < root.points.length; ++i) {
                            const p = root.points[i]
                            const px = (root.horizontal ? 1 - p.ny : root.mirrored ? 1 - root.pointCategory(p) : root.pointCategory(p)) * root.plotRect.width + root.plotInset
                            const py = (root.horizontal ? root.pointCategory(p) : p.ny) * root.plotRect.height + root.plotInset
                            if (root.kind === "bar") {
                                const category = root.horizontal ? (mouse.y - root.plotInset) / root.plotRect.height : root.mirrored ? 1 - (mouse.x - root.plotInset) / root.plotRect.width : (mouse.x - root.plotInset) / root.plotRect.width
                                const value = root.horizontal ? 1 - (mouse.x - root.plotInset) / root.plotRect.width : (mouse.y - root.plotInset) / root.plotRect.height
                                const half = 0.4 / root.geometry.slots / (root.stacked ? 1 : root.names.length)
                                if (Math.abs(category - root.pointCategory(p)) <= half && value >= Math.min(p.ny, p.base) && value <= Math.max(p.ny, p.base)) {
                                    nearest = i
                                    break
                                }
                            }
                            const d = Math.pow(px - mouse.x, 2) + Math.pow(py - mouse.y, 2)
                            if (d < distance) { nearest = i; distance = d }
                        }
                        root.currentPoint = nearest
                    }
                }
                onClicked: root.forceActiveFocus()
                Controls.ToolTip {
                    id: pointTip
                    visible: parent.containsMouse && root.currentPoint >= 0
                    text: root.currentText
                    font: Typography.resolved(root.font)
                    palette: root.palette
                    contentItem: Controls.Label {
                        text: pointTip.text
                        textFormat: Text.PlainText
                        color: pointTip.palette.toolTipText
                    }
                }
            }
        }
        Flow {
            id: legend
            objectName: "chartLegend"
            anchors.bottom: parent.bottom
            width: parent.width
            spacing: 8
            visible: !root.compact && (root.node.props.legend ?? true)
            Repeater {
                model: root.names.length
                delegate: Controls.Label {
                    required property int index
                    objectName: "chartLegendEntry"
                    width: Math.min(implicitWidth, legend.width)
                    elide: Text.ElideRight
                    text: (index + 1) + ". " + root.names[index]
                    textFormat: Text.PlainText
                    color: ChartGeometry.color(index, root.palette.base)
                    Accessible.name: root.pie ? root.pointText(root.points[index]) : text
                }
            }
        }
        Controls.Label {
            anchors.centerIn: parent
            width: parent.width
            text: root.geometry.error || ""
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
            visible: text.length > 0
        }
    }
}
