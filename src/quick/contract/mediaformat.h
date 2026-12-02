// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uicontract_export.h>
#include <QByteArray>
#include <QByteArrayView>

namespace a2ui::quick::contract {
// Returns a fixed filename suffix for a bounded, self-contained container.
// An empty result refuses malformed, linked, or unrecognized content.
A2UICONTRACT_EXPORT QByteArray mediaFormat(QByteArrayView bytes);
}
