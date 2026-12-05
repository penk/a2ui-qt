// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "mcpuibinding.h"
#include "nativefunctions.h"
#include "bindingaccess.h"
#include "codec.h"
#include <core/common/activation.h>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QPointer>
#include <QSet>
#include <QThread>
#include <QTimer>
#include <QUuid>
#include <algorithm>
#include <limits>

namespace a2ui::mcp {
namespace {
const QString mime = QStringLiteral("application/a2ui+json");
const QString notice = QStringLiteral("This tool provides a web app that this client cannot display");
const QString uiVersionReason = QStringLiteral("MCP UI requires explicit A2UI version 1.0");
struct UiVersionError final : A2uiExpressionError {
    UiVersionError() : A2uiExpressionError(uiVersionReason) {}
};
[[noreturn]] void reject(const char *reason) { throw A2uiExpressionError(QString::fromLatin1(reason)); }
qsizetype jsonBytes(const QJsonValue &value)
{
    return QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact).size();
}
bool userAudience(const QJsonObject &object)
{
    const auto audience = object.value(QStringLiteral("annotations")).toObject().value(QStringLiteral("audience"));
    return audience.isUndefined() || (audience.isArray() && audience.toArray().contains(QStringLiteral("user")));
}
bool nativeUri(const QString &uri)
{
    if (!uri.startsWith(QLatin1String("a2ui://")) || uri.toUtf8().size() > 4096) return false;
    for (QChar c : uri) if (c.unicode() <= 0x20 || c.unicode() == 0x7f) return false;
    const QUrl url(uri);
    if (!url.isValid() || url.isRelative() || url.host().isEmpty() || !url.userInfo().isEmpty()
        || url.authority().contains(QLatin1Char('@')) || url.hasFragment() || url.hasQuery()) return false;
    for (const auto &part : url.path(QUrl::FullyDecoded).split(QLatin1Char('/')))
        if (part == QLatin1String(".") || part == QLatin1String("..")) return false;
    return true;
}
QStringList references(const QJsonObject &source)
{
    const auto value = source.value(QStringLiteral("_meta")).toObject().value(QStringLiteral("ui")).toObject().value(QStringLiteral("resourceUri"));
    if (value.isUndefined() || value.isNull()) return {};
    const auto values = value.isArray() ? value.toArray() : QJsonArray{value};
    QStringList out;
    for (const auto &entry : values) {
        if (!entry.isString()) reject("Invalid UI resource reference");
        const auto uri = entry.toString();
        if (!uri.isEmpty() && !out.contains(uri)) out.append(uri);
    }
    return out;
}
QJsonValue parseContainer(const QString &text)
{
    QJsonParseError error;
    const auto doc = QJsonDocument::fromJson(text.toUtf8(),&error);
    if (error.error != QJsonParseError::NoError) return QJsonValue(QJsonValue::Undefined);
    if (doc.isObject()) return doc.object();
    if (doc.isArray()) return doc.array();
    return QJsonValue(QJsonValue::Undefined);
}
QJsonObject shape(QString name, QJsonObject args, const QJsonObject &result)
{
    QJsonObject payload{{QStringLiteral("toolName"),name},{QStringLiteral("toolInput"),args},{QStringLiteral("toolResult"),result}};
    if (result.value(QStringLiteral("structuredContent")).isObject()) payload.insert(QStringLiteral("structuredContent"),result.value(QStringLiteral("structuredContent")));
    QStringList blocks;
    for (const auto &entry : result.value(QStringLiteral("content")).toArray()) {
        const auto block = entry.toObject();
        if (userAudience(block) && block.value(QStringLiteral("type")) == QJsonValue(QStringLiteral("text"))) blocks.append(block.value(QStringLiteral("text")).toString());
    }
    if (!blocks.isEmpty()) {
        const auto text = blocks.join(QLatin1Char('\n'));
        payload.insert(QStringLiteral("text"),text);
        auto parsed = parseContainer(text);
        if (parsed.isUndefined() && blocks.size() >= 2) {
            QJsonArray values;
            for (const auto &block : blocks) { auto value = parseContainer(block); if (!value.isUndefined()) values.append(value); }
            if (!values.isEmpty()) parsed = values;
        }
        if (!parsed.isUndefined()) payload.insert(QStringLiteral("json"),parsed);
    }
    return payload;
}
}
struct McpUiBinding::Private : std::enable_shared_from_this<Private> {
    QPointer<McpUiBinding> owner;
    MessageProcessor *processor;
    QPointer<SurfaceGroupModel> model;
    BindingOptions options;
    bool active = true;
    quint64 sequence = 0, grantGeneration = 0;
    QElapsedTimer clock;
    QPointer<QTimer> timer;
    QString noticePrefix = QStringLiteral("mcpNotice") + QUuid::createUuid().toString(QUuid::Id128);
    struct Peer;
    struct Grant {
        ToolGrant config;
        InvocationOrigin origin;
        QPointer<SurfaceModel> surface;
        std::weak_ptr<Peer> peer;
        bool active = true;
        QMetaObject::Connection disposal;
    };
    struct Operation {
        quint64 id = 0, epoch = 0;
        bool active = true, html = false;
        std::shared_ptr<Grant> grant;
        std::shared_ptr<Peer> peer;
        InvocationOrigin origin;
        std::optional<DataContext> data;
        QString name, target;
        QJsonObject args, descriptor, result, payload;
        QStringList uris;
        QJsonArray messages, inlineMessages;
        QMap<QString,QStringList> templates;
        qsizetype bytes = 0, resources = 0;
        qint64 deadline = 0;
        std::weak_ptr<DeferredFunctionResult> deferred;
        RequestHandle request;
    };
    struct Owned { QPointer<SurfaceModel> surface; quint64 peer = 0; };
    struct Installation { QStringList ids; QList<InvocationOrigin> origins; };
    struct ResourceDocument { QJsonArray messages; QStringList uris; qsizetype bytes = 0, parts = 0; bool html = false; };
    struct CacheEntry { ResourceDocument document; qint64 expires = 0; };
    struct Fetch {
        QString key, uri;
        std::shared_ptr<Peer> peer;
        quint64 epoch = 0;
        RequestHandle request;
        QMap<quint64,std::function<void(QString,ResourceDocument)>> waiters;
    };
    struct Peer {
        QString id;
        QPointer<McpClient> client;
        quint64 identity = 0, epoch = 0;
        QList<QMetaObject::Connection> connections;
        QMap<QString,CacheEntry> cache;
        QStringList lru;
        qsizetype cacheBytes = 0;
        QMap<QString,std::shared_ptr<Fetch>> fetches;
        QSet<quint64> operations;
    };
    struct Probe { QString id; QList<QPointer<SurfaceModel>> additions; };
    struct Latest { InvocationOrigin origin; QString path; quint64 id; };
    QMap<QString,std::shared_ptr<Peer>> peers;
    QList<std::shared_ptr<Grant>> grants;
    QMap<quint64,std::shared_ptr<Operation>> operations;
    QMap<QString,Owned> owned;
    QMap<QString,Installation> installed;
    QList<std::shared_ptr<Probe>> probes;
    QList<Latest> latest;
    Private(McpUiBinding *o, MessageProcessor &p, BindingOptions opts)
        : owner(o), processor(&p), model(&p.model()), options(std::move(opts)) { clock.start(); }
    void arm()
    {
        if (!timer) return;
        qint64 deadline = std::numeric_limits<qint64>::max();
        for (const auto &op : operations) deadline = qMin(deadline,op->deadline);
        if (!active || operations.isEmpty()) timer->stop();
        else timer->start(int(std::clamp<qint64>(deadline-clock.elapsed(),1,std::numeric_limits<int>::max())));
    }
    void expire()
    {
        for (const auto &op : operations.values()) if (op->deadline <= clock.elapsed()) finish(op,QStringLiteral("MCP operation deadline expired"));
        arm();
    }
    bool live(const std::shared_ptr<Operation> &op) const
    {
        return owner && active && model && op->active && clock.elapsed() < op->deadline && op->grant->active && op->grant->surface
            && op->origin.active() && op->origin.sameSurface(op->grant->origin)
            && op->peer->client && op->peer->epoch == op->epoch && op->peer->client->state() == McpClient::Ready;
    }
    bool admit(const std::shared_ptr<Operation> &op)
    {
        if (!live(op)) return false;
        bool permitted = false;
        try {
            const auto predicate = op->grant->config.arguments;
            permitted = predicate && predicate(op->args);
        } catch (...) {}
        return permitted && live(op);
    }
    bool uriAllowed(const std::shared_ptr<Grant> &grant, const QString &uri) const
    {
        if (!grant->config.allowHydration || !nativeUri(uri)) return false;
        if (grant->config.resourceUris.contains(uri)) return true;
        for (const auto &prefix : grant->config.resourcePrefixes)
            if (uri.startsWith(prefix)) return true;
        return false;
    }
    QString key(const Peer &peer, const QString &uri) const { return QString::number(peer.identity) + QLatin1Char(':') + QString::number(peer.epoch) + QLatin1Char(':') + uri; }
    QString installKey(const Peer &peer, const QString &uri) const { return QString::number(peer.identity) + QLatin1Char(':') + uri; }
    qsizetype cacheEntryShare() const { return options.maxTemplateEntries / qMax(qsizetype(1),peers.size()); }
    qsizetype cacheByteShare() const { return options.maxTemplateBytes / qMax(qsizetype(1),peers.size()); }
    void forgetCache(Peer &peer, const QString &entry)
    {
        auto it = peer.cache.find(entry);
        if (it != peer.cache.end()) { peer.cacheBytes -= it->document.bytes; peer.cache.erase(it); }
        peer.lru.removeAll(entry);
    }
    void trimCache(Peer &peer, qsizetype entries = 0, qsizetype bytes = 0)
    {
        while (!peer.lru.isEmpty() && (peer.cache.size()+entries > cacheEntryShare()
            || bytes > cacheByteShare()-peer.cacheBytes)) forgetCache(peer,peer.lru.first());
    }
    void prunePresentation()
    {
        for (const auto &id : owned.keys()) {
            const auto entry = owned.value(id);
            if (!model || !entry.surface || entry.surface->isDisposed() || model->surface(id) != entry.surface.data()) owned.remove(id);
        }
        for (const auto &entry : installed.keys()) {
            bool live = false;
            for (const auto &origin : installed.value(entry).origins) live = live || origin.active();
            // Keep partial installations so their next use is refused. Each
            // retained installation still has at least one live owned surface.
            if (!live) installed.remove(entry);
        }
    }
    QList<std::shared_ptr<Fetch>> takeCache(Peer &peer)
    {
        peer.cache.clear(); peer.lru.clear(); peer.cacheBytes = 0;
        return std::exchange(peer.fetches,{}).values();
    }
    void cancelFetches(const QList<std::shared_ptr<Fetch>> &pending, const QString &reason)
    {
        for (const auto &request : pending) {
            request->request.cancel();
            for (const auto &waiter : std::exchange(request->waiters,{})) waiter(reason,{});
        }
    }
    void clearCache()
    {
        QList<std::shared_ptr<Fetch>> pending;
        for (const auto &peer : peers) pending.append(takeCache(*peer));
        cancelFetches(pending,QStringLiteral("MCP resource cache invalidated"));
    }
    void invalidateResource(Peer &peer, const QString &uri)
    {
        const auto entry = key(peer,uri);
        forgetCache(peer,entry);
        if (auto request = peer.fetches.take(entry))
            cancelFetches({request},QStringLiteral("MCP resource changed"));
    }
    void finish(const std::shared_ptr<Operation> &op, QString error = {}, bool cancelled = false)
    {
        if (!op->active) return;
        op->active = false;
        operations.remove(op->id); op->peer->operations.remove(op->id);
        arm();
        latest.erase(std::remove_if(latest.begin(),latest.end(),[&](const Latest &item) { return item.id == op->id; }),latest.end());
        const auto pendingFetches = op->peer->fetches.values();
        for (const auto &fetch : pendingFetches) {
            fetch->waiters.remove(op->id);
            if (fetch->waiters.isEmpty()) { op->peer->fetches.remove(fetch->key); fetch->request.cancel(); }
        }
        op->request.cancel();
        if (auto result = op->deferred.lock()) {
            if (cancelled) result->cancel();
            else if (!error.isEmpty()) result->reject(error);
            else result->resolve(op->payload);
        }
    }
    void revoke(const InvocationOrigin &origin)
    {
        for (const auto &grant : grants) if (grant->origin.sameSurface(origin)) grant->active = false;
        for (const auto &op : operations.values()) if (op->origin.sameSurface(origin)) finish(op,{},true);
    }
    void removeOwned(quint64 peer = 0)
    {
        if (!model) { owned.clear(); installed.clear(); return; }
        for (const auto &id : owned.keys()) {
            const auto entry = owned.value(id);
            if (peer && entry.peer != peer) continue;
            owned.remove(id);
            if (model && entry.surface && model->surface(id) == entry.surface.data()) model->deleteSurface(id);
        }
        if (!peer) installed.clear();
        else {
            const auto prefix = QString::number(peer) + QLatin1Char(':');
            for (const auto &entry : installed.keys()) if (entry.startsWith(prefix)) installed.remove(entry);
        }
    }
    void peerChanged(const std::shared_ptr<Peer> &peer, bool withdraw)
    {
        const auto pending = peer->operations;
        ++peer->epoch;
        cancelFetches(takeCache(*peer),QStringLiteral("MCP resource cache invalidated"));
        for (auto id : pending) if (auto op = operations.value(id)) finish(op,QStringLiteral("MCP client changed"));
        if (withdraw) removeOwned(peer->identity);
    }
    void shutdown()
    {
        if (!active) return;
        active = false;
        for (const auto &grant : grants) { grant->active = false; QObject::disconnect(grant->disposal); }
        grants.clear();
        for (const auto &op : operations.values()) finish(op,{},true);
        for (const auto &peer : peers) for (auto connection : peer->connections) QObject::disconnect(connection);
        clearCache(); peers.clear(); removeOwned();
    }
    QJsonArray decodeUi(const QString &text, bool &html)
    {
        QJsonParseError error;
        const auto document = QJsonDocument::fromJson(text.toUtf8(),&error);
        if (error.error != QJsonParseError::NoError || (!document.isArray() && !document.isObject())) reject("Invalid typed A2UI resource JSON");
        const auto messages = document.isArray() ? document.array() : QJsonArray{document.object()};
        if (messages.size() > options.maxMessages) reject("A2UI message budget exceeded");
        if (auto invalid = detail::checkValue(messages,{},options.maxExchangeBytes)) reject("A2UI structure budget exceeded");
        bool documentHtml = false;
        for (const auto &message : messages) {
            const auto object = message.toObject();
            if (!message.isObject()) reject("Invalid A2UI message envelope");
            if (object.value(QStringLiteral("version")) != QJsonValue(QStringLiteral("1.0"))) throw UiVersionError();
            for (const auto &kind : {QStringLiteral("createSurface"),QStringLiteral("updateComponents")}) {
                for (const auto &component : object.value(kind).toObject().value(QStringLiteral("components")).toArray())
                    if (component.toObject().value(QStringLiteral("component")) == QJsonValue(QStringLiteral("McpApp"))) documentHtml = true;
            }
        }
        const auto parsed = parseAll(messages);
        for (const auto &message : parsed)
            if (!std::holds_alternative<CreateSurfaceMessage>(message) && !std::holds_alternative<UpdateComponentsMessage>(message)
                && !std::holds_alternative<UpdateDataModelMessage>(message) && !std::holds_alternative<DeleteSurfaceMessage>(message))
                reject("RPC messages are forbidden in MCP UI resources");
        // The entire App document is withheld. Independently typed native data
        // can still be processed; the notice itself uses a host catalog.
        html = html || documentHtml;
        return documentHtml ? QJsonArray{} : messages;
    }
    void appendMessages(const std::shared_ptr<Operation> &op, const QJsonArray &messages)
    {
        if (messages.size() > options.maxMessages - op->messages.size()) reject("A2UI message budget exceeded");
        for (const auto &message : messages) op->messages.append(message);
    }
    void preflight(const std::shared_ptr<Operation> &op)
    {
        if (!live(op)) reject("MCP operation no longer admitted");
        QSet<QString> created, removed;
        for (const auto &message : op->messages) {
            const auto object = message.toObject();
            QString kind;
            for (const auto &candidate : {QStringLiteral("createSurface"),QStringLiteral("updateComponents"),QStringLiteral("updateDataModel"),QStringLiteral("deleteSurface")})
                if (object.contains(candidate)) kind = candidate;
            const auto id = object.value(kind).toObject().value(QStringLiteral("surfaceId")).toString();
            if (id.isEmpty()) reject("Missing A2UI surface identity");
            if (kind == QLatin1String("createSurface")) {
                if (created.contains(id) || removed.contains(id) || model->surface(id)) reject("A2UI surface collision");
                created.insert(id);
            } else {
                if (removed.contains(id)) reject("A2UI update after deletion");
                if (!created.contains(id)) {
                    const auto entry = owned.value(id);
                    if (!entry.surface || entry.peer != op->peer->identity || model->surface(id) != entry.surface.data() || entry.surface->isDisposed()) reject("Foreign or replaced A2UI surface");
                }
                if (kind == QLatin1String("deleteSurface")) removed.insert(id);
            }
        }
    }
    void apply(const std::shared_ptr<Operation> &op)
    {
        preflight(op);
        QList<QPair<QString,QPointer<SurfaceModel>>> added;
        try {
            for (const auto &message : op->messages) {
                if (!live(op)) reject("MCP operation withdrawn during hydration");
                const auto object = message.toObject();
                if (object.contains(QStringLiteral("createSurface"))) {
                    const auto id = object.value(QStringLiteral("createSurface")).toObject().value(QStringLiteral("surfaceId")).toString();
                    if (model->surface(id)) reject("A2UI surface collision during hydration");
                    auto probe = std::make_shared<Probe>(); probe->id = id; probes.append(probe);
                    try { processor->processMessages(message); } catch (...) {
                        probes.removeAll(probe);
                        if (probe->additions.size() == 1 && model && probe->additions[0]
                            && model->surface(id) == probe->additions[0].data()) added.append({id,probe->additions[0]});
                        throw;
                    }
                    probes.removeAll(probe);
                    if (probe->additions.size() == 1 && model && probe->additions[0]
                        && model->surface(id) == probe->additions[0].data()) added.append({id,probe->additions[0]});
                    if (!live(op) || probe->additions.size() != 1 || !probe->additions[0]
                        || model->surface(id) != probe->additions[0].data() || probe->additions[0]->isDisposed()) reject("A2UI surface changed during creation");
                    owned.insert(id,{probe->additions[0],op->peer->identity});
                    if (owner) emit owner->surfaceAvailable(id);
                } else {
                    QString id;
                    for (const auto &kind : {QStringLiteral("updateComponents"),QStringLiteral("updateDataModel"),QStringLiteral("deleteSurface")})
                        if (object.contains(kind)) id = object.value(kind).toObject().value(QStringLiteral("surfaceId")).toString();
                    const auto entry = owned.value(id);
                    if (!entry.surface || model->surface(id) != entry.surface.data() || entry.peer != op->peer->identity) reject("A2UI ownership changed during hydration");
                    processor->processMessages(message);
                    if (object.contains(QStringLiteral("deleteSurface"))) owned.remove(id);
                }
            }
        } catch (...) {
            for (const auto &[id,surface] : added) {
                if (model && surface && model->surface(id) == surface.data()) { owned.remove(id); model->deleteSurface(id); }
            }
            throw;
        }
    }
    bool installedLive(const std::shared_ptr<Operation> &op, const QString &uri)
    {
        auto it = installed.find(installKey(*op->peer,uri));
        if (it == installed.end()) return false;
        qsizetype alive = 0;
        for (qsizetype i = 0; i < it->ids.size(); ++i) {
            auto surface = model->surface(it->ids[i]);
            if (surface && it->origins[i].active()
                && it->origins[i].sameSurface(DataContext(surface->dataModel(),{},*surface).invocationOrigin())) ++alive;
        }
        if (alive && alive != it->ids.size()) reject("Partially live A2UI template installation");
        if (!alive) installed.erase(it);
        return alive != 0;
    }
    void finishUi(const std::shared_ptr<Operation> &op)
    {
        if (!live(op)) { finish(op,QStringLiteral("MCP operation withdrawn")); return; }
        try {
            if (op->html) op->payload.insert(QStringLiteral("unsupportedUi"),notice);
            if (auto error = detail::checkValue(op->payload,{},options.maxResultBytes)) reject("MCP function result budget exceeded");
            // All templates and inline input have been decoded before any apply.
            apply(op);
            for (auto it = op->templates.cbegin(); it != op->templates.cend(); ++it) {
                Installation installation;
                for (const auto &id : it.value()) {
                    const auto entry = owned.value(id);
                    if (!entry.surface || !model || model->surface(id) != entry.surface.data()) continue;
                    installation.ids.append(id);
                    installation.origins.append(DataContext(entry.surface->dataModel(),{},*entry.surface).invocationOrigin());
                }
                if (!installation.ids.isEmpty()) installed.insert(installKey(*op->peer,it.key()),installation);
            }
            if (!live(op)) { finish(op,{},true); return; }
            if (op->html) {
                if (owner) emit owner->unsupportedUi(notice);
                if (!live(op)) { finish(op,{},true); return; }
                if (op->grant->config.allowHydration) {
                    const auto id = noticePrefix + QString::number(op->id);
                    auto saved = op->messages;
                    const QJsonObject text{{QStringLiteral("id"),QStringLiteral("root")},
                        {QStringLiteral("component"),QStringLiteral("Text")},{QStringLiteral("text"),notice}};
                    const QJsonObject body{{QStringLiteral("surfaceId"),id},{QStringLiteral("catalogId"),options.noticeCatalogId},
                        {QStringLiteral("components"),QJsonArray{text}}};
                    op->messages = QJsonArray{QJsonObject{{QStringLiteral("version"),QStringLiteral("1.0")},{QStringLiteral("createSurface"),body}}};
                    apply(op); op->messages = std::move(saved);
                }
                op->payload.insert(QStringLiteral("unsupportedUi"),notice);
            }
            if (!live(op)) { finish(op,{},true); return; }
            if (auto error = detail::checkValue(op->payload,{},options.maxResultBytes)) reject("MCP function result budget exceeded");
            bool newest = false;
            for (const auto &item : latest) if (item.id == op->id && item.path == op->target && item.origin.sameSurface(op->origin)) newest = true;
            if (!op->target.isEmpty() && newest) op->data->set(op->target,op->payload);
            if (!live(op)) { finish(op,{},true); return; }
            if (op->payload.contains(QStringLiteral("text")) && owner) emit owner->textReceived(op->payload.value(QStringLiteral("text")).toString());
            if (live(op)) finish(op); else finish(op,{},true);
        } catch (const A2uiError &) { finish(op,QStringLiteral("MCP UI or target validation failed")); }
        catch (...) { finish(op,QStringLiteral("MCP result processing failed")); }
    }
    void fetch(const std::shared_ptr<Operation> &op, const QString &uri, std::function<void(QString,ResourceDocument)> done)
    {
        if (!uriAllowed(op->grant,uri)) reject("MCP UI resource is not granted");
        const auto cacheKey = key(*op->peer,uri);
        auto &peer = *op->peer;
        auto cached = peer.cache.find(cacheKey);
        if (cached != peer.cache.end() && cached->expires > clock.elapsed()) {
            for (const auto &contentUri : cached->document.uris)
                if (!uriAllowed(op->grant,contentUri)) reject("Cached resource URI is not granted");
            peer.lru.removeAll(cacheKey); peer.lru.append(cacheKey); done({},cached->document); return;
        }
        forgetCache(peer,cacheKey);
        if (auto pending = peer.fetches.value(cacheKey)) { pending->waiters.insert(op->id,std::move(done)); return; }
        auto request = std::make_shared<Fetch>(); request->key = cacheKey; request->uri = uri; request->peer = op->peer; request->epoch = op->epoch;
        request->waiters.insert(op->id,std::move(done)); peer.fetches.insert(cacheKey,request);
        auto weak = weak_from_this();
        request->request = op->peer->client->readResource(uri,[weak,request](Reply reply) {
            auto self = weak.lock();
            if (!self || !self->owner || !self->active || request->peer->fetches.value(request->key) != request) return;
            request->peer->fetches.remove(request->key);
            QString failure;
            ResourceDocument document;
            try {
                if (!request->peer->client || request->peer->epoch != request->epoch || !reply.ok()) reject("Resource request failed");
                QList<ResourceContent> contents;
                if (McpClient::decodeResources(reply,request->peer->client->serverInfo().version,contents)) reject("Invalid resource result");
                document.bytes = jsonBytes(reply.result);
                for (const auto &content : contents) {
                    if (!userAudience(content.raw)) continue;
                    if (content.mimeType.startsWith(QLatin1String("text/html"),Qt::CaseInsensitive)) { document.html = true; continue; }
                    if (content.mimeType != mime) continue;
                    if (++document.parts > self->options.maxResources) reject("Resource part count exceeded");
                    if (!content.isText || !nativeUri(content.uri)) reject("Invalid typed resource content");
                    // Each waiter separately admits returned content identifiers.
                    for (auto id : request->waiters.keys()) {
                        auto op = self->operations.value(id);
                        if (op && !self->uriAllowed(op->grant,content.uri)) reject("Returned resource URI is not granted");
                    }
                    document.uris.append(content.uri);
                    const auto part = self->decodeUi(content.text,document.html);
                    if (part.size() > self->options.maxMessages-document.messages.size()) reject("Resource message budget exceeded");
                    for (const auto &message : part) document.messages.append(message);
                }
                const auto ttl = request->peer->client->serverInfo().version == Version::V20260728
                    ? reply.result.value(QStringLiteral("ttlMs")).toInteger() : self->options.legacyTemplateTtlMs;
                if (self->cacheEntryShare() > 0 && document.bytes <= self->cacheByteShare() && ttl > 0) {
                    auto &peer = *request->peer;
                    self->trimCache(peer,1,document.bytes);
                    peer.cache.insert(request->key,{document,self->clock.elapsed()+qMin<qint64>(ttl,86400000)});
                    peer.lru.append(request->key); peer.cacheBytes += document.bytes;
                }
            } catch (const UiVersionError &) { failure = uiVersionReason; }
            catch (...) { failure = QStringLiteral("MCP resource validation failed"); }
            const auto waiters = std::exchange(request->waiters,{});
            for (const auto &waiter : waiters) {
                if (!self->owner || !self->active) break;
                waiter(failure,document);
            }
        },[weak,request] {
            auto self = weak.lock();
            if (!self || !self->owner || !self->active || request->peer->fetches.value(request->key) != request) return false;
            for (auto id : request->waiters.keys()) {
                auto op = self->operations.value(id);
                if (op && self->live(op) && self->uriAllowed(op->grant,request->uri)) return true;
            }
            return false;
        });
        if (peer.fetches.value(request->key) != request) request->request.cancel();
    }
    void resourcesNext(const std::shared_ptr<Operation> &op, qsizetype index)
    {
        if (!live(op)) { finish(op,{},true); return; }
        if (index == op->uris.size()) { appendMessages(op,op->inlineMessages); finishUi(op); return; }
        const auto uri = op->uris[index];
        if (uri.startsWith(QLatin1String("ui://"))) { op->html = true; resourcesNext(op,index+1); return; }
        auto weak = weak_from_this();
        fetch(op,uri,[weak,op,uri,index](QString error,ResourceDocument document) {
            auto self = weak.lock();
            if (!self || !op->active) return;
            if (!error.isEmpty() || !self->live(op)) { self->finish(op,error.isEmpty() ? QStringLiteral("MCP operation withdrawn") : error); return; }
            try {
                op->bytes += document.bytes;
                op->resources += qMax(qsizetype(0),document.parts-1);
                if (op->resources > self->options.maxResources) reject("MCP resource count exceeded");
                op->html = op->html || document.html;
                if (op->bytes > self->options.maxExchangeBytes) reject("MCP operation byte budget exceeded");
                if (!self->installedLive(op,uri)) {
                    // Templates are applied with the inline messages at the end;
                    // record their created IDs for installation after that apply.
                    QStringList ids;
                    for (const auto &message : document.messages) {
                        auto id = message.toObject().value(QStringLiteral("createSurface")).toObject().value(QStringLiteral("surfaceId")).toString();
                        if (!id.isEmpty()) ids.append(id);
                    }
                    op->templates.insert(uri,ids);
                    self->appendMessages(op,document.messages);
                }
                self->resourcesNext(op,index+1);
            } catch (...) { self->finish(op,QStringLiteral("MCP template validation failed")); }
        });
    }
    void gotResult(const std::shared_ptr<Operation> &op, Reply reply)
    {
        if (!op->active) return;
        if (!live(op) || !reply.ok()) { finish(op,QStringLiteral("MCP tool request failed")); return; }
        try {
            op->result = reply.result; op->bytes = jsonBytes(reply.result);
            op->payload = shape(op->name,op->args,reply.result);
            if (auto error = detail::checkValue(op->payload,{},options.maxResultBytes)) reject("MCP function result budget exceeded");
            op->uris = references(reply.result); if (op->uris.isEmpty()) op->uris = references(op->descriptor);
            op->resources = op->uris.size();
            if (op->resources > options.maxResources) reject("MCP resource count exceeded");
            QJsonArray inlineMessages;
            for (const auto &entry : reply.result.value(QStringLiteral("content")).toArray()) {
                const auto block = entry.toObject(); if (!userAudience(block)) continue;
                if (block.value(QStringLiteral("type")) == QJsonValue(QStringLiteral("resource_link"))) {
                    if (block.value(QStringLiteral("uri")).toString().startsWith(QLatin1String("ui://"))
                        || block.value(QStringLiteral("mimeType")).toString().startsWith(QLatin1String("text/html"),Qt::CaseInsensitive)) op->html = true;
                    continue;
                }
                if (block.value(QStringLiteral("type")) != QJsonValue(QStringLiteral("resource"))) continue;
                const auto resource = block.value(QStringLiteral("resource")).toObject();
                if (!userAudience(resource)) continue;
                const auto contentMime = resource.value(QStringLiteral("mimeType")).toString();
                if (contentMime.startsWith(QLatin1String("text/html"),Qt::CaseInsensitive)) { op->html = true; continue; }
                if (contentMime != mime) continue;
                if (++op->resources > options.maxResources) reject("MCP resource count exceeded");
                if (block.contains(QStringLiteral("mimeType")) && block.value(QStringLiteral("mimeType")) != QJsonValue(mime)) reject("Conflicting A2UI MIME declarations");
                if (!uriAllowed(op->grant,resource.value(QStringLiteral("uri")).toString()) || !resource.value(QStringLiteral("text")).isString()
                    || resource.contains(QStringLiteral("blob"))) reject("Typed inline resource is not granted or not text");
                const auto messages = decodeUi(resource.value(QStringLiteral("text")).toString(),op->html);
                for (const auto &message : messages) inlineMessages.append(message);
            }
            const bool nativeReferences = std::any_of(op->uris.cbegin(),op->uris.cend(),[](const QString &uri) {
                return !uri.startsWith(QLatin1String("ui://"));
            });
            if ((nativeReferences || !inlineMessages.isEmpty()) && !op->grant->config.allowHydration) reject("MCP UI hydration is not granted");
            // Keep inline data after templates, regardless of wire order.
            op->inlineMessages = inlineMessages;
            resourcesNext(op,0);
        } catch (const UiVersionError &) { finish(op,uiVersionReason); }
        catch (...) { finish(op,QStringLiteral("MCP result validation failed")); }
    }
    FunctionResult invoke(const QJsonObject &args, FunctionInvocationContext &context)
    {
        if (!owner || !active || !model || context.evaluation.caller != Caller::Renderer || !context.origin.active()) reject("MCP binding is not available");
        if (!args.value(QStringLiteral("name")).isString()) reject("MCP tool name must be a string");
        const auto name = args.value(QStringLiteral("name")).toString();
        const auto argumentValue = args.value(QStringLiteral("arguments"));
        if (!argumentValue.isUndefined() && !argumentValue.isObject()) reject("MCP arguments must resolve to an object");
        const auto arguments = argumentValue.isUndefined() ? QJsonObject{} : argumentValue.toObject();
        QList<std::shared_ptr<Grant>> routes;
        for (const auto &grant : grants)
            if (grant->active && grant->surface && grant->config.toolName == name && grant->origin.sameSurface(context.origin))
                if (auto peer = grant->peer.lock(); peer && peer->client && peer->client->state() == McpClient::Ready) routes.append(grant);
        if (routes.size() != 1) reject("MCP tool route is ungranted or ambiguous");
        const auto grant = routes[0]; const auto peer = grant->peer.lock();
        Tool descriptor;
        for (const auto &tool : peer->client->tools()) if (tool.name == name) descriptor = tool;
        if (!descriptor.enabled) reject("MCP tool is not available");
        if (grant->config.mode == ToolGrant::ActivatedAction) {
            if (context.evaluation.use != EvaluationUse::Action || !context.evaluation.userActivated || !UserActivationScope::active()) reject("MCP effect requires an activated action");
        } else if (descriptor.annotations.value(QStringLiteral("destructiveHint")).toBool()
            || (descriptor.annotations.contains(QStringLiteral("readOnlyHint")) && !descriptor.annotations.value(QStringLiteral("readOnlyHint")).toBool()))
            reject("Effecting tool cannot run in the background");
        QString target;
        if (args.contains(QStringLiteral("targetDataPath"))) {
            if (!args.value(QStringLiteral("targetDataPath")).isString() || !grant->config.allowTargetWrite) reject("MCP target write is not granted");
            target = detail::dataTarget(context.data,args.value(QStringLiteral("targetDataPath")).toString());
        }
        qsizetype surfaceCalls = 0;
        for (const auto &op : operations) if (op->origin.sameSurface(context.origin)) ++surfaceCalls;
        if (operations.size() >= options.maxOperations || surfaceCalls >= options.maxSurfaceOperations) reject("MCP operation capacity exceeded");
        auto op = std::make_shared<Operation>(); op->id = ++sequence; op->epoch = peer->epoch;
        op->deadline = clock.elapsed()+options.callTimeoutMs;
        op->grant = grant; op->peer = peer; op->origin = context.origin; op->data = context.data;
        op->name = name; op->args = arguments; op->target = target; op->descriptor = descriptor.raw;
        if (!admit(op)) reject("MCP tool arguments are not granted");
        auto weak = weak_from_this();
        auto deferred = std::make_shared<DeferredFunctionResult>([weak,id=op->id] {
            if (auto self = weak.lock()) if (auto op = self->operations.value(id)) self->finish(op,{},true);
        });
        op->deferred = deferred;
        operations.insert(op->id,op); peer->operations.insert(op->id); arm();
        if (!target.isEmpty()) {
            latest.erase(std::remove_if(latest.begin(),latest.end(),[&](const Latest &item) { return item.path == target && item.origin.sameSurface(op->origin); }),latest.end());
            latest.append({op->origin,target,op->id});
        }
        op->request = peer->client->callTool(name,arguments,[weak,op](Reply reply) {
            if (auto self = weak.lock()) self->gotResult(op,std::move(reply));
        },[weak,op] { auto self = weak.lock(); return self && self->admit(op); });
        if (!op->active) op->request.cancel();
        return deferred;
    }
};

QString McpUiBinding::catalogId() { return QStringLiteral("https://github.com/penk/a2ui-qt/catalogs/mcp/native/v1/catalog.json"); }
McpUiBinding::McpUiBinding(MessageProcessor &processor, BindingOptions options, QObject *parent)
    : QObject(parent), d(std::make_shared<Private>(this,processor,std::move(options)))
{
    if (d->model->thread() != thread() || d->options.maxOperations < 1 || d->options.maxSurfaceOperations < 1
        || d->options.maxResources < 1 || d->options.maxResources > 64 || d->options.maxMessages < 1
        || d->options.maxExchangeBytes < 1 || d->options.maxResultBytes < 1 || d->options.maxTemplateEntries < 1
        || d->options.maxTextItems < 1 || d->options.maxTextItems > 16384
        || d->options.maxTextSubjectPoints < 1 || d->options.maxTextSubjectPoints > 1048576
        || d->options.maxTransformSteps < 1 || d->options.maxTransformSteps > 4000000
        || d->options.textTimeoutMs < 1 || d->options.textTimeoutMs > 1000
        || d->options.maxTemplateBytes < 1 || d->options.legacyTemplateTtlMs < 0 || d->options.callTimeoutMs < 1) throw A2uiStateError(QStringLiteral("Invalid MCP binding options"));
    auto weak = std::weak_ptr<Private>(d);
    d->timer = new QTimer(this); d->timer->setSingleShot(true); d->timer->setTimerType(Qt::PreciseTimer);
    connect(d->timer,&QTimer::timeout,this,[weak] { if (auto self = weak.lock()) self->expire(); });
    connect(&processor.model(),&SurfaceGroupModel::surfaceAdded,this,[weak](SurfaceModel *surface) {
        if (auto self = weak.lock()) for (const auto &probe : self->probes) if (probe->id == surface->id()) probe->additions.append(surface);
    });
    connect(&processor.model(),&SurfaceGroupModel::surfaceRemoved,this,[weak](const QString &) {
        if (auto self = weak.lock()) self->prunePresentation();
    });
    connect(&processor.model(),&QObject::destroyed,this,[weak] { if (auto self = weak.lock()) self->shutdown(); });
}
QPair<qsizetype,qsizetype> detail::BindingAccess::presentationRecords(const McpUiBinding &binding)
{
    return {binding.d->owned.size(),binding.d->installed.size()};
}
detail::BindingPeerRecords detail::BindingAccess::peerRecords(const McpUiBinding &binding, QStringView id)
{
    const auto peer = binding.d->peers.value(id.toString());
    if (!peer) return {};
    return {peer->cache.size(),peer->cacheBytes,peer->fetches.size(),peer->operations.size()};
}
McpUiBinding::~McpUiBinding() { auto self = d; self->owner.clear(); self->shutdown(); }
Catalog McpUiBinding::createCatalog() const
{
    auto document = Catalog::basic().api().document();
    document.insert(QStringLiteral("$id"),catalogId()); document.insert(QStringLiteral("catalogId"),catalogId());
    document.insert(QStringLiteral("title"),QStringLiteral("Native MCP functions"));
    document.remove(QStringLiteral("description")); document.remove(QStringLiteral("instructions"));
    document.insert(QStringLiteral("components"),QJsonObject{});
    auto definitions = document.value(QStringLiteral("$defs")).toObject();
    definitions.remove(QStringLiteral("anyComponent")); definitions.remove(QStringLiteral("anyFunction")); document.insert(QStringLiteral("$defs"),definitions);
    auto schemas = detail::nativeFunctionSchemas();
    schemas.insert(QStringLiteral("callMcpTool"),detail::functionSchema({
        {QStringLiteral("name"),detail::dynamicStringSchema()},{QStringLiteral("arguments"),detail::dynamicValueSchema()},
        {QStringLiteral("targetDataPath"),detail::dynamicStringSchema()}},{QStringLiteral("name")}));
    document.insert(QStringLiteral("functions"),schemas);
    auto implementations = detail::nativeFunctionImplementations(d->options);
    const auto weak = std::weak_ptr<Private>(d);
    implementations.insert(QStringLiteral("callMcpTool"),[weak](const QJsonObject &args,FunctionInvocationContext &context) -> FunctionResult {
        auto self = weak.lock(); if (!self) reject("MCP binding detached"); return self->invoke(args,context);
    });
    return Catalog(CatalogApi::fromJson(document),implementations);
}
void McpUiBinding::addClient(QString id, McpClient &client)
{
    auto self = d;
    if (!self->active || id.isEmpty() || id.toUtf8().size() > 256 || self->peers.contains(id) || client.thread() != thread()) throw A2uiStateError(QStringLiteral("Invalid MCP client registration"));
    for (const auto &peer : self->peers) if (peer->client == &client) throw A2uiStateError(QStringLiteral("MCP client already registered"));
    auto peer = std::make_shared<Private::Peer>(); peer->id = id; peer->client = &client; peer->identity = ++self->sequence;
    self->peers.insert(id,peer);
    // Host registration changes the equal cache shares. Rebalance cached data
    // only; pending reads and installed surfaces remain live.
    for (const auto &registered : self->peers) self->trimCache(*registered);
    auto weak = std::weak_ptr<Private>(self);
    peer->connections.append(connect(&client,&McpClient::stateChanged,this,[weak,peer](McpClient::State state) {
        if (auto self = weak.lock(); self && state != McpClient::Ready) self->peerChanged(peer,state == McpClient::Closed || state == McpClient::Failed);
    }));
    peer->connections.append(connect(&client,&McpClient::toolsChanged,this,[weak,peer] { if (auto self = weak.lock()) self->peerChanged(peer,false); }));
    peer->connections.append(connect(&client,&McpClient::resourceUpdated,this,[weak,peer](const QString &uri) { if (auto self = weak.lock()) self->invalidateResource(*peer,uri); }));
    peer->connections.append(connect(&client,&QObject::destroyed,this,[weak,peer] { if (auto self = weak.lock()) self->peerChanged(peer,true); }));
}
void McpUiBinding::removeClient(QStringView id)
{
    auto self = d; auto peer = self->peers.take(id.toString()); if (!peer) return;
    for (const auto &grant : self->grants) if (grant->peer.lock() == peer) grant->active = false;
    self->peerChanged(peer,true);
    for (auto connection : peer->connections) QObject::disconnect(connection);
}
void McpUiBinding::setGrants(QList<ToolGrant> values)
{
    auto self = d;
    if (!self->active) throw A2uiStateError(QStringLiteral("MCP binding detached"));
    QList<std::shared_ptr<Private::Grant>> prepared;
    for (auto &value : values) {
        const auto peer = self->peers.value(value.clientId);
        if (!peer || !value.surface || value.surface->isDisposed() || value.surface->thread() != thread() || value.toolName.isEmpty()
            || !value.arguments || (value.mode != ToolGrant::ActivatedAction && value.mode != ToolGrant::ReadOnlyBackground)) throw A2uiStateError(QStringLiteral("Invalid MCP tool grant"));
        for (const auto &uri : value.resourceUris) if (!nativeUri(uri)) throw A2uiStateError(QStringLiteral("Invalid granted resource URI"));
        for (const auto &prefix : value.resourcePrefixes) if (!nativeUri(prefix) || !prefix.endsWith(QLatin1Char('/'))) throw A2uiStateError(QStringLiteral("Invalid granted resource namespace"));
        auto grant = std::make_shared<Private::Grant>(); grant->surface = value.surface;
        grant->origin = DataContext(value.surface->dataModel(),{},*value.surface).invocationOrigin(); grant->peer = peer; grant->config = std::move(value);
        prepared.append(grant);
    }
    const auto generation = ++self->grantGeneration;
    const auto previous = self->grants;
    QList<std::shared_ptr<Private::Grant>> selected;
    for (const auto &candidate : prepared) {
        std::shared_ptr<Private::Grant> retained;
        for (const auto &old : previous) {
            const auto &a = old->config; const auto &b = candidate->config;
            if (old->active && old->surface && old->origin.active() && !selected.contains(old)
                && old->origin.sameSurface(candidate->origin) && old->peer.lock() == candidate->peer.lock()
                && a.clientId == b.clientId && a.toolName == b.toolName && old->surface == candidate->surface
                && a.mode == b.mode && a.allowTargetWrite == b.allowTargetWrite && a.allowHydration == b.allowHydration
                && a.resourceUris == b.resourceUris && a.resourcePrefixes == b.resourcePrefixes) { retained = old; break; }
        }
        if (retained) {
            // Swapping defers destruction of the old host predicate until the
            // new grant set and all cancellation callbacks have been published.
            retained->config.arguments.swap(candidate->config.arguments);
            selected.append(retained);
        } else selected.append(candidate);
    }
    for (const auto &grant : previous) if (!selected.contains(grant)) {
        grant->active = false; QObject::disconnect(grant->disposal);
    }
    self->grants = selected;
    auto weak = std::weak_ptr<Private>(self);
    for (const auto &grant : self->grants) if (!grant->disposal) {
        const auto origin = grant->origin;
        grant->disposal = connect(grant->surface,&SurfaceModel::aboutToDispose,this,[weak,origin] { if (auto self = weak.lock()) self->revoke(origin); });
    }
    for (const auto &op : self->operations.values()) {
        if (!op->grant->active) self->finish(op,{},true);
        if (!self->owner || !self->active || self->grantGeneration != generation) return;
    }
}
void McpUiBinding::revokeSurface(const InvocationOrigin &origin) { auto self = d; self->revoke(origin); }
void McpUiBinding::invalidateTemplates() { d->clearCache(); }
void McpUiBinding::close() { auto self = d; self->shutdown(); }
qsizetype McpUiBinding::pendingOperations() const { return d->operations.size(); }
}
