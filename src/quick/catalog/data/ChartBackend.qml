// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

pragma Singleton
import QtQuick

QtObject {
    property Component renderer: Component { ShapePlot {} }
}
