// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "harness.h"
namespace quicktest { struct Pipeline; }
namespace conformance::e2e {
QJsonObject markdownText(const QString &);
QJsonObject renderedText(quicktest::Pipeline &, const QString &);
void assertMarkdownText(const QString &actual, const QString &expected);
void assertScenario(const QJsonObject &);
void assertViewTrees(quicktest::Pipeline &, const QJsonObject &);
void applyUiOp(quicktest::Pipeline &, const QJsonObject &);
void assertOutbound(const QJsonArray &, const QJsonArray &);
bool processTurnWire(quicktest::Pipeline &, const QJsonObject &);
void assertTurnEvents(quicktest::Pipeline &, const QJsonObject &);
Outcome run(const Case &);
}
