// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <core/datamodel/jsonpointer.h>
#include <core/common/reactive.h>
#include <QJsonObject>
#include <QSet>
#include <optional>
#include <map>
namespace a2ui {
struct EvaluationMemory;
struct PropertyPlan;
class Catalog;
struct AgentCallState;
class DeferredFunctionResult;
struct DeferredCallState;
enum class AgentCallStatus { Pending, Answered, Failed, Cancelled };
enum class EvaluationUse { Binding, Check, Action, OneShot, TemplatePart, AgentCall };
enum class Caller { Renderer, Agent };
enum class EvaluationCoercion { None, String, Number, Boolean, StringList };
struct EvaluationOptions {
    EvaluationUse use = EvaluationUse::OneShot;
    Caller caller = Caller::Renderer;
    bool userActivated = false;
    EvaluationCoercion coercion = EvaluationCoercion::None;
    std::shared_ptr<EvaluationMemory> memory;
    QString errorContext;
    std::shared_ptr<const PropertyPlan> valuePlan;
    std::shared_ptr<const Catalog> valueCatalog;
    bool remoteSnapshot = false; // Press-time checks reuse mount answers; never route.
    EvaluationOptions(EvaluationUse u = EvaluationUse::OneShot, Caller c = Caller::Renderer,
                      bool activated = false, EvaluationCoercion coerce = EvaluationCoercion::None)
        : use(u), caller(c), userActivated(activated), coercion(coerce) {}
};
struct DependencySet {
    QSet<JsonPointer> paths;
    QSet<QString> functionStreams;
    void merge(const DependencySet &other) { paths.unite(other.paths); functionStreams.unite(other.functionStreams); }
    bool operator==(const DependencySet &) const = default;
};
// Shared by snapshots of one evaluation; releasing a live binding's charge is
// explicit so external snapshots cannot keep consuming its surface allowance.
struct TextAllocation;
struct Evaluation {
    QJsonValue value = QJsonValue(QJsonValue::Undefined);
    DependencySet dependencies;
    QHash<JsonPointer, QJsonValue> pathValues;
    std::weak_ptr<EvaluationMemory> callMemory;
    bool pending = false;
    bool cancelled = false;
    std::shared_ptr<TextAllocation> textAllocation;
    std::optional<A2uiErrorInfo> failure;
    // Catalog-provided presentation fallback, separate from the condition's
    // optional explicit message. CheckRule.message takes precedence over it.
    QString defaultValidationMessage;
    QMap<QString, std::shared_ptr<StateSource<QJsonValue>>> streams;
    std::map<QString, std::weak_ptr<AgentCallState>> agentCalls;
    QMap<QString, std::shared_ptr<StateSource<AgentCallStatus>>> agentStreams;
    QMap<QString, std::weak_ptr<DeferredCallState>> deferredCalls;
    QMap<QString, std::shared_ptr<DeferredFunctionResult>> deferredStreams;
    bool operator==(const Evaluation &other) const {
        return value == other.value && dependencies == other.dependencies && pending == other.pending && cancelled == other.cancelled && failure == other.failure
            && defaultValidationMessage == other.defaultValidationMessage;
    }
};
struct A2UICORE_EXPORT ValidationResult {
    bool valid = true;
    std::optional<QString> code, message;
    QString severity = QStringLiteral("error");
    QJsonObject extra;
    QJsonObject json() const;
};
}
