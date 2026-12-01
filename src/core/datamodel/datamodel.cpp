// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "datamodel.h"
#include <core/processing/rpchandler.h>
#include <QtCore/QJsonArray>
#include <map>
#include <cmath>
#include <algorithm>
namespace a2ui {
namespace detail {
// Persistent presence metadata mirrors only paths leading to sparse arrays.
// Each array owns one shared index set; a hole never owns an ancestor path.
struct Presence {
    QMap<QString, std::shared_ptr<const Presence>> children;
    QSet<int> holes;
    qsizetype bytes = limits::PresenceNodeBytes;
    qsizetype count = 0;
};
using PresencePtr = std::shared_ptr<const Presence>;
struct Tree {
    QJsonValue root;
    PresencePtr presence;
};
struct WatchedValue {
    QJsonValue json;
    PresencePtr presence;
    bool operator==(const WatchedValue &) const = default;
};
struct PathSlot : Slot {
    JsonPointer path;
    WatchedValue last;
    std::function<void(QJsonValue)> callback;
};
struct PathIndex {
    QSet<quint64> ids;
    std::map<QString, std::unique_ptr<PathIndex>> children;
    void add(const QStringList &segments, qsizetype offset, quint64 id) {
        if (offset == segments.size()) ids.insert(id);
        else { auto &child = children[segments[offset]]; if (!child) child = std::make_unique<PathIndex>(); child->add(segments, offset + 1, id); }
    }
    bool erase(const QStringList &segments, qsizetype offset, quint64 id) {
        if (offset == segments.size()) ids.remove(id);
        else if (auto it = children.find(segments[offset]); it != children.end()) {
            if (it->second->erase(segments, offset + 1, id)) children.erase(it);
        }
        return ids.empty() && children.empty();
    }
    void descendants(QSet<quint64> &out) const {
        out.unite(ids); for (const auto &[key, child] : children) { Q_UNUSED(key); child->descendants(out); }
    }
    void affected(const QStringList &segments, qsizetype offset, QSet<quint64> &out) const {
        out.unite(ids);
        if (offset == segments.size()) descendants(out);
        else if (auto it = children.find(segments[offset]); it != children.end()) it->second->affected(segments, offset + 1, out);
    }
};
struct DataModelState {
    Tree tree;
    QMap<quint64, std::shared_ptr<PathSlot>> listeners;
    PathIndex index;
    QSet<quint64> dirty;
    quint64 next = 0;
    bool disposed = false, alive = true, storageReleased = false;
    ReactiveScheduler scheduler;
    DataModelLimits limits;
    qsizetype bytes = 0, externalBytes = 0, accountingVisits = 0;
    EventSource<JsonPointer> changes;
    explicit DataModelState(ReactiveScheduler s) : scheduler(s), changes(std::move(s)) {}
};
}
using namespace detail;
static QJsonValue absent() { return QJsonValue(QJsonValue::Undefined); }
static bool digits(QStringView text)
{
    if (text.isEmpty()) return false;
    for (auto c : text) if (c < QLatin1Char('0') || c > QLatin1Char('9')) return false;
    return true;
}
// No integer conversion until digit length is bounded. Huge numeric tokens still
// choose an array when vivifying, then fail the bound before allocating padding.
static int arrayIndex(QStringView segment)
{
    if (!digits(segment) || (segment.size() > 1 && segment[0] == QLatin1Char('0'))) return -1;
    if (segment.size() > 5) return 10001;
    return segment.toInt();
}
static qsizetype presenceBytes(const PresencePtr &presence)
{
    return presence ? presence->bytes : 0;
}
static qsizetype holeCount(const PresencePtr &presence)
{
    return presence ? presence->count : 0;
}
static PresencePtr withChild(const PresencePtr &old, const QString &key, PresencePtr child)
{
    const auto previous = old ? old->children.value(key) : PresencePtr{};
    if (previous == child) return old;
    auto next = old ? std::make_shared<Presence>(*old) : std::make_shared<Presence>();
    next->bytes += presenceBytes(child) - presenceBytes(previous);
    next->count += holeCount(child) - holeCount(previous);
    const auto edgeBytes = limits::PresenceEdgeBytes + key.size() * 2;
    if (child) {
        if (!previous) next->bytes += edgeBytes;
        next->children.insert(key, std::move(child));
    } else {
        next->bytes -= edgeBytes;
        next->children.remove(key);
    }
    return next->holes.isEmpty() && next->children.isEmpty() ? PresencePtr{} : next;
}
static PresencePtr withHoles(const PresencePtr &old, QSet<int> holes)
{
    if ((!old && holes.isEmpty()) || (old && old->holes == holes)) return old;
    auto next = old ? std::make_shared<Presence>(*old) : std::make_shared<Presence>();
    const auto difference = holes.size() - next->holes.size();
    next->bytes += difference * limits::SparseIndexBytes;
    next->count += difference;
    next->holes = std::move(holes);
    return next->holes.isEmpty() && next->children.isEmpty() ? PresencePtr{} : next;
}
static WatchedValue watched(const Tree &tree, const JsonPointer &path)
{
    auto value = tree.root;
    auto presence = tree.presence;
    for (const auto &segment : path.segments()) {
        if (value.isObject()) value = value.toObject().value(segment);
        else if (value.isArray()) {
            const int index = arrayIndex(segment);
            const auto array = value.toArray();
            if (index < 0 || index >= array.size() || (presence && presence->holes.contains(index)))
                return {absent(), {}};
            value = array[index];
        } else return {absent(), {}};
        presence = presence ? presence->children.value(segment) : PresencePtr{};
    }
    return {value, presence};
}
static QJsonValue readTree(const Tree &tree, const JsonPointer &path)
{
    return watched(tree, path).json;
}
static void validateDepth(QJsonValue value, qsizetype depth, qsizetype maximum)
{
    std::vector<std::pair<QJsonValue, qsizetype>> work{{std::move(value), depth}};
    while (!work.empty()) {
        auto [item, level] = std::move(work.back()); work.pop_back();
        if (level > maximum) throw A2uiDataError(QStringLiteral("Data depth limit exceeded"));
        if (item.isDouble() && !std::isfinite(item.toDouble())) throw A2uiDataError(QStringLiteral("JSON number must be finite"));
        if (item.isArray()) for (const auto &child : item.toArray()) work.emplace_back(child, level + 1);
        if (item.isObject()) {
            const auto object = item.toObject();
            for (auto it = object.begin(); it != object.end(); ++it) work.emplace_back(it.value(), level + 1);
        }
    }
}
// Logical retained storage: UTF-16 string/key bytes plus 32 bytes per JSON
// node. Replacements visit only the addressed subtrees, never their siblings.
static qsizetype storageBytes(QJsonValue value, qsizetype &visits)
{
    ++visits;
    if (value.isUndefined()) return 0;
    qsizetype bytes = limits::JsonNodeBytes;
    if (value.isString()) bytes += value.toString().size() * 2;
    else if (value.isArray()) {
        for (const auto &child : value.toArray()) bytes += storageBytes(child, visits);
    } else if (value.isObject()) {
        const auto object = value.toObject();
        for (auto it = object.begin(); it != object.end(); ++it)
            bytes += it.key().size() * 2 + storageBytes(it.value(), visits);
    }
    return bytes;
}
static QJsonValue update(PresencePtr &presence, QJsonValue node, const QStringList &segments,
                         qsizetype offset, const JsonPointer &prefix, const QJsonValue &value,
                         qsizetype &padding, qsizetype maxPadding,
                         qsizetype &delta, qsizetype &visits)
{
    if (offset == segments.size()) {
        delta += storageBytes(value, visits) - storageBytes(node, visits);
        presence.reset();
        return value;
    }
    const auto &segment = segments[offset];
    if (node.isNull() || node.isUndefined()) {
        if (node.isUndefined()) delta += limits::JsonNodeBytes;
        node = digits(segment) ? QJsonValue(QJsonArray{}) : QJsonValue(QJsonObject{});
    }
    const auto childPath = prefix.child(segment);
    auto childPresence = presence ? presence->children.value(segment) : PresencePtr{};
    if (node.isObject()) {
        auto object = node.toObject();
        auto next = update(childPresence, object.value(segment), segments, offset + 1, childPath, value, padding, maxPadding, delta, visits);
        if (next.isUndefined()) {
            if (object.contains(segment)) delta -= segment.size() * 2;
            object.remove(segment);
        } else {
            if (!object.contains(segment)) delta += segment.size() * 2;
            object.insert(segment, next);
        }
        presence = withChild(presence, segment, std::move(childPresence));
        return object;
    }
    if (!node.isArray()) throw A2uiDataError(QStringLiteral("Cannot set path %1 through a primitive").arg(childPath.toString()));
    const int index = arrayIndex(segment);
    if (index < 0) throw A2uiDataError(QStringLiteral("Cannot set path: non-numeric segment %1").arg(segment));
    if (index > 10000) throw A2uiDataError(QStringLiteral("Array index limit 10000 exceeded"));
    auto array = node.toArray();
    const qsizetype added = qMax(qsizetype(0), qsizetype(index) + 1 - array.size());
    if (added > maxPadding - padding) throw A2uiDataError(QStringLiteral("Array padding limit exceeded"));
    padding += added;
    delta += added * limits::JsonNodeBytes;
    auto holes = presence ? presence->holes : QSet<int>{};
    // Detach each container once, then append/insert through its unique owner.
    // Do not build a pointer (or retain a QJsonValueRef) for each padded slot.
    for (qsizetype i = array.size(); i <= index; ++i) {
        holes.insert(int(i));
        array.append(QJsonValue(QJsonValue::Null));
    }
    const QJsonValue previous = array.at(index);
    const auto next = update(childPresence, previous, segments, offset + 1, childPath, value, padding, maxPadding, delta, visits);
    if (next.isUndefined()) {
        array[index] = QJsonValue(QJsonValue::Null);
        holes.insert(index);
        delta += limits::JsonNodeBytes;
    } else {
        array[index] = next;
        holes.remove(index);
    }
    presence = withChild(presence, segment, std::move(childPresence));
    presence = withHoles(presence, std::move(holes));
    return array;
}
static std::function<void()> collect(const std::shared_ptr<DataModelState> &state)
{
    if (!state->alive || state->disposed) return {};
    const auto dirty = std::exchange(state->dirty, {});
    // Registration order is deterministic, including duplicate watched paths.
    std::vector<std::pair<std::shared_ptr<PathSlot>, QJsonValue>> wave;
    auto ids = dirty.values(); std::sort(ids.begin(), ids.end());
    for (auto id : ids) {
        auto slot = state->listeners.value(id);
        if (!slot || !slot->active) continue;
        auto next = watched(state->tree, slot->path);
        if (next == slot->last) continue;
        slot->last = next;
        wave.emplace_back(slot, next.json);
    }
    return [state, wave = std::move(wave)] {
        for (const auto &[slot, value] : wave) {
            if (!slot->active) continue;
            state->scheduler.invoke([slot, value] { slot->callback(value); });
        }
    };
}
DataModel::DataModel(QJsonValue initial, ReactiveScheduler scheduler, DataModelLimits limits) : m_state(std::make_shared<DataModelState>(scheduler))
{
    if (limits.maxDepth < 1 || limits.maxDepth > 512 || limits.maxPadding < 0 || limits.maxBytes < 32)
        throw A2uiDataError(QStringLiteral("Invalid data model limits"));
    validateDepth(initial, 0, limits.maxDepth);
    m_state->tree.root = initial.isUndefined() ? QJsonValue(QJsonObject{}) : initial;
    m_state->bytes = storageBytes(m_state->tree.root, m_state->accountingVisits);
    if (m_state->bytes > limits.maxBytes) throw A2uiDataError(QStringLiteral("Data model byte limit exceeded"));
    m_state->scheduler = scheduler;

    m_state->limits = limits;
}
DataModel::~DataModel() { m_state->alive = false; dispose(); }
void DataModel::dispose(bool clearStorage) noexcept
{
    auto state = m_state;
    state->disposed = true;
    for (const auto &slot : std::as_const(state->listeners)) slot->active = false;
    state->listeners.clear(); state->dirty.clear(); state->index = {};
    state->changes.dispose();
    if (clearStorage) {
        state->storageReleased = true;
        state->tree = {QJsonValue(QJsonValue::Undefined), {}};
        state->bytes = 0;
    }
}
QJsonValue DataModel::read(const std::shared_ptr<DataModelState> &state, const JsonPointer &path)
{
    if (!state || !state->alive) throw A2uiStateError(QStringLiteral("DataModel destroyed"));
    return readTree(state->tree, path);
}
QJsonValue DataModel::get(const JsonPointer &path) const { return read(m_state, path); }
QJsonValue DataModel::jsonSnapshot() const { return m_state->tree.root; }
ReactiveScheduler DataModel::scheduler() const { return m_state->scheduler; }
ReactiveBatch DataModel::batch() { return ReactiveBatch(m_state->scheduler); }
SubscriptionStats DataModel::subscriptionStats() const { SubscriptionStats stats; stats.dataPaths = m_state->listeners.size() + m_state->changes.subscriberCount(); return stats; }
DataModelDiagnostics DataModel::diagnostics() const
{
    return {m_state->bytes, m_state->accountingVisits,
            presenceBytes(m_state->tree.presence), holeCount(m_state->tree.presence), m_state->externalBytes};
}
const EventSource<JsonPointer> &DataModel::changes() const { return m_state->changes; }
void DataModel::set(const JsonPointer &path, QJsonValue value) { write(m_state, path, std::move(value)); }
void DataModel::write(const std::shared_ptr<DataModelState> &input, const JsonPointer &path, QJsonValue value)
{
    // A local owning reference is required if a callback deletes DataModel.
    auto state = input;
    if (!state || !state->alive) throw A2uiStateError(QStringLiteral("DataModel destroyed"));
    if (state->storageReleased) throw A2uiStateError(QStringLiteral("DataModel storage released"));
    const auto segments = path.segments();
    if (segments.size() > state->limits.maxDepth) throw A2uiDataError(QStringLiteral("Data depth limit exceeded"));
    const bool removing = value.isNull() || value.isUndefined();
    const auto oldAtPath = watched(state->tree, path);
    if (!removing && oldAtPath.json == value && !oldAtPath.presence) return;
    if (removing && segments.isEmpty() && state->tree.root == QJsonValue(QJsonObject{}) && !state->tree.presence) return;
    if (removing && !segments.isEmpty() && readTree(state->tree, path).isUndefined()) return;
    validateDepth(value, segments.size(), state->limits.maxDepth);
    auto candidate = state->tree;
    qsizetype delta = 0;
    state->accountingVisits = 0;
    if (segments.isEmpty()) {
        candidate.root = removing ? QJsonValue(QJsonObject{}) : value;
        candidate.presence.reset();
        delta = storageBytes(candidate.root, state->accountingVisits) - storageBytes(state->tree.root, state->accountingVisits);
    }
    else {
        qsizetype padding = 0;
        candidate.root = update(candidate.presence, candidate.root, segments, 0, {}, removing ? absent() : value, padding, state->limits.maxPadding, delta, state->accountingVisits);
    }
    delta += presenceBytes(candidate.presence) - presenceBytes(state->tree.presence);
    if (delta > state->limits.maxBytes - state->bytes - state->externalBytes)
        throw A2uiDataError(QStringLiteral("Data model byte limit exceeded"));
    // Compare only the addressed subtree, including sparse presence. Qt still
    // detaches containers along the path; it does not offer mutable JSON nodes.
    if (watched(candidate, path) == oldAtPath) return;
    state->bytes += delta;
    state->tree = std::move(candidate);
    if (state->disposed) return;
    ReactiveBatch batch(state->scheduler);
    state->index.affected(segments, 0, state->dirty);
    if (!state->dirty.empty()) state->scheduler.enqueuePrepared(state, [weak = std::weak_ptr<DataModelState>(state)]() -> std::function<void()> {
        if (auto s = weak.lock()) return collect(s);
        return {};
    });
    state->changes.publish(path);
}
StateSubscription<QJsonValue> DataModel::subscribe(const JsonPointer &path, std::function<void(QJsonValue)> callback) { return watch(m_state, path, std::move(callback)); }
StateSubscription<QJsonValue> DataModel::watch(const std::shared_ptr<DataModelState> &input, const JsonPointer &path, std::function<void(QJsonValue)> callback)
{
    auto state = input;
    if (!state || !state->alive || state->disposed) throw A2uiStateError(QStringLiteral("DataModel unavailable for subscription"));
    if (path.segments().size() > state->limits.maxDepth) throw A2uiDataError(QStringLiteral("Data depth limit exceeded"));
    if (state->listeners.size() >= limits::Listeners) throw A2uiDataError(QStringLiteral("Listener limit exceeded"));
    auto slot = std::make_shared<PathSlot>();
    slot->path = path; slot->last = watched(state->tree, path); slot->callback = std::move(callback);
    const auto id = ++state->next;
    slot->unlink = [weak = std::weak_ptr<DataModelState>(state), id, path] {
        if (auto s = weak.lock()) { s->listeners.remove(id); s->dirty.remove(id); s->index.erase(path.segments(), 0, id); }
    };
    state->listeners.insert(id, slot); state->index.add(path.segments(), 0, id);
    auto snapshot = [weak = std::weak_ptr<DataModelState>(state), path] {
        auto s = weak.lock(); return s && s->alive ? readTree(s->tree, path) : absent();
    };
    state->scheduler.invoke([slot, value = slot->last.json] { slot->callback(value); });
    return {Subscription(slot), std::move(snapshot)};
}
}

namespace a2ui {
std::shared_ptr<void> DataModel::retainExternal(QJsonValue value)
{
    const auto state = m_state;
    qsizetype visits = 0;
    const auto bytes = storageBytes(value, visits);
    if (state->storageReleased || bytes > state->limits.maxBytes - state->bytes - state->externalBytes)
        throw RpcLimitError(QStringLiteral("Surface retained RPC data byte limit exceeded"));
    state->externalBytes += bytes;
    return std::shared_ptr<void>(new char, [weak = std::weak_ptr<detail::DataModelState>(state), bytes](void *p) {
        delete static_cast<char *>(p);
        if (auto s = weak.lock()) s->externalBytes -= bytes;
    });
}
}
