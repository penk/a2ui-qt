// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <quick/registry/a2uicatalog.h>

namespace catalogsample {
inline QString id() { return QStringLiteral("urn:a2ui-qt:sample:hmi:1"); }
void registerComponents(a2ui::quick::A2uiCatalog &);
a2ui::Catalog install(QQmlEngine *);
/// Installs owned schema/implementation copies together before messages. Throws on failure.
void install(a2ui::MessageProcessor &, QQmlEngine *);
QJsonObject document();
}
