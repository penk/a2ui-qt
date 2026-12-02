// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtGraphs

Item {
    id: root
    readonly property var chart: parent.chart
    property var lines: []
    property bool ready: false
    property bool plotAreaAvailable: false
    readonly property bool itemBars: bars && (chart.horizontal || (chart.geometry.minimum ?? 0) < 0)
    readonly property bool bars: chart.kind === "bar"
    readonly property real divisor: Math.max(Math.abs(chart.geometry.minimum ?? 1), Math.abs(chart.geometry.maximum ?? 1), Number.MIN_VALUE)
    GraphsView {
        id: graph
        objectName: "dataGraphsView"
        x: root.chart.pie ? (parent.width - width) / 2 : 0
        y: root.chart.pie ? (parent.height - height) / 2 : 0
        width: root.chart.pie ? 2 * root.chart.pieRadius : parent.width
        height: root.chart.pie ? 2 * root.chart.pieRadius : parent.height
        layer.enabled: true
        layer.samples: 4
        visible: !root.itemBars
        marginLeft: root.chart.pie && root.plotAreaAvailable ? 0 : -60
        marginRight: root.chart.pie && !root.plotAreaAvailable ? -60 : 0
        marginTop: 0
        // Qt 6.8 reserves an axis label area even for hidden labels.
        marginBottom: root.chart.pie ? 0 : -40
        rotation: 0
        orientation: root.chart.horizontal ? Qt.Horizontal : Qt.Vertical
        shadowVisible: false
        theme: GraphsTheme {
            backgroundVisible: false
            plotAreaBackgroundVisible: false
            gridVisible: false
            labelsVisible: false
            axisX.mainColor: "transparent"
            axisX.subColor: "transparent"
            axisY.mainColor: "transparent"
            axisY.subColor: "transparent"
        }
        axisX: root.bars ? categoryAxis : numberAxis
        axisY: valueAxis
        ValueAxis {
            id: valueAxis
            visible: !root.chart.pie
            min: root.bars ? (root.chart.geometry.minimum ?? 0) / root.divisor : 0
            max: root.bars ? (root.chart.geometry.maximum ?? 1) / root.divisor : 1
            lineVisible: false
            labelsVisible: false
            gridVisible: false
            subGridVisible: false
            titleVisible: false
            labelDelegate: Item { property string text; implicitWidth: 0; implicitHeight: 0 }
        }
        BarSeries {
            id: barSeries
            visible: root.bars
            barsType: root.chart.stacked ? BarSeries.BarsType.Stacked : BarSeries.BarsType.Groups
            barWidth: 0.8
        }
        PieSeries {
            id: pieSeries
            visible: root.chart.pie
            pieSize: 1
            holeSize: root.chart.node.props.donut ? 0.5 : 0
        }
    }
    ValueAxis {
        id: numberAxis
        visible: !root.chart.pie
        min: 0
        max: 1
        lineVisible: false
        labelsVisible: false
        gridVisible: false
        subGridVisible: false
        titleVisible: false
        labelDelegate: Item { property string text; implicitWidth: 0; implicitHeight: 0 }
    }
    BarCategoryAxis {
        id: categoryAxis
        lineVisible: false
        labelsVisible: false
        gridVisible: false
        subGridVisible: false
        titleVisible: false
        labelDelegate: Item { property string text; implicitWidth: 0; implicitHeight: 0 }
    }
    Component { id: barFactory; BarSet {} }
    Component { id: lineFactory; LineSeries { width: 2 } }
    onWidthChanged: if (ready) Qt.callLater(root.refresh)
    onHeightChanged: if (ready) Qt.callLater(root.refresh)
    function refresh() {
        if (!ready) return
        for (const line of lines) line.visible = false
        if (chart.geometry.error) return
        if (chart.pie) {
            pieSeries.clear()
            for (const point of chart.points) {
                const slice = pieSeries.append(point.label, point.sweep)
                slice.color = chart.seriesColor(point.series)
                slice.borderColor = chart.palette.base
            }
        } else if (bars && !itemBars) {
            while (barSeries.count > chart.names.length) barSeries.remove(barSeries.count - 1)
            const slots = chart.geometry.slots
            categoryAxis.categories = Array.from({length: slots}, (_, i) => String(i))
            for (let s = 0; s < chart.names.length; ++s) {
                const source = chart.mirrored && !chart.horizontal && !chart.stacked ? chart.names.length - s - 1 : s
                const values = Array(slots).fill(0)
                for (const point of chart.points) if (point.series === source)
                    values[chart.mirrored && !chart.horizontal ? slots - point.slot - 1 : point.slot] = point.value / divisor
                let set = s < barSeries.count ? barSeries.at(s) : null
                if (!set) {
                    set = barFactory.createObject(root)
                    barSeries.append(set)
                }
                set.label = chart.names[source]
                set.values = values
                set.color = chart.seriesColor(source)
                set.borderColor = chart.palette.base
            }
        } else if (!bars) {
            let path = null
            let last = null
            const paths = []
            for (const segment of chart.geometry.segments) {
                if (!last || segment.series !== last.series || segment.x1 !== last.x2 || segment.y1 !== last.y2) {
                    path = {series: segment.series, points: [Qt.point(chart.mirrored ? 1 - segment.x1 : segment.x1, 1 - segment.y1)]}
                    paths.push(path)
                }
                path.points.push(Qt.point(chart.mirrored ? 1 - segment.x2 : segment.x2, 1 - segment.y2))
                last = segment
            }
            for (let i = 0; i < paths.length; ++i) {
                if (i >= lines.length) {
                    const line = lineFactory.createObject(root)
                    graph.addSeries(line)
                    lines.push(line)
                }
                lines[i].color = chart.seriesColor(paths[i].series)
                lines[i].replace(paths[i].points)
                lines[i].visible = true
            }
        }
    }
    Loader {
        anchors.fill: parent
        active: root.itemBars
        property var chart: root.chart
        sourceComponent: root.chart.fallbackRenderer
    }
    onItemBarsChanged: if (ready) Qt.callLater(root.refresh)
    function updateMargins() {
        if (!ready || chart.pie || !plotAreaAvailable) return
        const area = graph["plotArea"]
        if (area.width <= 0 || area.height <= 0) return
        const left = area.x - graph.marginLeft
        const bottom = graph.height - area.y - area.height - graph.marginBottom
        if (Math.abs(graph.marginLeft + left) > 0.01) graph.marginLeft = -left
        if (Math.abs(graph.marginBottom + bottom) > 0.01) graph.marginBottom = -bottom
    }
    Connections {
        target: root.plotAreaAvailable ? graph : null
        function onPlotAreaChanged() { Qt.callLater(root.updateMargins) }
    }
    Connections {
        target: root.chart
        enabled: root.ready
        function onGeometryChanged() { Qt.callLater(root.refresh) }
        function onPaletteChanged() { Qt.callLater(root.refresh) }
        function onMirroredChanged() { Qt.callLater(root.refresh) }
    }
    Component.onCompleted: {
        plotAreaAvailable = "plotArea" in graph
        ready = true
        Qt.callLater(refresh)
        Qt.callLater(updateMargins)
    }
    Component.onDestruction: ready = false
}
