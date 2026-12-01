// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <core/datamodel/datacontext.h>
#include <variant>
namespace a2ui {
struct LiteralExpr { QJsonValue value; };
struct PathExpr { QString path; };
struct CallExpr;
struct Expr { std::variant<LiteralExpr, PathExpr, std::shared_ptr<const CallExpr>> ast; };
struct CallExpr {
    QString name;
    std::optional<QString> catalogId;
    QList<QPair<QString, Expr>> args;
};
struct ExpressionTemplate { QList<std::variant<QString, Expr>> parts; };
A2UICORE_EXPORT ExpressionTemplate parseExpressionTemplate(QStringView);
// Actual-read hook shared by AST evaluation and function contexts. Functions
// can call read() for hidden dependencies and record their own stream identity.
class DependencyReader {
public:
    DependencyReader(DataContext context, DependencySet &dependencies) : m_context(std::move(context)), m_dependencies(dependencies) {}
    QJsonValue read(QStringView path) {
        m_dependencies.paths.insert(m_context.resolvePath(path)); return m_context.get(path);
    }
    void functionStream(QString identity) { m_dependencies.functionStreams.insert(std::move(identity)); }
private:
    DataContext m_context;
    DependencySet &m_dependencies;
};
}
