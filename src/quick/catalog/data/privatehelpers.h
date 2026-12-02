// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <quick/contract/typography.h>

namespace a2ui::quick::data {
struct DataTypography {
    Q_GADGET
    QML_FOREIGN(contract::Typography)
    QML_NAMED_ELEMENT(Typography)
    QML_SINGLETON
};
}
