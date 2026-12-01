// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "transport.h"
#include <QJsonDocument>
#include <QStringConverter>

namespace a2ui::transport {
bool Transport::decode(const QByteArray &bytes)
{
    QStringDecoder decoder(QStringDecoder::Utf8, QStringConverter::Flag::Stateless);
    const QString decoded = decoder.decode(bytes);
    Q_UNUSED(decoded);
    if (decoder.hasError()) { emit diagnostic(QStringLiteral("Invalid UTF-8 frame")); return false; }
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(bytes, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        emit diagnostic(QStringLiteral("Expected JSON object: ") + error.errorString()); return false;
    }
    emit received(document.object());
    return true;
}
}
