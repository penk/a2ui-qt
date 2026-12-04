// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <core/processing/surfaceaccess.h>
#include "datacontext.h"
#include <core/expressions/expression.h>
#include <core/processing/surface.h>
#include <core/common/identifier.h>
#include <core/common/activation.h>
#include <core/processing/rpchandler.h>
#include <core/processing/agentcalls.h>
#include <QJsonArray>
#include <QJsonDocument>
#include <QVarLengthArray>
#include <map>
#include <type_traits>

namespace a2ui {
namespace {
class TextLimitError final : public RpcLimitError {
public:
    TextLimitError() : RpcLimitError(QStringLiteral("Surface evaluated text byte limit exceeded")) {}
};
static qsizetype stringUnits(QJsonValue value)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    return value.toStringView().visit([](auto text) -> qsizetype {
        if constexpr (std::is_same_v<decltype(text), QUtf8StringView>) {
            qsizetype units = 0;
            for (const auto byte : text) {
                const auto c = static_cast<unsigned char>(byte);
                if (c >= 0xf0) units += 2;
                else if ((c & 0xc0) != 0x80) ++units;
            }
            return units;
        } else return text.size();
    });
#else
    return value.toString().size();
#endif
}
static qsizetype textBytes(QJsonValue value)
{
    if (value.isString()) return stringUnits(value) * 2;
    qsizetype bytes = 0;
    if (value.isArray()) {
        for (const auto &child : value.toArray()) bytes += textBytes(child);
    } else if (value.isObject()) {
        const auto object = value.toObject();
        for (auto it = object.begin(); it != object.end(); ++it)
            bytes += it.key().size() * 2 + textBytes(it.value());
    }
    return bytes;
}
}
struct TextAllocation {
    std::shared_ptr<SurfaceLifetime> lifetime;
    quint64 id = 0;
    qsizetype bytes = 0;
    explicit TextAllocation(std::shared_ptr<SurfaceLifetime> s) : lifetime(std::move(s)) {}
    ~TextAllocation() {
        release();
        if (lifetime) lifetime->textAllocations.erase(id);
    }
    void release() {
        if (lifetime) lifetime->evaluatedTextBytes -= std::exchange(bytes, 0);
    }
    void check(qsizetype added) const {
        if (lifetime && !lifetime->owner) throw A2uiStateError(QStringLiteral("Surface disposed"));
        if (lifetime && added > lifetime->maxEvaluatedTextBytes - lifetime->evaluatedTextBytes)
            throw TextLimitError();
    }
    void resize(qsizetype target) {
        check(target - bytes);
        if (lifetime) {
            lifetime->evaluatedTextBytes += target - bytes;
            lifetime->peakEvaluatedTextBytes = qMax(lifetime->peakEvaluatedTextBytes, lifetime->evaluatedTextBytes);
        }
        bytes = target;
    }
    // Function results and coercions are charged unconditionally. There is no
    // search through model values, argument contents or string-sharing state.
    QJsonValue retain(QJsonValue value) {
        resize(bytes + textBytes(value));
        return value;
    }
    void seal(QJsonValue value) { resize(textBytes(value)); }
};
std::shared_ptr<void> DataContext::retainAnswer(std::shared_ptr<SurfaceLifetime> lifetime, QJsonValue value)
{
    if (!lifetime || !lifetime->owner) throw A2uiStateError(QStringLiteral("Surface disposed"));
    auto data = lifetime->owner->dataModel().retainExternal(value);
    auto text = std::make_shared<TextAllocation>(lifetime);
    text->id = ++lifetime->nextTextAllocation;
    lifetime->textAllocations.emplace(text->id, text);
    text->retain(value);
    return std::make_shared<std::pair<std::shared_ptr<void>, std::shared_ptr<TextAllocation>>>(std::move(data), std::move(text));
}
void DataContext::releaseText(Evaluation &evaluation)
{
    if (evaluation.textAllocation) evaluation.textAllocation->release();
    evaluation.textAllocation.reset();
}
void DataContext::releaseSurfaceText(SurfaceLifetime &surface)
{
    const auto allocations = std::exchange(surface.textAllocations, {});
    for (const auto &[id, weak] : allocations) {
        Q_UNUSED(id);
        if (auto allocation = weak.lock()) allocation->release();
    }
}
EvaluationCoercion DataContext::coercionFor(PropertyKind kind)
{
    switch (kind) {
    case PropertyKind::DynamicString: return EvaluationCoercion::String;
    case PropertyKind::DynamicNumber: return EvaluationCoercion::Number;
    case PropertyKind::DynamicBoolean: return EvaluationCoercion::Boolean;
    case PropertyKind::DynamicStringList: return EvaluationCoercion::StringList;
    default: return EvaluationCoercion::None;
    }
}
struct DataContext::AgentContext {
    QMap<QString, std::shared_ptr<const Catalog>> catalogs;
    std::optional<QString> defaultCatalog;
    HostFunctions host;
    mutable std::optional<A2uiErrorInfo> failure;
};
std::optional<A2uiErrorInfo> DataContext::agentFailure() const { return m_agent ? m_agent->failure : std::nullopt; }
void DataContext::recordAgentFailure(const A2uiErrorInfo &failure) const
{
    if (m_agent && (!m_agent->failure || failure.code == QLatin1String("INVALID_FUNCTION_CALL")))
        m_agent->failure = failure;
}
void DataContext::configureAgent(QMap<QString, std::shared_ptr<const Catalog>> catalogs, std::optional<QString> defaultCatalog, HostFunctions host)
{
    m_agent = std::make_shared<const AgentContext>(AgentContext{std::move(catalogs), std::move(defaultCatalog), std::move(host), {}});
}
std::shared_ptr<const Catalog> DataContext::resolveFunctionCatalog(std::optional<QString> id) const
{
    if (m_agent) {
        if (!id) id = m_agent->defaultCatalog;
        if (!id) throw A2uiCatalogError(QStringLiteral("No default catalogId"));
        if (const auto catalog = m_agent->catalogs.value(*id)) return catalog;
        throw A2uiCatalogError(QStringLiteral("Catalog not found: ") + *id);
    }
    if (const auto life = m_surface.lock(); life && life->owner) return life->owner->resolveCatalog(id);
    throw A2uiCatalogError(QStringLiteral("No surface catalog context"));
}
bool InvocationOrigin::active() const
{
    const auto lifetime = m_lifetime.lock();
    return lifetime && lifetime->owner;
}
bool InvocationOrigin::sameSurface(const InvocationOrigin &other) const
{
    const std::weak_ptr<SurfaceLifetime> empty;
    const bool present = m_lifetime.owner_before(empty) || empty.owner_before(m_lifetime);
    return present && !m_lifetime.owner_before(other.m_lifetime) && !other.m_lifetime.owner_before(m_lifetime);
}
InvocationOrigin DataContext::invocationOrigin() const
{
    InvocationOrigin origin;
    if (const auto lifetime = m_surface.lock(); lifetime && lifetime->owner) {
        origin.m_id = lifetime->owner->id();
        origin.m_lifetime = lifetime;
    }
    return origin;
}
HostFunctions DataContext::invocationHost() const
{
    if (m_agent) return m_agent->host;
    if (const auto life = m_surface.lock(); life && life->owner) return life->owner->hostFunctions();
    return {};
}
DataContext::DataContext(DataModel &model, JsonPointer scope, std::optional<qsizetype> index)
    : m_model(model.m_state), m_scheduler(model.scheduler()), m_scope(std::move(scope)), m_index(index) {}
DataContext::DataContext(DataModel &model, JsonPointer scope, SurfaceModel &surface, std::optional<qsizetype> index)
    : DataContext(model, std::move(scope), index) { m_surface = detail::SurfaceAccess::lifetime(surface); }
DataContext DataContext::nested(QStringView text, std::optional<qsizetype> index) const
{
    auto result = *this; result.m_scope = resolvePath(text); if (index) result.m_index = index; return result;
}
QJsonValue DataContext::get(QStringView text) const { return DataModel::read(m_model.lock(), resolvePath(text)); }
void DataContext::set(QStringView text, QJsonValue value) const {
    if (auto lifetime = m_surface.lock(); lifetime && !lifetime->owner) throw A2uiStateError(QStringLiteral("Surface disposed"));
    DataModel::write(m_model.lock(), resolvePath(text), std::move(value));
}
StateSubscription<QJsonValue> DataContext::subscribe(QStringView text, std::function<void(QJsonValue)> callback) const
{
    return DataModel::watch(m_model.lock(), resolvePath(text), std::move(callback));
}
FunctionInvocationContext::FunctionInvocationContext(DataContext context, EvaluationOptions options,
        std::optional<QString> catalogId, std::function<QJsonValue(QStringView)> reader,
        std::function<QJsonValue(QJsonValue)> formatter, HostFunctions &host)
    : data(std::move(context)), origin(data.invocationOrigin()), evaluation(std::move(options)), resolvedCatalogId(std::move(catalogId)),
      m_read(std::move(reader)), m_interpolate(std::move(formatter)), m_host(host)
{
}
QString FunctionInvocationContext::localeName() const { return m_host.locale; }
void FunctionInvocationContext::openUrl(QStringView text)
{
    const auto url = m_host.baseUrl.resolved(QUrl(text.toString().trimmed()));
    if ((url.scheme() != QLatin1String("https") && url.scheme() != QLatin1String("http")) || url.host().isEmpty())
        throw A2uiExpressionError(QStringLiteral("openUrl requires an http or https URL"));
    if (evaluation.use != EvaluationUse::Action || !evaluation.userActivated || !UserActivationScope::active()) throw A2uiExpressionError(QStringLiteral("openUrl requires user activation"));
    const auto handler = m_host.openUrl;
    if (!handler) throw A2uiExpressionError(QStringLiteral("openUrl host handler is disabled"));
    handler(url);
}
namespace {
class EvaluationRefusal : public A2uiExpressionError {
public: explicit EvaluationRefusal(QString message) : A2uiExpressionError(std::move(message)) {}
};
class AgentTemplateRefusal final : public A2uiExpressionError {
public: explicit AgentTemplateRefusal(QString message) : A2uiExpressionError(std::move(message)) {}
};
class Evaluator {
public:
    DataContext data;
    std::shared_ptr<SurfaceLifetime> lifetime;
    SurfaceModel *surface() const { return lifetime ? lifetime->owner : nullptr; }
    EvaluationOptions options;
    Evaluation result;
    bool executed = false;
    qsizetype visits = 0;
    qsizetype unsettled = 0;
    quint64 walk = 0;
    QString site;
    struct PendingPosition { QStringView key; const PendingPosition *parent; };
    const PendingPosition *pendingSite = nullptr;
    std::optional<QJsonValue> callRoot;
    std::shared_ptr<EvaluationMemory> *memorySlot = nullptr;
    const bool *memoryReleased = nullptr;
    int templateDepth = 0;
    QString agentArgumentFunction;
    bool deferred = false;
    RpcHandle delivery;
    Evaluator(DataContext context, std::shared_ptr<SurfaceLifetime> surface, EvaluationOptions evaluation,
              std::shared_ptr<EvaluationMemory> *slot, const bool *released)
        : data(std::move(context)), lifetime(std::move(surface)), options(std::move(evaluation)),
          memorySlot(slot), memoryReleased(released) {
        if (options.memory && options.use == EvaluationUse::Action) walk = ++options.memory->nextWalk;
    }
    bool released() const {
        // A path/literal cannot call host code or release its own binding.
        return (options.memory && options.memory->released)
            || (executed && memoryReleased && *memoryReleased);
    }
    bool canAcquire() const { return memorySlot && !released(); }
    void acquireMemory() {
        if (!canAcquire()) return;
        if (!*memorySlot) *memorySlot = std::make_shared<EvaluationMemory>();
        options.memory = *memorySlot;
    }
    template<class F> QJsonValue at(QStringView key, F &&operation) {
        if (!options.memory) {
            if (!canAcquire()) return operation();
            // Borrow keys on the stack. Ordinary bindings build no position
            // strings and allocate no call memory, including local functions.
            const PendingPosition frame{key, pendingSite};
            pendingSite = &frame;
            struct Restore {
                Evaluator &owner;
                const PendingPosition *parent;
                ~Restore() {
                    owner.pendingSite = parent;
                    if (owner.options.memory) owner.site = owner.pendingPosition();
                }
            } restore{*this, frame.parent};
            return operation();
        }
        const auto length = site.size();
        struct Restore { QString &site; qsizetype size; ~Restore() { site.resize(size); } } restore{site, length};
        site += QLatin1Char('/');
        auto segment = key.toString(); segment.replace(QLatin1Char('~'), QStringLiteral("~0")).replace(QLatin1Char('/'), QStringLiteral("~1"));
        site += segment;
        return operation();
    }
    QString pendingPosition() const {
        QVarLengthArray<QStringView, 32> keys;
        for (auto frame = pendingSite; frame; frame = frame->parent) keys.append(frame->key);
        QString position;
        for (auto it = keys.crbegin(); it != keys.crend(); ++it) {
            position += QLatin1Char('/');
            auto segment = it->toString();
            segment.replace(QLatin1Char('~'), QStringLiteral("~0")).replace(QLatin1Char('/'), QStringLiteral("~1"));
            position += segment;
        }
        return position;
    }
    std::optional<QJsonValue> remembered(QStringView suffix) const {
        if (options.use != EvaluationUse::Action || !options.memory) return {};
        const auto found = options.memory->completed.find(site + suffix.toString());
        // Only a resumed walk reuses completed work. Multiple synchronous
        // context reads/interpolations in this walk must remain fresh.
        return found == options.memory->completed.end() || found->second.walk == walk
            ? std::nullopt : std::optional<QJsonValue>(found->second.value);
    }
    QJsonValue remember(QStringView suffix, QJsonValue value) {
        if (options.use == EvaluationUse::Action && options.memory) {
            const auto position = site + suffix.toString();
            auto retained = options.memory->retainActions
                ? retainActionValue(lifetime, QJsonObject{{QStringLiteral("position"), position}, {QStringLiteral("value"), value}})
                : std::shared_ptr<void>{};
            options.memory->completed.insert_or_assign(position, EvaluationMemory::Completed{value, std::move(retained), walk});
        }
        return value;
    }
    std::shared_ptr<TextAllocation> allocation() {
        if (!result.textAllocation) {
            auto next = std::make_shared<TextAllocation>(options.caller == Caller::Agent ? nullptr : lifetime);
            if (lifetime && options.caller != Caller::Agent) {
                if (!lifetime->owner) throw A2uiStateError(QStringLiteral("Surface disposed"));
                next->id = ++lifetime->nextTextAllocation;
                lifetime->textAllocations.emplace(next->id, next);
            }
            result.textAllocation = std::move(next);
        }
        return result.textAllocation;
    }
    QJsonValue produced(QJsonValue value) {
        return allocation()->retain(std::move(value));
    }
    QJsonValue coerce(QJsonValue value, EvaluationCoercion kind) {
        switch (kind) {
        case EvaluationCoercion::String:
            return value.isString() ? value : produced(dynamicString(value));
        case EvaluationCoercion::Number: return dynamicNumber(value);
        case EvaluationCoercion::Boolean: return dynamicBoolean(value);
        case EvaluationCoercion::StringList: {
            QJsonArray output;
            for (const auto &entry : value.toArray())
                output.append(entry.isString() ? produced(entry) : coerce(entry, EvaluationCoercion::String));
            return output;
        }
        default: return value;
        }
    }
    QJsonValue read(QStringView path) {
        if (const auto cached = remembered(u"/read")) return *cached;
        const auto pointer = data.resolvePath(path);
        result.dependencies.paths.insert(pointer);
        const auto value = data.get(path);
        if (options.memory && options.use != EvaluationUse::Action && !options.remoteSnapshot)
            result.pathValues.insert(pointer, value);
        return remember(u"/read", value);
    }
    QJsonValue ast(const Expr &expr, const std::optional<QString> &catalog)
    {
        if (const auto *v = std::get_if<LiteralExpr>(&expr.ast)) return v->value;
        if (const auto *p = std::get_if<PathExpr>(&expr.ast)) return QJsonObject{{QStringLiteral("@path"), p->path}};
        const auto &c = *std::get<std::shared_ptr<const CallExpr>>(expr.ast);
        QJsonObject args;
        for (const auto &[key, value] : c.args) args.insert(key, ast(value, catalog));
        QJsonObject call{{QStringLiteral("@call"), c.name}, {QStringLiteral("args"), args}};
        if (!c.name.startsWith(QLatin1Char('@')) && catalog) call.insert(QStringLiteral("catalogId"), *catalog);
        return call;
    }
    QJsonValue evalAst(const Expr &expr, const std::optional<QString> &catalog, int depth)
    {
        if (++visits > limits::EvaluationVisits || depth > limits::ExpressionDepth) throw EvaluationRefusal(QStringLiteral("Evaluation depth/work limit exceeded"));
        if (const auto *v = std::get_if<LiteralExpr>(&expr.ast)) return v->value;
        if (const auto *p = std::get_if<PathExpr>(&expr.ast)) return read(p->path);
        const auto &c = *std::get<std::shared_ptr<const CallExpr>>(expr.ast);
        return call(ast(expr, catalog).toObject(), depth, &c.args, catalog);
    }
    QJsonValue format(QJsonValue value, const std::optional<QString> &catalog, int depth)
    {
        const auto text = allocation();
        const auto parsed = parseExpressionTemplate(dynamicString(value));
        if (value.isString() && parsed.parts.size() == 1) {
            if (const auto *literal = std::get_if<QString>(&parsed.parts.first()); literal && *literal == value.toString())
                return value;
        }
        QList<QString> pieces;
        qsizetype characters = 0;
        std::optional<A2uiErrorInfo> captured;
        for (qsizetype partIndex = 0; partIndex < parsed.parts.size(); ++partIndex) {
            const auto &part = parsed.parts[partIndex];
            QString piece;
            if (std::holds_alternative<QString>(part)) piece = std::get<QString>(part);
            else {
                ++templateDepth;
                try { piece = at(QString::number(partIndex), [&] { return coerce(evalAst(std::get<Expr>(part), catalog, depth + 1), EvaluationCoercion::String); }).toString(); }
                catch (const AgentTemplateRefusal &error) {
                    if (surface()) surface()->report(error.info());
                }
                catch (const A2uiError &error) {
                    if (options.caller == Caller::Agent) {
                        if (!captured || error.info().code == QLatin1String("INVALID_FUNCTION_CALL")) captured = error.info();
                    } else { --templateDepth; throw; }
                }
                --templateDepth;
            }
            if (piece.size() > limits::ExpressionCharacters - characters)
                throw EvaluationRefusal(QStringLiteral("Expression output size limit exceeded"));
            characters += piece.size();
            pieces.append(piece);
        }
        if (captured) throw A2uiRpcError(*captured);
        // Preflight the output allocation; retain() charges the returned value
        // at the common function boundary, just like every other function.
        text->check(characters * 2);
        QString output;
        output.reserve(characters);
        for (const auto &piece : pieces) output += piece;
        return output;
    }
    QJsonValue eval(QJsonValue value, int depth = 0)
    {
        if (++visits > limits::EvaluationVisits || depth > limits::ExpressionDepth) throw EvaluationRefusal(QStringLiteral("Evaluation depth/work limit exceeded"));
        if (result.failure) return QJsonValue(QJsonValue::Null);
        if (released()) {
            ++unsettled; result.cancelled = true;
            return QJsonValue(QJsonValue::Null);
        }
        const auto before = unsettled;
        if (value.isArray()) {
            auto array = value.toArray();
            for (qsizetype i = 0; i < array.size(); ++i) {
                auto child = at(QString::number(i), [&] { return eval(array[i], depth + 1); });
                if (child.isUndefined() && !agentArgumentFunction.isEmpty()) throw EvaluationRefusal(QStringLiteral("Function '%1' has an absent array argument").arg(agentArgumentFunction));
                array[i] = child;
            }
            return unsettled != before ? QJsonValue(QJsonValue::Null) : QJsonValue(array);
        }
        if (!value.isObject()) return value;
        const auto object = value.toObject();
        if (object.contains(QStringLiteral("@path"))) {
            if (object.size() != 1 || !object.value(QStringLiteral("@path")).isString()) throw EvaluationRefusal(QStringLiteral("Invalid @path binding"));
            return read(object.value(QStringLiteral("@path")).toString());
        }
        if (object.contains(QStringLiteral("@call"))) return call(object, depth);
        QJsonObject output;
        for (auto it = object.begin(); it != object.end(); ++it) {
            const auto key = it.key();
            if (key.startsWith(QLatin1Char('@')) && !key.startsWith(QLatin1String("@@"))) throw EvaluationRefusal(QStringLiteral("INVALID_RESERVED_KEY: ") + key);
            if (key == QLatin1String("__proto__") || key == QLatin1String("constructor") || key == QLatin1String("prototype")) throw EvaluationRefusal(QStringLiteral("Forbidden prototype key: ") + key);
            auto resolved = at(key, [&] { return eval(it.value(), depth + 1); });
            if (options.caller == Caller::Agent && resolved.isUndefined()) resolved = QJsonValue(QJsonValue::Null);
            output.insert(key.startsWith(QLatin1String("@@")) ? key.mid(1) : key, resolved);
        }
        return unsettled != before ? QJsonValue(QJsonValue::Null) : QJsonValue(output);
    }
    QJsonValue checkedValue(const PropertyPlan &plan, QJsonValue value, const Catalog &catalog)
    {
        try { return PayloadValidator(catalog).coerce(plan, value); }
        catch (const A2uiValidationError &error) { throw EvaluationRefusal(error.info().message); }
    }
    QJsonValue planned(const PropertyPlan &p, QJsonValue wire, int level, const Catalog &catalog)
    {
        if (level > limits::ExpressionDepth)
            throw EvaluationRefusal(QStringLiteral("Evaluation depth limit exceeded"));
        if (p.dynamicUnion) {
            const auto before = unsettled;
            auto value = eval(wire, level);
            if (unsettled != before || result.failure) return QJsonValue(QJsonValue::Null);
            return checkedValue(p, value, catalog);
        }
        if (p.kind == PropertyKind::DynamicValue && !p.alternatives.isEmpty()) {
            for (const auto &branch : p.alternatives)
                if (catalog.api().matches(branch.schema, wire)) return planned(branch, wire, level + 1, catalog);
        }
        if (p.kind != PropertyKind::Literal)
            return coerce(eval(wire, level), DataContext::coercionFor(p.kind));
        for (const auto &branch : p.alternatives)
            if (catalog.api().matches(branch.schema, wire)) return planned(branch, wire, level + 1, catalog);
        if (wire.isArray() && p.items) {
            auto array = wire.toArray();
            for (qsizetype i = 0; i < array.size(); ++i)
                array[i] = at(QString::number(i), [&] { return planned(*p.items, array[i], level + 1, catalog); });
            return array;
        }
        if (wire.isObject() && !wire.toObject().contains(QStringLiteral("@path"))
            && !wire.toObject().contains(QStringLiteral("@call"))) {
            const auto object = wire.toObject();
            QJsonObject output;
            for (auto it = object.begin(); it != object.end(); ++it) {
                const auto key = it.key();
                const bool reserved = key.startsWith(QLatin1Char('@')) && !key.startsWith(QLatin1String("@@"));
                const bool prototype = key == QLatin1String("__proto__") || key == QLatin1String("prototype")
                    || key == QLatin1String("constructor");
                if (reserved || prototype)
                    throw EvaluationRefusal(QStringLiteral("INVALID_RESERVED_KEY: ") + key);
                auto resolved = at(key, [&] {
                    if (p.properties.contains(key)) return planned(p.properties.value(key), it.value(), level + 1, catalog);
                    if (p.additionalProperties) return planned(*p.additionalProperties, it.value(), level + 1, catalog);
                    return eval(it.value(), level + 1);
                });
                if (options.caller == Caller::Agent && resolved.isUndefined()) resolved = QJsonValue(QJsonValue::Null);
                output.insert(key.startsWith(QLatin1String("@@")) ? key.mid(1) : key, resolved);
            }
            return output;
        }
        return eval(wire, level);
    }
    QJsonValue written(const PropertyPlan &plan, QJsonValue value, const Catalog &catalog, int depth = 0)
    {
        if (depth > limits::ExpressionDepth)
            throw EvaluationRefusal(QStringLiteral("Argument depth limit exceeded"));
        if (value.isUndefined()) {
            const auto schema = plan.schema.toObject();
            if (schema.contains(QStringLiteral("default"))) value = schema.value(QStringLiteral("default"));
            else return value;
        }
        if (!plan.dynamicUnion)
            for (const auto &branch : plan.alternatives)
                if (catalog.api().matches(branch.schema, value)) return written(branch, value, catalog, depth + 1);
        if (plan.kind != PropertyKind::Literal) {
            if (!catalog.api().matches(plan.schema, value))
                throw EvaluationRefusal(QStringLiteral("Invalid written dynamic argument"));
            return value;
        }
        if (value.isObject()) {
            auto object = value.toObject();
            if (object.contains(QStringLiteral("@call")) || object.contains(QStringLiteral("@path"))) return value;
            for (auto it = plan.properties.begin(); it != plan.properties.end(); ++it) {
                const auto child = written(it.value(), object.value(it.key()), catalog, depth + 1);
                if (!child.isUndefined()) object.insert(it.key(), child);
            }
            return object;
        }
        if (value.isArray() && plan.items) {
            auto array = value.toArray();
            for (qsizetype i = 0; i < array.size(); ++i) array[i] = written(*plan.items, array[i], catalog, depth + 1);
            return array;
        }
        return value;
    }
    void permissions(const FunctionApi &api, const QString &name) {
        if (options.caller == Caller::Agent) {
            if (api.allowedCallers == AllowedCallers::RendererOnly)
                throw A2uiRpcError(QStringLiteral("Function '%1' cannot be called by agent (allowedCallers is rendererOnly).").arg(name), QStringLiteral("RpcError"), QStringLiteral("INVALID_FUNCTION_CALL"));
            if (api.requiresUserActivation)
                throw A2uiRpcError(QStringLiteral("Function '%1' requires user activation context to execute.").arg(name), QStringLiteral("RpcError"), QStringLiteral("INVALID_FUNCTION_CALL"));
        } else {
            if (api.allowedCallers == AllowedCallers::AgentOnly) throw EvaluationRefusal(QStringLiteral("Function '%1' cannot be called by renderer (agentOnly)").arg(name));
            if (api.requiresUserActivation && (options.use != EvaluationUse::Action || !options.userActivated || !UserActivationScope::active()))
                throw EvaluationRefusal(QStringLiteral("Function '%1' requires user activation").arg(name));
        }
    }
    void preflight(QJsonValue value, int depth = 0) {
        if (depth > 50) throw EvaluationRefusal(QStringLiteral("Maximum dynamic value nesting depth exceeded"));
        if (value.isArray()) { for (const auto &v : value.toArray()) preflight(v, depth + 1); return; }
        if (!value.isObject()) return;
        const auto object = value.toObject();
        const auto name = object.value(QStringLiteral("@call")).toString();
        if (!name.isEmpty() && !name.startsWith(QLatin1Char('@')) ) {
            std::shared_ptr<const Catalog> catalog;
            try { catalog = data.resolveFunctionCatalog(object.contains(QStringLiteral("catalogId")) ? std::optional<QString>(object.value(QStringLiteral("catalogId")).toString()) : std::nullopt); }
            catch (const A2uiError &) { /* runtime evaluation supplies the catalog error */ }
            if (catalog) {
                const auto api = catalog->api().functions().constFind(name);
                if (api != catalog->api().functions().cend()) permissions(*api, name);
            }
        }
        for (const auto &v : object) preflight(v, depth + 1);
    }
    QJsonValue deferredValue(std::shared_ptr<DeferredCallState> entry, const QString &name) {
        if (options.memory) result.deferredCalls[site] = entry;
        const auto outcome = entry->result->outcome();
        if (outcome.status == DeferredFunctionStatus::Pending) {
            if (!options.memory || options.caller == Caller::Agent || templateDepth
                || options.use == EvaluationUse::TemplatePart || options.use == EvaluationUse::OneShot) {
                entry->result->cancel();
                throw EvaluationRefusal(QStringLiteral("Function '%1' returned a pending result; this evaluation cannot wait").arg(name));
            }
            result.pending = true; ++unsettled;
            result.deferredStreams.insert(site, entry->result);
            return QJsonValue(QJsonValue::Null);
        }
        if (outcome.status == DeferredFunctionStatus::Cancelled) {
            if (options.caller == Caller::Agent) throw A2uiExpressionError(QStringLiteral("Function was cancelled"));
            ++unsettled; result.cancelled = true;
            return QJsonValue(QJsonValue::Null);
        }
        if (outcome.status == DeferredFunctionStatus::Error) {
            ++unsettled;
            A2uiErrorInfo info{QStringLiteral("ExpressionError"),
                options.use == EvaluationUse::Action ? QStringLiteral("EXECUTION_ERROR") : QStringLiteral("EXPRESSION_ERROR"),
                outcome.error.isEmpty() ? QStringLiteral("An error occurred during function execution.") : outcome.error,
                {}, {}, {}, {}};
            result.failure = info;
            if (!std::exchange(entry->reported, true) && options.caller != Caller::Agent && surface()) surface()->report(info);
            return QJsonValue(QJsonValue::Null);
        }
        if (options.caller == Caller::Agent && !outcome.value.isUndefined())
            rpcJsonBytes(outcome.value, limits::RpcAnswerBytes);
        if (options.memory && options.use != EvaluationUse::Action && !entry->retained)
            entry->retained = DataContext::retainAnswer(lifetime, outcome.value);
        return produced(remember(u"/call", outcome.value));
    }
    QJsonValue call(const QJsonObject &call, int depth, const QList<QPair<QString, Expr>> *arguments = nullptr, std::optional<QString> templateCatalog = {})
    {
        auto callPosition = site;
        if (released()) {
            ++unsettled; result.cancelled = true;
            return QJsonValue(QJsonValue::Null);
        }
        if (const auto cached = remembered(u"/call")) return *cached;
        const auto before = unsettled;
        const auto name = call.value(QStringLiteral("@call")).toString();
        if (result.failure) return QJsonValue(QJsonValue::Null);
        for (auto it = call.begin(); it != call.end(); ++it) if (it.key() != QLatin1String("@call") && it.key() != QLatin1String("args") && it.key() != QLatin1String("catalogId")) throw EvaluationRefusal(QStringLiteral("Unknown function call field: ") + it.key());
        if (!call.value(QStringLiteral("@call")).isString() || (call.contains(QStringLiteral("args")) && !call.value(QStringLiteral("args")).isObject()) || (call.contains(QStringLiteral("catalogId")) && !call.value(QStringLiteral("catalogId")).isString())) throw EvaluationRefusal(QStringLiteral("Malformed function call: ") + name);
        const auto writtenArgs = call.value(QStringLiteral("args")).toObject();
        for (auto it = writtenArgs.begin(); it != writtenArgs.end(); ++it) if (!isIdentifier(it.key())) throw EvaluationRefusal(QStringLiteral("Invalid UAX #31 argument identifier: ") + it.key());
        if (name.startsWith(QLatin1Char('@'))) {
            if (name != QLatin1String("@index") || call.contains(QStringLiteral("catalogId"))) throw EvaluationRefusal(QStringLiteral("Unknown/qualified system function: ") + name);
            if (!data.templateIndex()) throw EvaluationRefusal(QStringLiteral("@index function can only be evaluated inside a collection template iteration scope."));
            auto args = call.value(QStringLiteral("args")).toObject();
            for (auto it = args.begin(); it != args.end(); ++it) if (it.key() != QLatin1String("offset")) throw EvaluationRefusal(QStringLiteral("Unknown @index argument: ") + it.key());
            QJsonValue offset = args.value(QStringLiteral("offset"));
            if (arguments && !arguments->isEmpty()) offset = at(u"args/offset", [&] { return evalAst(arguments->first().second, templateCatalog, depth + 1); });
            else offset = at(u"args/offset", [&] { return eval(offset, depth + 1); });
            if (unsettled != before) return QJsonValue(QJsonValue::Null);
            return produced(remember(u"/call", jsonNumber(double(*data.templateIndex()) + dynamicNumber(offset))));
        }
        if (!isIdentifier(name)) throw EvaluationRefusal(QStringLiteral("Invalid function identifier: ") + name);
        const auto catalog = data.resolveFunctionCatalog(call.contains(QStringLiteral("catalogId")) ? std::optional<QString>(call.value(QStringLiteral("catalogId")).toString()) : std::nullopt);
        const auto api = catalog->api().functions().constFind(name);
        const bool declared = api != catalog->api().functions().cend();
        const auto *implementation = catalog->implementation(name);
        if (declared) permissions(*api, name);
        if (!implementation && (options.caller == Caller::Agent || templateDepth || options.use == EvaluationUse::TemplatePart)) {
            if (options.caller == Caller::Agent && depth == 0)
                throw A2uiRpcError(QStringLiteral("Function not found: ") + name, QStringLiteral("RpcError"), QStringLiteral("INVALID_FUNCTION_CALL"));
            const auto message = QStringLiteral("Function '%1' has no local implementation; this evaluation cannot wait").arg(name);
            if (templateDepth && options.caller == Caller::Renderer && options.use != EvaluationUse::OneShot && lifetime && lifetime->agentCalls && lifetime->agentCalls->caller)
                throw AgentTemplateRefusal(message);
            throw EvaluationRefusal(message);
        }
        PayloadValidator validator(*catalog);
        QJsonObject args = writtenArgs;
        // Static remote parameters may contain bindings; their resolved shape is
        // validated after the common planned evaluation below.
        if (implementation) {
            try { args = validator.validateFunction(name, args); }
            catch (const A2uiValidationError &error) {
                if (options.caller == Caller::Agent) throw A2uiRpcError(QStringLiteral("Invalid arguments for function '%1'. ").arg(name) + error.info().message, QStringLiteral("RpcError"), QStringLiteral("INVALID_FUNCTION_CALL"));
                throw EvaluationRefusal(error.info().message);
            }
        }
        const auto *argumentPlan = declared ? &(implementation ? catalog->argumentPlan(*api) : api->arguments) : nullptr;
        if (declared) args = written(*argumentPlan, args, *catalog).toObject();
        QJsonObject resolved;
        const auto oldArgumentFunction = std::exchange(agentArgumentFunction, implementation ? QString{} : name);
        struct ArgumentScope {
            QString &name;
            QString previous;
            ~ArgumentScope() { name = std::move(previous); }
        } argumentScope{agentArgumentFunction, oldArgumentFunction};
        if (arguments && declared) {
            // The AST retains declaration order; QJsonObject deliberately does
            // not. Evaluate explicit template arguments before schema defaults.
            for (const auto &[key, expression] : *arguments) {
                auto p = argumentPlan->properties.value(key);
                if (!p.dynamicUnion)
                    for (const auto &branch : p.alternatives) if (catalog->api().matches(branch.schema, args.value(key))) { p = branch; break; }
                resolved.insert(key, at(QStringLiteral("args/") + key, [&] {
                    const auto beforeArgument = unsettled;
                    auto value = evalAst(expression, templateCatalog, depth + 1);
                    if (unsettled != beforeArgument || result.failure) return QJsonValue(QJsonValue::Null);
                    return p.dynamicUnion ? checkedValue(p, value, *catalog) : coerce(value, DataContext::coercionFor(p.kind));
                }));
            }
            for (auto it = args.begin(); it != args.end(); ++it) {
                bool explicitArgument = false;
                for (const auto &entry : *arguments) if (entry.first == it.key()) explicitArgument = true;
                if (!explicitArgument) resolved.insert(it.key(), at(QStringLiteral("args/") + it.key(), [&] { return planned(argumentPlan->properties.value(it.key()), it.value(), depth + 1, *catalog); }));
            }
        } else if (declared) resolved = at(u"args", [&] { return planned(*argumentPlan, args, depth + 1, *catalog); }).toObject();
        else resolved = at(u"args", [&] {
            const auto old = std::exchange(agentArgumentFunction, name);
            struct Restore { QString &name; QString old; ~Restore() { name = std::move(old); } } restore{agentArgumentFunction, old};
            return eval(args, depth + 1);
        }).toObject();
        if (unsettled != before || result.failure) return QJsonValue(QJsonValue::Null);
        if (options.memory) callPosition = site;
        const auto catalogId = catalog->api().id();
        if (!implementation) {
            try {
                if (declared) validator.validateFunction(name, resolved);
                rpcJsonBytes(resolved, limits::RpcArgumentsBytes);
            } catch (const RpcLimitError &) { throw; }
            catch (const A2uiError &e) { throw EvaluationRefusal(QStringLiteral("Validation failed for function '%1': ").arg(name) + e.info().message); }
            const QJsonObject outbound{{QStringLiteral("@call"), name}, {QStringLiteral("catalogId"), catalogId}, {QStringLiteral("args"), resolved}};
            // Only a subscription (or an action continuation) supplies call
            // memory and can wait. A synchronous snapshot reads the cache only.
            const auto use = !options.memory && (options.use == EvaluationUse::Binding || options.use == EvaluationUse::Check) ? EvaluationUse::OneShot : options.use;
            if (!options.remoteSnapshot && use != EvaluationUse::OneShot && !deferred && lifetime && lifetime->deferAgentCalls) {
                delivery = lifetime->deferAgentCalls(); deferred = true;
            }
            const auto entry = agentCallValue(lifetime, outbound, use, options.memory, callPosition, options.remoteSnapshot);
            result.agentCalls[callPosition] = entry;
            if (entry->status == AgentCallStatus::Pending) {
                result.pending = true; ++unsettled;
                result.agentStreams.insert(callPosition, entry->changed);
                return QJsonValue(QJsonValue::Null);
            }
            if (entry->status == AgentCallStatus::Failed) {
                ++unsettled;
                auto info = *entry->result.error; info.category = QStringLiteral("ExpressionError"); info.code = QStringLiteral("EXPRESSION_ERROR"); info.functionCallId = entry->result.functionCallId; info.surfaceId.reset();
                result.failure = info;
                if (!std::exchange(entry->reported, true) && surface()) {
                    const bool limit = entry->result.limitExceeded;
                    if (!limit || !std::exchange(lifetime->evaluationPass->textLimitReported, true)) surface()->report(info);
                }
                return QJsonValue(QJsonValue::Null);
            }
            if (entry->status == AgentCallStatus::Cancelled) { ++unsettled; result.cancelled = true; return QJsonValue(QJsonValue::Null); }
            return produced(entry->result.value);
        }
        const auto identity = catalogId + QLatin1Char('\n') + name + QLatin1Char('\n') + QString::fromUtf8(QJsonDocument(resolved).toJson(QJsonDocument::Compact));
        if (options.memory) {
            const auto deferredKey = identity.toUtf8();
            const auto found = options.memory->deferredCalls.find(callPosition);
            if (found != options.memory->deferredCalls.end() && found->second->key == deferredKey)
                return deferredValue(found->second, name);
            if (options.remoteSnapshot && found != options.memory->deferredCalls.end()) {
                // A press reads the mounted invocation. Changed arguments have
                // no answer yet; do not dispatch a replacement from a snapshot.
                result.pending = true; ++unsettled;
                return QJsonValue(QJsonValue::Null);
            }
            // Detach the superseded operation before invoking cancellation hooks.
            if (!options.remoteSnapshot && found != options.memory->deferredCalls.end()) {
                auto retired = std::move(found->second);
                options.memory->deferredCalls.erase(found);
                retired->result->cancel();
                if (options.memory->released) {
                    ++unsettled; result.cancelled = true;
                    return QJsonValue(QJsonValue::Null);
                }
                if (lifetime && !surface()) throw A2uiStateError(QStringLiteral("Surface disposed"));
            }
        }
        auto host = data.invocationHost();
        FunctionInvocationContext context{data, options, catalogId,
            [this](QStringView path) { return at(QStringLiteral("invoke/read/") + path.toString(), [&] { return read(path); }); },
            [this, catalogId, depth](QJsonValue input) {
                try {
                    return at(u"invoke/template", [&] { return format(input, catalogId, depth + 1); });
                } catch (const A2uiError &error) {
                    data.recordAgentFailure(error.info());
                    throw;
                }
            }, host};
        // Repeated identical stream calls share one snapshot in this evaluation.
        if (const auto existing = result.streams.value(identity)) { result.defaultValidationMessage = catalog->defaultValidationMessage(name); return produced(existing->value()); }
        // Only a deferred result needs the pre-call snapshot. Keeping the
        // implicitly shared root here catches writes before subscriptions exist
        // without allocating a path-value map for synchronous bindings.
        if (!options.memory && !callRoot && canAcquire())
            callRoot = data.get(u"/");
        executed = true;
        auto returned = (*implementation)(resolved, context);
        if (const auto failure = data.agentFailure()) throw A2uiRpcError(*failure);
        result.defaultValidationMessage = catalog->defaultValidationMessage(name);
        if (auto *literal = std::get_if<QJsonValue>(&returned)) {
            if (options.caller == Caller::Agent && !literal->isUndefined()) rpcJsonBytes(*literal, limits::RpcAnswerBytes);
            return produced(remember(u"/call", *literal));
        }
        if (auto *pending = std::get_if<std::shared_ptr<DeferredFunctionResult>>(&returned)) {
            if (!*pending) throw A2uiExpressionError(QStringLiteral("Null deferred function result: ") + name);
            auto entry = std::make_shared<DeferredCallState>();
            entry->result = *pending;
            if (!options.memory && options.caller == Caller::Renderer && !templateDepth
                && options.use != EvaluationUse::TemplatePart && options.use != EvaluationUse::OneShot
                && canAcquire()) {
                acquireMemory();
                site = pendingPosition();
                callPosition = site;
                if (callRoot) result.pathValues.insert(JsonPointer{}, *callRoot);
            }
            entry->key = identity.toUtf8();
            if ((lifetime && !surface()) || (released())) {
                entry->result->cancel();
                ++unsettled; result.cancelled = true;
                return QJsonValue(QJsonValue::Null);
            }
            if (options.memory && !options.remoteSnapshot)
                entry->request = options.use == EvaluationUse::Action
                    ? retainActionValue(lifetime, QJsonObject{{QStringLiteral("position"), callPosition}, {QStringLiteral("key"), identity}})
                    : DataContext::retainAnswer(lifetime, QJsonObject{{QStringLiteral("position"), callPosition}, {QStringLiteral("key"), identity}});
            if (options.memory && !options.remoteSnapshot)
                options.memory->deferredCalls[callPosition] = entry;
            return deferredValue(entry, name);
        }
        auto stream = std::get<std::shared_ptr<StateSource<QJsonValue>>>(returned);
        if (!stream) throw A2uiExpressionError(QStringLiteral("Null function stream: ") + name);
        if (options.caller == Caller::Agent && !stream->value().isUndefined()) rpcJsonBytes(stream->value(), limits::RpcAnswerBytes);
        if (options.use == EvaluationUse::Action) return produced(remember(u"/call", stream->value()));
        result.dependencies.functionStreams.insert(identity); result.streams.insert(identity, stream);
        return produced(stream->value());
    }
};
}
Evaluation DataContext::resolveDynamicValue(QJsonValue value, EvaluationOptions options) const
{
    return evaluateDynamicValue(std::move(value), std::move(options), nullptr, nullptr);
}
Evaluation detail::EvaluationMemoryAccess::resolve(const DataContext &data, QJsonValue value,
        EvaluationOptions options, std::shared_ptr<EvaluationMemory> &slot, const bool &released)
{
    return data.evaluateDynamicValue(std::move(value), std::move(options), &slot, &released);
}
Evaluation DataContext::evaluateDynamicValue(QJsonValue value, EvaluationOptions options,
        std::shared_ptr<EvaluationMemory> *memorySlot, const bool *memoryReleased) const
{
    const auto lifetime = m_surface.lock();
    detail::EvaluationPassScope pass(lifetime);
    if (m_agent) { options.caller = Caller::Agent; options.use = EvaluationUse::AgentCall; options.userActivated = false; options.memory.reset(); }
    if (options.use == EvaluationUse::OneShot) options.memory.reset();
    UserActivationScope activation(options.caller == Caller::Renderer && options.use == EvaluationUse::Action
                                   && options.userActivated && UserActivationScope::active());
    Evaluator evaluator(*this, lifetime, options, memorySlot, memoryReleased);
    const auto reportFailure = [&](const A2uiErrorInfo &info, bool textLimit = false) {
        if (!evaluator.surface() || options.caller == Caller::Agent) return;
        if (textLimit) {
            if (std::exchange(lifetime->evaluationPass->textLimitReported, true)) return;
        }
        evaluator.surface()->report(info);
    };
    try {
        if (lifetime && !lifetime->owner) throw A2uiStateError(QStringLiteral("Surface disposed"));
        if (options.caller == Caller::Agent) evaluator.preflight(value);
        auto resolved = evaluator.eval(value);
        if (!resolved.isUndefined() && !evaluator.unsettled && !evaluator.result.failure && options.valuePlan && options.valueCatalog)
            resolved = evaluator.checkedValue(*options.valuePlan, resolved, *options.valueCatalog);
        evaluator.result.value = (evaluator.unsettled || evaluator.result.failure) ? QJsonValue(QJsonValue::Null) : evaluator.coerce(resolved, options.coercion);
        if (evaluator.result.failure) evaluator.result.pending = false;
        if (evaluator.result.textAllocation) evaluator.result.textAllocation->seal(evaluator.result.value);
    } catch (const A2uiError &error) {
        const bool textLimit = dynamic_cast<const TextLimitError *>(&error) != nullptr || dynamic_cast<const RpcLimitError *>(&error) != nullptr;
        auto info = error.info();
        if (!options.errorContext.isEmpty() && (dynamic_cast<const EvaluationRefusal *>(&error) || info.message.startsWith(QLatin1String("INVALID_RESERVED_KEY")))) info.message = options.errorContext + info.message;
        if (options.caller == Caller::Agent) {
            if (info.code != QLatin1String("INVALID_FUNCTION_CALL"))
                info.code = info.category == QLatin1String("CatalogError") && !evaluator.executed ? QStringLiteral("INVALID_FUNCTION_CALL") : QStringLiteral("EXECUTION_ERROR");
        } else if (info.category != QLatin1String("CatalogError")) {
            info.category = QStringLiteral("ExpressionError");
            info.code = options.use == EvaluationUse::Action && evaluator.executed && !textLimit && !dynamic_cast<const EvaluationRefusal *>(&error) ? QStringLiteral("EXECUTION_ERROR") : QStringLiteral("EXPRESSION_ERROR");
        }
        evaluator.result.value = QJsonValue(QJsonValue::Null); evaluator.result.failure = info;
        releaseText(evaluator.result);
        reportFailure(info, textLimit);
    } catch (const std::exception &error) {
        if (const auto owner = evaluator.surface()) detail::SurfaceAccess::warnings(*owner).publish({QStringLiteral("ExpressionError"), QStringLiteral("EXECUTION_ERROR"), QString::fromUtf8(error.what()), {}, {}, {}, {}});
        A2uiErrorInfo info{QStringLiteral("ExpressionError"), options.use == EvaluationUse::Action ? QStringLiteral("EXECUTION_ERROR") : QStringLiteral("EXPRESSION_ERROR"), QStringLiteral("An error occurred during function execution."), {}, {}, {}, {}};
        evaluator.result.value = QJsonValue(QJsonValue::Null); evaluator.result.failure = info;
        releaseText(evaluator.result);
        reportFailure(info);
    } catch (...) {
        A2uiErrorInfo info{QStringLiteral("ExpressionError"), QStringLiteral("EXECUTION_ERROR"), QStringLiteral("An error occurred during function execution."), {}, {}, {}, {}};
        evaluator.result.value = QJsonValue(QJsonValue::Null); evaluator.result.failure = info;
        releaseText(evaluator.result);
        reportFailure(info);
    }
    if (options.memory != evaluator.options.memory)
        options.memory = evaluator.options.memory; // Acquired during this walk.
    if (evaluator.result.failure || (evaluator.result.cancelled && !evaluator.result.deferredCalls.empty())) {
        evaluator.result.pending = false;
        evaluator.result.agentStreams.clear();
        evaluator.result.deferredStreams.clear();
    }
    if (options.memory && !options.remoteSnapshot) {
        // A stopped walk says nothing about an unreached failure's identity.
        // Pending work without a consumer must leave before delivery is unheld.
        std::erase_if(options.memory->calls, [&](const auto &entry) {
            if (evaluator.result.failure && entry.second->status == AgentCallStatus::Pending) return true;
            if (evaluator.result.agentCalls.contains(entry.first)) return false;
            return !evaluator.result.failure || entry.second->status != AgentCallStatus::Failed;
        });
        std::erase_if(options.memory->positions, [&](const auto &entry) {
            return !options.memory->calls.contains(entry.first);
        });
    }
    if (options.memory && !options.remoteSnapshot) {
        std::vector<std::shared_ptr<DeferredCallState>> retired;
        std::erase_if(options.memory->deferredCalls, [&](const auto &entry) {
            const bool pending = entry.second->result->outcome().status == DeferredFunctionStatus::Pending;
            if ((!evaluator.result.failure && !evaluator.result.cancelled
                 && evaluator.result.deferredCalls.contains(entry.first))
                || (!pending && evaluator.result.deferredCalls.contains(entry.first))) return false;
            retired.push_back(entry.second);
            return true;
        });
        for (const auto &entry : retired) entry->result->cancel();
    }
    if (m_agent && evaluator.result.failure && (!m_agent->failure || evaluator.result.failure->code == QLatin1String("INVALID_FUNCTION_CALL"))) m_agent->failure = evaluator.result.failure;
    evaluator.result.callMemory = options.memory;
    return evaluator.result;
}
namespace {
struct Binding : detail::Slot, std::enable_shared_from_this<Binding> {
    DataContext data;
    ReactiveScheduler scheduler;
    QJsonValue expression;
    EvaluationOptions options;
    Evaluation current;
    std::function<void(const Evaluation &)> callback;
    std::map<QString, StateSubscription<QJsonValue>> paths, streams;
    std::map<QString, StateSubscription<AgentCallStatus>> agentStreams;
    using DeferredSubscriptions = std::map<QString, StateSubscription<DeferredFunctionOutcome>>;
    std::unique_ptr<DeferredSubscriptions> deferredStreams;
    QMap<QString, std::shared_ptr<StateSource<QJsonValue>>> sources;
    bool settingUp = true, memoryReleased = false;
    Binding(DataContext d, ReactiveScheduler s, QJsonValue e, EvaluationOptions o, std::function<void(const Evaluation &)> cb)
        : data(std::move(d)), scheduler(std::move(s)), expression(std::move(e)), options(o), callback(std::move(cb)) {}
    void dirty() {
        if (!active || settingUp) return;
        scheduler.enqueue(shared_from_this(), [weak = weak_from_this()] { if (auto b = weak.lock(); b && b->active) b->refresh(false); }, ReactiveScheduler::Phase::Computation);
    }
    ~Binding() {
        clear();
    }
    void clear() {
        memoryReleased = true;
        paths.clear();
        streams.clear();
        agentStreams.clear();
        deferredStreams.reset();
        sources.clear();
        functionLeases = 0;
        if (options.memory) {
            cancelDeferredCalls(*options.memory);
            options.memory->calls.clear();
            options.memory->positions.clear();
            options.memory->completed.clear();
        }
        options.memory.reset();
        DataContext::releaseText(current);
        current = {};
    }
    void refresh(bool first) {
        if (!active) return;
        UserActivationScope activation(false);
        DataContext::releaseText(current);
        auto next = detail::EvaluationMemoryAccess::resolve(data, expression, options, options.memory, memoryReleased);
        struct Release {
            Evaluation &value;
            ~Release() { DataContext::releaseText(value); }
        } release{next};
        if (!active) return;
        bool refreshAgain = false;
        for (const auto &source : std::as_const(next.agentStreams)) {
            const auto status = source->value();
            if (status == AgentCallStatus::Answered || status == AgentCallStatus::Failed)
                refreshAgain = true;
        }
        for (const auto &source : std::as_const(next.deferredStreams))
            if (source->outcome().status != DeferredFunctionStatus::Pending) refreshAgain = true;
        struct Setup {
            bool &flag;
            explicit Setup(bool &f) : flag(f) { flag = true; }
            ~Setup() { flag = false; }
        };
        {
            Setup setup(settingUp);
            std::map<QString, StateSubscription<QJsonValue>> addedPaths, addedStreams;
            std::map<QString, StateSubscription<AgentCallStatus>> addedAgents;
            for (const auto &path : next.dependencies.paths) {
                if (!paths.contains(path.toString()))
                    addedPaths.emplace(path.toString(), data.subscribe(path.toString(), [weak = weak_from_this()](QJsonValue) {
                        if (auto b = weak.lock()) b->dirty();
                    }));
                if (!active) return;
            }
            for (auto it = next.streams.begin(); it != next.streams.end(); ++it) {
                if (!sources.contains(it.key()) || sources.value(it.key()) != it.value())
                    addedStreams.emplace(it.key(), it.value()->subscribe([weak = weak_from_this()](const QJsonValue &) {
                        if (auto b = weak.lock()) b->dirty();
                    }));
                if (!active) return;
            }
            for (auto it = next.agentStreams.begin(); it != next.agentStreams.end(); ++it) {
                if (!agentStreams.contains(it.key()) || current.agentStreams.value(it.key()) != it.value())
                    addedAgents.emplace(it.key(), it.value()->subscribe([weak = weak_from_this()](AgentCallStatus status) {
                        if (status != AgentCallStatus::Cancelled)
                            if (auto b = weak.lock()) b->dirty();
                    }));
                if (!active) return;
            }
            if (!next.deferredStreams.isEmpty() || deferredStreams) {
                if (!deferredStreams) deferredStreams = std::make_unique<DeferredSubscriptions>();
                DeferredSubscriptions addedDeferred;
                for (auto it = next.deferredStreams.begin(); it != next.deferredStreams.end(); ++it) {
                    if (!deferredStreams->contains(it.key()) || current.deferredStreams.value(it.key()) != it.value())
                        addedDeferred.emplace(it.key(), it.value()->subscribe([weak = weak_from_this()](const DeferredFunctionOutcome &) {
                            if (auto b = weak.lock()) b->dirty();
                        }));
                    if (!active) return;
                }
                for (const auto &[key, subscription] : addedDeferred) {
                    Q_UNUSED(subscription);
                    deferredStreams->erase(key);
                }
                deferredStreams->merge(addedDeferred);
                std::erase_if(*deferredStreams, [&](const auto &entry) { return !next.deferredStreams.contains(entry.first); });
                if (deferredStreams->empty()) deferredStreams.reset();
            }
            paths.merge(addedPaths);
            for (const auto &[key, subscription] : addedStreams) {
                Q_UNUSED(subscription);
                streams.erase(key);
            }
            streams.merge(addedStreams);
            for (const auto &[key, subscription] : addedAgents) {
                Q_UNUSED(subscription);
                agentStreams.erase(key);
            }
            agentStreams.merge(addedAgents);
            std::erase_if(agentStreams, [&](const auto &entry) { return !next.agentStreams.contains(entry.first); });
            std::erase_if(paths, [&](const auto &entry) { return !next.dependencies.paths.contains(JsonPointer::parse(entry.first)); });
            std::erase_if(streams, [&](const auto &entry) { return !next.streams.contains(entry.first); });
            sources = next.streams;
            functionLeases = qsizetype(streams.size() + agentStreams.size() + (deferredStreams ? deferredStreams->size() : 0));
            for (auto it = next.pathValues.begin(); it != next.pathValues.end(); ++it)
                if (data.get(it.key().toString()) != it.value()) refreshAgain = true;
        }
        next.pathValues.clear();
        const bool changed = first || current != next;
        current = std::move(next);
        if (changed && active) scheduler.invoke([self = shared_from_this(), snapshot = current] {
            if (self->active) self->callback(snapshot);
        });
        if (refreshAgain) dirty();
    }
};
}
bool DataContext::canRoute(QJsonValue value) const
{
    qsizetype visits = 0;
    const auto visit = [&](auto &&self, QJsonValue expression, int depth) -> bool {
        if (++visits > limits::EvaluationVisits || depth > limits::ExpressionDepth) return false;
        if (expression.isObject()) {
            const auto object = expression.toObject();
            if (object.contains(QStringLiteral("@path"))) return false;
            const auto name = object.value(QStringLiteral("@call")).toString();
            if (!name.isEmpty() && !name.startsWith(QLatin1Char('@'))) {
                try {
                    const auto catalog = resolveFunctionCatalog(object.contains(QStringLiteral("catalogId")) ? std::optional<QString>(object.value(QStringLiteral("catalogId")).toString()) : std::nullopt);
                    if (!catalog->implementation(name)) return true;
                } catch (const A2uiError &) { return false; }
            }
            for (const auto &child : object) if ((child.isObject() || child.isArray()) && self(self, child, depth + 1)) return true;
        } else if (expression.isArray()) {
            for (const auto &child : expression.toArray()) if ((child.isObject() || child.isArray()) && self(self, child, depth + 1)) return true;
        }
        return false;
    };
    return visit(visit, value, 0);
}
StateSubscription<Evaluation> DataContext::subscribeDynamicValue(QJsonValue value, EvaluationOptions options, std::function<void(const Evaluation &)> callback) const
{
    // A passive subscription can never inherit activation from its creator.
    options.userActivated = false;
    if (options.use == EvaluationUse::Action || options.use == EvaluationUse::AgentCall) options.use = EvaluationUse::Binding;
    auto binding = std::make_shared<Binding>(*this, m_scheduler, std::move(value), options, std::move(callback));
    if (canRoute(binding->expression)) binding->options.memory = std::make_shared<EvaluationMemory>();
    else binding->options.memory.reset();
    binding->unlink = [weak = std::weak_ptr<Binding>(binding)] {
        if (auto b = weak.lock()) {
            b->clear();
        }
    };
    if (auto surface = m_surface.lock()) {
        if (!surface->owner) throw A2uiStateError(QStringLiteral("Surface disposed"));
        auto &ledger = surface->evaluations;
        // Geometric thresholds bound scans to amortized linear work and leave
        // at most O(live bindings + 256) expired make_shared control blocks.
        if (ledger.size() >= surface->nextEvaluationCompaction) {
            std::erase_if(ledger, [](const auto &weak) { return weak.expired(); });
            surface->nextEvaluationCompaction = qMin(size_t(limits::Listeners), qMax(size_t(256), ledger.size() * 2));
        }
        if (ledger.size() >= limits::Listeners) throw A2uiStateError(QStringLiteral("Evaluation listener limit exceeded"));
        ledger.push_back(binding);
    }
    binding->refresh(true);
    return {Subscription(binding), [binding] { return binding->current; }};
}
QJsonObject ValidationResult::json() const
{
    auto result = extra; result.insert(QStringLiteral("valid"), valid);
    if (code) result.insert(QStringLiteral("code"), *code);
    if (message) result.insert(QStringLiteral("message"), *message);
    result.insert(QStringLiteral("severity"), severity); return result;
}
QJsonObject DataContext::evaluateChecks(QJsonArray checks, EvaluationOptions options) const
{
    QJsonArray results, errors; QJsonValue first(QJsonValue::Undefined); bool valid = true;
    for (const auto &value : checks) {
        const auto rule = value.toObject();
        const auto evaluation = resolveDynamicValue(rule.value(QStringLiteral("condition")), options);
        if (evaluation.pending && !evaluation.failure) continue;
        auto result = evaluation.value.toObject();
        if (result.value(QStringLiteral("valid")).isBool()) {
            const auto severity = result.value(QStringLiteral("severity"));
            const bool bad = (result.contains(QStringLiteral("code")) && !result.value(QStringLiteral("code")).isString())
                || (result.contains(QStringLiteral("message")) && !result.value(QStringLiteral("message")).isString())
                || (!severity.isUndefined() && severity != QLatin1String("error") && severity != QLatin1String("warning") && severity != QLatin1String("info"));
            if (bad) {
                const auto message = QStringLiteral("Invalid ValidationResult fields");
                if (auto lifetime = m_surface.lock(); lifetime && lifetime->owner) lifetime->owner->report({QStringLiteral("ExpressionError"), QStringLiteral("EXPRESSION_ERROR"), message, {}, {}, {}, {}});
                result = {{QStringLiteral("valid"), false}, {QStringLiteral("message"), message}, {QStringLiteral("severity"), QStringLiteral("error")}};
            }
        }
        if (!result.value(QStringLiteral("valid")).isBool()) result = QJsonObject{{QStringLiteral("valid"), !evaluation.failure && dynamicBoolean(evaluation.value)}};
        if (result.value(QStringLiteral("valid")).toBool()) continue;
        if (!result.contains(QStringLiteral("message"))) {
            if (rule.contains(QStringLiteral("message"))) result.insert(QStringLiteral("message"), rule.value(QStringLiteral("message")));
            else if (evaluation.failure) result.insert(QStringLiteral("message"), evaluation.failure->message);
            else if (!evaluation.defaultValidationMessage.isEmpty()) result.insert(QStringLiteral("message"), evaluation.defaultValidationMessage);
        }
        if (first.isUndefined()) first = result;
        if (!result.contains(QStringLiteral("severity"))) result.insert(QStringLiteral("severity"), QStringLiteral("error"));
        if (result.value(QStringLiteral("severity")) == QLatin1String("error")) { valid = false; if (result.contains(QStringLiteral("message"))) errors.append(result.value(QStringLiteral("message"))); }
        results.append(result);
    }
    QJsonObject props{{QStringLiteral("isValid"), valid}, {QStringLiteral("validationErrors"), errors}, {QStringLiteral("validationResults"), results}};
    if (!first.isUndefined()) props.insert(QStringLiteral("validationResult"), first);
    return props;
}
}
