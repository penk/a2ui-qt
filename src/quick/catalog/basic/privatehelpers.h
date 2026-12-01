// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <quick/contract/temporalvalue.h>
#include <quick/contract/typography.h>
#include <quick/contract/mediaguard.h>

namespace a2ui::quick {
// Basic implementation details; component authors import only A2UI.Contract.
struct BasicTemporalValue {
    Q_GADGET
    QML_FOREIGN(contract::TemporalValue)
    QML_NAMED_ELEMENT(TemporalValue)
    QML_SINGLETON
};
struct BasicTypography {
    Q_GADGET
    QML_FOREIGN(contract::Typography)
    QML_NAMED_ELEMENT(Typography)
    QML_SINGLETON
};
struct BasicMediaGuard {
    Q_GADGET
    QML_FOREIGN(contract::MediaGuard)
    QML_NAMED_ELEMENT(MediaGuard)
};
}
