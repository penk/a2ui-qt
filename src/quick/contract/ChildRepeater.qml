// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick

// Repeater itself has no layout footprint. Its delegates become siblings.
// Delegates receive the model's required Node node and optional index roles.
Repeater { }
