// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uicore_export.h>
#include <QJsonObject>
#include <QStringView>

namespace a2ui {
// Resolved JSON arguments only; no DataContext, model, activation or side effects.
// localeName is a BCP47 locale, with deterministic en-US as the basic default.
A2UICORE_EXPORT QJsonValue evaluateValueFunction(QStringView name, const QJsonObject &args,
                                                QStringView localeName = u"en-US");
A2UICORE_EXPORT QJsonValue formatNumber(const QJsonObject &, QStringView localeName = u"en-US");
A2UICORE_EXPORT QJsonValue formatCurrency(const QJsonObject &, QStringView localeName = u"en-US");
A2UICORE_EXPORT QJsonValue formatDate(const QJsonObject &, QStringView localeName = u"en-US");
A2UICORE_EXPORT QJsonValue pluralize(const QJsonObject &, QStringView localeName = u"en-US");
}
