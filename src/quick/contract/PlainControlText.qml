// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls as Controls

// Native controls retain their backgrounds, indicators, input and accessibility.
// Their text content is explicitly data: no AutoText and no mnemonic stripping.
// Label keeps the host style's text colour.
Controls.Label {
    required property var control
    property bool reserveIndicator: false
    property bool centered: false
    textFormat: Text.PlainText
    text: control.text
    font: control.font
    horizontalAlignment: centered ? Text.AlignHCenter : Text.AlignLeft
    verticalAlignment: Text.AlignVCenter
    elide: Text.ElideRight
    leftPadding: reserveIndicator && control.indicator && !control.mirrored
        ? control.indicator.width + control.spacing : 0
    rightPadding: reserveIndicator && control.indicator && control.mirrored
        ? control.indicator.width + control.spacing : 0
}
