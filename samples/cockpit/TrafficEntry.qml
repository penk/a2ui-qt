// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
Item {
    required property string message
    required property color ink
    required property color muted
    required property color accent
    implicitHeight: label.implicitHeight + 16
    Rectangle { x: 0; y: 5; width: 5; height: 5; radius: 2.5; color: accent }
    Text { textFormat: Text.PlainText; id: label; x: 17; width: parent.width - 17; text: message;  wrapMode: Text.Wrap; maximumLineCount: 3; elide: Text.ElideRight; lineHeight: 1.3; font.pixelSize: 12; color: ink }
    Rectangle { x: 2; y: 17; width: 1; height: Math.max(0, parent.height - 18); color: muted; opacity: 0.3 }
}
