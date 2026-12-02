// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls as Controls

Item {
    id: root
    required property var chart
    FontMetrics { id: metrics; font: root.chart.font }
    function labels(ticks, alongX, category) {
        const plot = chart.plotRect
        const entries = ticks.map(tick => {
            const text = category ? chart.axisText(tick.label ?? tick.value) : chart.numeric(tick.value)
            const at = category && !chart.horizontal && chart.mirrored ? 1 - tick.at : tick.at
            const extent = alongX ? Math.min(width, metrics.advanceWidth(text) + 4) : Math.min(60, plot.x - 4)
            const center = alongX ? plot.x + at * plot.width
                : plot.y + (category ? at : 1 - at) * plot.height
            return {at: tick.at, text: text, extent: extent,
                position: alongX ? Math.max(0, Math.min(width - extent, center - extent / 2)) : center - metrics.height / 2}
        }).sort((a, b) => a.position - b.position)
        const result = []
        let end = -Infinity
        for (const entry of entries) {
            if (entry.position < end + (alongX ? 8 : 2)) continue
            result.push(entry)
            end = entry.position + (alongX ? entry.extent : metrics.height)
        }
        return result
    }
    Repeater {
        model: root.chart.geometry.ticks ?? []
        delegate: Rectangle {
            required property var modelData
            objectName: "chartGridLine"
            readonly property real at: modelData.at
            x: root.chart.plotRect.x + (root.chart.horizontal ? at * root.chart.plotRect.width : 0)
            y: root.chart.plotRect.y + (root.chart.horizontal ? 0 : (1 - at) * root.chart.plotRect.height)
            width: root.chart.horizontal ? 1 : root.chart.plotRect.width
            height: root.chart.horizontal ? root.chart.plotRect.height : 1
            color: root.chart.palette.mid
            opacity: 0.4
        }
    }
    Repeater {
        model: root.labels(root.chart.geometry.ticks ?? [], root.chart.horizontal, false)
        delegate: Controls.Label {
            required property var modelData
            objectName: "chartValueTick"
            readonly property real at: modelData.at
            text: modelData.text
            textFormat: Text.PlainText
            font: root.chart.font
            width: modelData.extent
            height: metrics.height
            horizontalAlignment: root.chart.horizontal ? Text.AlignHCenter : Text.AlignRight
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            x: root.chart.horizontal ? modelData.position : 0
            y: root.chart.horizontal ? (root.chart.plotRect.y + root.chart.plotRect.height) + root.chart.plotInset : modelData.position
            Accessible.name: text
        }
    }
    Repeater {
        model: root.labels(root.chart.geometry.xTicks ?? [], !root.chart.horizontal, true)
        delegate: Controls.Label {
            required property var modelData
            objectName: "chartCategoryTick"
            readonly property real at: modelData.at
            text: modelData.text
            textFormat: Text.PlainText
            font: root.chart.font
            width: modelData.extent
            height: metrics.height
            horizontalAlignment: root.chart.horizontal ? Text.AlignRight : Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            x: root.chart.horizontal ? 0 : modelData.position
            y: root.chart.horizontal ? modelData.position : (root.chart.plotRect.y + root.chart.plotRect.height) + root.chart.plotInset
            Accessible.name: text
        }
    }
}
