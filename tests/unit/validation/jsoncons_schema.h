// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

// Test-only interface for the frozen comparator.
#pragma once
#include <a2uicore_export.h>
#include <core/common/errors.h>
#include <QJsonValue>
#include <QMap>
#include <QUrl>
#include <memory>

namespace a2ui::crosscheck {
using a2ui::SchemaIssue;
using a2ui::A2uiError;
using a2ui::A2uiCatalogError;
using a2ui::A2uiValidationError;
using a2ui::A2uiRecursionError;
using Schema = QJsonValue;
class SchemaProgram;
struct CompiledSchema { std::shared_ptr<const SchemaProgram> program; };
struct SchemaLimits {
    qsizetype instanceDepth = 50;
    qsizetype schemaDepth = 100;
    qsizetype maxNodes = 200000;
    qsizetype maxBytes = 4 * 1024 * 1024;
    quint64 work = 200000;
    qsizetype maxIssues = 64;
};
class A2UICORE_EXPORT SchemaRegistry {
public:
    void add(QUrl retrievalUri, Schema schema);
    Schema resolve(QUrl absoluteRef) const;
    static SchemaRegistry bundled();
    static QByteArray bundledBytes(QStringView name);
private:
    struct Document;
    QMap<QString, std::shared_ptr<Document>> m_documents;
    friend class SchemaValidator;
};
// Value interface. All backend types, options and compiled programs live in .cpp.
class A2UICORE_EXPORT SchemaValidator {
public:
    explicit SchemaValidator(SchemaLimits limits = {});
    virtual ~SchemaValidator();
    virtual CompiledSchema compile(Schema, const SchemaRegistry &) const;
    virtual QList<SchemaIssue> validate(const CompiledSchema &, QJsonValue,
                                       bool assertFormats = false) const;
    bool isValid(const CompiledSchema &, QJsonValue, bool assertFormats = false,
                 quint64 *visits = nullptr) const;
private:
    SchemaLimits m_limits;
};
}
