// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import A2UI.Data
import QtQuick.Shapes

Item {
    id: root
    readonly property var chart: parent.chart
    layer.enabled: GraphicsInfo.api !== GraphicsInfo.Software
    layer.samples: 4
    function lines(series) {
        return (chart.geometry.segments ?? []).filter(s => s.series === series).map(s => [
            Qt.point((chart.mirrored ? 1 - s.x1 : s.x1) * width, s.y1 * height),
            Qt.point((chart.mirrored ? 1 - s.x2 : s.x2) * width, s.y2 * height)])
    }
    Repeater {
        model: root.chart.kind === "line" || root.chart.kind === "spark" ? root.chart.names.length : 0
        delegate: Shape {
            required property int index
            anchors.fill: parent
            preferredRendererType: Shape.GeometryRenderer
            antialiasing: true
            ShapePath {
                strokeColor: ChartGeometry.color(index, root.chart.palette.base)
                strokeWidth: 2
                fillColor: "transparent"
                PathMultiline { paths: root.lines(index) }
            }
        }
    }
    Repeater {
        model: root.chart.kind === "bar" ? root.chart.points : []
        delegate: Rectangle {
            required property var modelData
            readonly property real thickness: Math.max(1, (root.chart.horizontal ? root.height : root.width) / root.chart.geometry.slots * 0.8 / (root.chart.stacked ? 1 : root.chart.names.length))
            readonly property real groupCenter: root.chart.stacked ? 0 : (modelData.series + 0.5 - root.chart.names.length / 2) * thickness
            readonly property real offset: (root.chart.mirrored && !root.chart.horizontal ? -groupCenter : groupCenter) - thickness / 2
            readonly property real category: (root.chart.mirrored && !root.chart.horizontal ? 1 - modelData.nx : modelData.nx) * (root.chart.horizontal ? root.height : root.width)
            x: root.chart.horizontal ? (1 - Math.max(modelData.ny, modelData.base)) * root.width : category + offset
            y: root.chart.horizontal ? category + offset : Math.min(modelData.ny, modelData.base) * root.height
            width: root.chart.horizontal ? Math.abs(modelData.ny - modelData.base) * root.width : thickness
            height: root.chart.horizontal ? thickness : Math.abs(modelData.ny - modelData.base) * root.height
            color: ChartGeometry.color(modelData.series, root.chart.palette.base)
            border.color: root.chart.palette.base
            border.width: 1
        }
    }
    Repeater {
        model: root.chart.pie ? root.chart.points : []
        delegate: Shape {
            id: slice
            objectName: "pieSlice"
            required property var modelData
            anchors.fill: parent
            readonly property real r: root.chart.pieRadius
            preferredRendererType: Shape.GeometryRenderer
            antialiasing: true
            ShapePath {
                strokeWidth: 1
                strokeColor: root.chart.palette.base
                fillColor: ChartGeometry.color(modelData.series, root.chart.palette.base)
                startX: slice.width / 2
                startY: slice.height / 2
                PathLine {
                    x: slice.width / 2 + slice.r * Math.cos(modelData.start * Math.PI / 180)
                    y: slice.height / 2 + slice.r * Math.sin(modelData.start * Math.PI / 180)
                }
                PathAngleArc {
                    moveToStart: false
                    centerX: slice.width / 2
                    centerY: slice.height / 2
                    radiusX: slice.r
                    radiusY: slice.r
                    startAngle: modelData.start
                    sweepAngle: modelData.sweep
                }
                PathLine { x: slice.width / 2; y: slice.height / 2 }
            }
        }
    }
    Rectangle {
        anchors.centerIn: parent
        width: root.chart.pieRadius
        height: width
        radius: width / 2
        color: root.chart.palette.base
        visible: root.chart.pie && (root.chart.node.props.donut ?? false)
    }
}
