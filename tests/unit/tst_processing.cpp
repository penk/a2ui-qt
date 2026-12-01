// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <core/processing/surfaceaccess.h>
#include <core/processing/messageprocessor.h>
#include <core/datamodel/datacontext.h>
#include <core/common/activation.h>
#include <core/resolution/node.h>
#include <QDir>
#include <QFile>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonArray>
#include <QEvent>
#include <QTimer>
#include <QtTest/QTest>
#include <random>
#include <array>
#include <atomic>
#include <barrier>
#include <thread>
using namespace a2ui;
static QJsonObject envelope(QString action, QJsonObject body) { return {{QStringLiteral("version"), QStringLiteral("1.0")}, {action, body}}; }
static QJsonObject text(QString id, QJsonValue value) { return {{QStringLiteral("id"), id}, {QStringLiteral("component"), QStringLiteral("Text")}, {QStringLiteral("text"), value}}; }
static QJsonObject call(QString name, QJsonObject args = {}) { return {{QStringLiteral("@call"), name}, {QStringLiteral("args"), args}}; }
static QJsonObject create(QJsonArray components = {}) {
    QJsonObject body{{QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("catalogId"), QStringLiteral("basic")}};
    if (!components.isEmpty()) body.insert(QStringLiteral("components"), components);
    return envelope(QStringLiteral("createSurface"), body);
}
static QJsonObject update(QJsonArray components) { return envelope(QStringLiteral("updateComponents"), {{QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("components"), components}}); }
static QByteArray snapshot(SurfaceModel &s) {
    QJsonArray components; for (const auto &c : s.componentsModel().snapshot()) components.append(c.json());
    return QJsonDocument(QJsonObject{{QStringLiteral("components"), components}, {QStringLiteral("data"), s.dataModel().jsonSnapshot()}, {QStringLiteral("metadata"), QJsonValue::fromVariant(s.metadata())}}).toJson(QJsonDocument::Compact);
}
static Catalog extended(QMap<QString, FunctionImplementation> extra, QMap<QString, QJsonObject> argSchemas = {}, QMap<QString, QString> callers = {}) {
    const auto base = Catalog::basic(QStringLiteral("basic")); auto doc = base.api().document();
    auto functions = doc.value(QStringLiteral("functions")).toObject(); auto defs = doc.value(QStringLiteral("$defs")).toObject(); auto any = defs.value(QStringLiteral("anyFunction")).toObject(); auto list = any.value(QStringLiteral("oneOf")).toArray();
    QMap<QString, FunctionImplementation> implementations;
    for (auto it = base.api().functions().begin(); it != base.api().functions().end(); ++it) implementations.insert(it.key(), *base.implementation(it.key()));
    for (auto it = extra.begin(); it != extra.end(); ++it) {
        functions.insert(it.key(), QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}, {QStringLiteral("returnType"), QStringLiteral("any")}, {QStringLiteral("allowedCallers"), callers.value(it.key(), QStringLiteral("rendererOnly"))}, {QStringLiteral("properties"), QJsonObject{{QStringLiteral("@call"), QJsonObject{{QStringLiteral("const"), it.key()}}}, {QStringLiteral("args"), argSchemas.value(it.key(), QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}})}}}, {QStringLiteral("required"), QJsonArray{QStringLiteral("@call"), QStringLiteral("args")}}});
        list.append(QJsonObject{{QStringLiteral("$ref"), QStringLiteral("#/functions/") + it.key()}}); implementations.insert(it.key(), it.value());
    }
    any.insert(QStringLiteral("oneOf"), list); defs.insert(QStringLiteral("anyFunction"), any); doc.insert(QStringLiteral("$defs"), defs); doc.insert(QStringLiteral("functions"), functions);
    return Catalog(CatalogApi::fromJson(doc), implementations);
}
#include "rpc_helpers.h"
class ProcessingTest : public QObject {
    Q_OBJECT
private slots:
    void catalogsAcrossThreads()
    {
        const auto shared = Catalog::basic(QStringLiteral("shared-thread-catalog"));
        std::barrier start(2);
        std::atomic<bool> success = true;
        std::array<QString, 2> failures;
        const auto work = [&](int worker) {
            start.arrive_and_wait();
            try {
                for (int round = 0; round < 32; ++round) {
                    const auto local = Catalog::basic(QStringLiteral("thread-catalog-%1").arg(round % 4));
                    const QJsonObject schema{{QStringLiteral("type"), QStringLiteral("string")},
                        {QStringLiteral("minLength"), round % 16}};
                    if (shared.api().matches(schema, QStringLiteral("value")) != (round % 16 <= 5)
                        || shared.api().matches(schema, 123))
                        throw std::runtime_error("Shared catalog cache produced a wrong verdict");
                    validateCommonType(u"DataBinding", QJsonObject{{QStringLiteral("@path"), QStringLiteral("/name")}});
                    MessageProcessor processor({local});
                    const auto name = QStringLiteral("thread-%1").arg(worker);
                    processor.processMessages(envelope(QStringLiteral("createSurface"),
                        {{QStringLiteral("surfaceId"), QStringLiteral("s")},
                         {QStringLiteral("catalogId"), local.api().id()},
                         {QStringLiteral("dataModel"), QJsonObject{{QStringLiteral("name"), name}}},
                         {QStringLiteral("components"), QJsonArray{text(QStringLiteral("root"),
                             QJsonObject{{QStringLiteral("@path"), QStringLiteral("/name")}})}}}));
                    auto *surface = processor.model().surface(u"s");
                    if (!surface)
                        throw std::runtime_error("Thread-local processor did not create a surface");
                    {
                        NodeResolver resolver(*surface);
                        if (!resolver.rootNode()) throw std::runtime_error("Thread-local processor did not mount");
                        DataContext context(surface->dataModel(), {}, *surface);
                        const auto result = context.resolveDynamicValue(call(QStringLiteral("formatString"),
                            {{QStringLiteral("value"), QStringLiteral("${/name}")}}));
                        if (result.failure || result.value != name)
                            throw std::runtime_error("Thread-local function evaluation failed");
                    }
                    processor.dispose();
                    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
                }
            } catch (const std::exception &error) {
                failures[size_t(worker)] = QString::fromUtf8(error.what());
                success.store(false);
            } catch (...) {
                failures[size_t(worker)] = QStringLiteral("Unknown worker failure");
                success.store(false);
            }
        };
        std::thread first(work, 0), second(work, 1);
        first.join();
        second.join();
        QVERIFY2(success.load(), qPrintable(failures[0] + QLatin1Char(' ') + failures[1]));
    }
    void contributedValueSealsFinalText()
    {
        const auto catalog = extended({{QStringLiteral("yes"), [](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult {
            return QJsonValue(true);
        }}});
        MessageProcessor processor({catalog});
        processor.processMessages(create());
        auto *surface = processor.model().surface(u"s");
        surface->dataModel().set(JsonPointer::parse(u"/array"), QJsonArray{QStringLiteral("retained"), 7});
        DataContext context(surface->dataModel(), {}, *surface);
        auto result = context.resolveDynamicValue(QJsonObject{
            {QStringLiteral("array"), QJsonObject{{QStringLiteral("@path"), QStringLiteral("/array")}}},
            {QStringLiteral("call"), call(QStringLiteral("yes"))}});
        QVERIFY(!result.failure);
        // A call contributed, so seal counts the complete final value, not
        // only strings produced at the call's return boundary.
        QCOMPARE(surface->diagnostics().evaluatedTextBytes, 2 * (5 + 4 + 8));
        result = {};
        QCOMPARE(surface->diagnostics().evaluatedTextBytes, 0);
    }
    void namedRuntimeLimits()
    {
        QCOMPARE(limits::MountedNodes, 20000);
        QCOMPARE(limits::Listeners, 100000);
        QCOMPARE(limits::DrainWaves, 100);
        QCOMPARE(limits::ExpressionDepth, 100);
        const ProcessorOptions options;
        QCOMPARE(options.limits.maxDataModelBytes, limits::SurfaceDataBytes);
        QCOMPARE(options.limits.maxEvaluatedTextBytes, limits::SurfaceTextBytes);
    }
    void deepSparseWritesBounded()
    {
        MessageProcessor processor({Catalog::basic(QStringLiteral("basic"))});
        processor.processMessages(create());
        auto &model = processor.model().surface(u"s")->dataModel();
        bool refused = false;
        QElapsedTimer timer;
        timer.start();
        for (int write = 0; write < 40; ++write) {
            QString path = QStringLiteral("/b%1").arg(write);
            for (int depth = 1; depth < 199; ++depth) path += QStringLiteral("/p");
            path += QStringLiteral("/9999");
            const auto before = model.jsonSnapshot();
            const auto beforeBytes = model.diagnostics().accountedBytes;
            try {
                processor.processMessages(envelope(QStringLiteral("updateDataModel"),
                    {{QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("path"), path},
                     {QStringLiteral("value"), 1}}));
            } catch (const A2uiDataError &error) {
                QCOMPARE(error.info().surfaceId.value(), QStringLiteral("s"));
                QCOMPARE(model.jsonSnapshot(), before);
                QCOMPARE(model.diagnostics().accountedBytes, beforeBytes);
                refused = true;
                break;
            }
            QCOMPARE(model.diagnostics().sparseHoleCount, qsizetype((write + 1) * 9999));
            QVERIFY(model.diagnostics().sparseBookkeepingBytes < (write + 1) * 400000);
            QVERIFY(model.diagnostics().accountedBytes <= 16 * 1024 * 1024);
        }
        // With bookkeeping included, forty of these arrays cannot fit in the
        // default cap. Omitting metadata from the charge must fail this test.
        QVERIFY(refused);
        qInfo() << "deep sparse writes elapsed ms:" << timer.elapsed()
                << "accounted bytes:" << model.diagnostics().accountedBytes
                << "bookkeeping bytes:" << model.diagnostics().sparseBookkeepingBytes;
    }
    void deferredSurfaceReleasesStorage()
    {
        MessageProcessor processor({Catalog::basic(QStringLiteral("basic"))});
        QList<QPointer<SurfaceModel>> tombstones;
        for (int i = 0; i < 100; ++i) {
            auto message = create({text(QStringLiteral("root"), call(QStringLiteral("formatString"),
                {{QStringLiteral("value"), QStringLiteral("${/payload}")}}))});
            auto body = message.value(QStringLiteral("createSurface")).toObject();
            body.insert(QStringLiteral("dataModel"), QJsonObject{{QStringLiteral("payload"), QString(500000, QLatin1Char('x'))}});
            message.insert(QStringLiteral("createSurface"), body);
            processor.processMessages(message);
            auto *surface = processor.model().surface(u"s");
            surface->setMetadata(QJsonObject{{QStringLiteral("extensions"), QJsonObject{{QStringLiteral("payload"), QString(1000, QLatin1Char('m'))}}}}.toVariantMap());
            NodeResolver resolver(*surface);
            QPointer<ComponentNode> node = resolver.rootNode();
            QVERIFY(surface->diagnostics().evaluatedTextBytes > 0);
            DataContext context(surface->dataModel(), {}, *surface);
            auto oneShot = context.resolveDynamicValue(call(QStringLiteral("formatString"),
                {{QStringLiteral("value"), QStringLiteral("${/payload}")}}));
            QVERIFY(!oneShot.failure);
            tombstones.append(surface);
            processor.model().deleteSurface(u"s");
            QVERIFY(surface->isDisposed());
            QCOMPARE(surface->dataModel().diagnostics().accountedBytes, 0);
            QVERIFY(surface->dataModel().jsonSnapshot().isUndefined());
            QVERIFY(surface->componentsModel().snapshot().isEmpty());
            QVERIFY(!surface->metadata().isValid());
            QCOMPARE(surface->diagnostics().evaluatedTextBytes, 0);
            QVERIFY(node && node->disposed());
            QVERIFY(node->props().isEmpty());
            QVERIFY_THROWS_EXCEPTION(A2uiStateError, surface->dataModel().set(JsonPointer::parse(u"/revive"), 1));
            QCOMPARE(surface->subscriptionStats().total(), 0);
        }
        // No event processing above: physical QObject tombstones may survive,
        // but they must not own any retired model or evaluated payload storage.
        QCOMPARE(tombstones.size(), 100);
        for (const auto &surface : tombstones) {
            QVERIFY(surface);
            QCOMPARE(surface->dataModel().diagnostics().accountedBytes, 0);
        }
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        for (const auto &surface : tombstones) QVERIFY(!surface);
    }
    void processorDestroyedByRemovalSignals_data()
    {
        QTest::addColumn<int>("channel");
        QTest::newRow("surfaceAboutToBeRemoved") << 0;
        QTest::newRow("aboutToDispose") << 1;
        QTest::newRow("surfaceRemoved") << 2;
    }
    void processorDestroyedByRemovalSignals()
    {
        QFETCH(int, channel);
        auto processor = std::make_unique<MessageProcessor>(QList<Catalog>{Catalog::basic(QStringLiteral("basic"))});
        processor->processMessages(create());
        auto *group = &processor->model();
        QPointer<SurfaceModel> surface = group->surface(u"s");
        QPointer<SurfaceGroupModel> groupGuard = group;
        int about = 0, disposed = 0, removed = 0, finished = 0;
        QObject context;
        connect(surface, &SurfaceModel::disposed, &context, [&] { ++finished; });
        connect(group, &SurfaceGroupModel::surfaceAboutToBeRemoved, &context, [&](const QString &) {
            ++about;
            if (channel == 0) processor.reset();
        });
        connect(surface, &SurfaceModel::aboutToDispose, &context, [&] {
            ++disposed;
            if (channel == 1) processor.reset();
        });
        connect(group, &SurfaceGroupModel::surfaceRemoved, &context, [&](const QString &) {
            ++removed;
            if (channel == 2) processor.reset();
        });
        processor->processMessages(QJsonArray{
            envelope(QStringLiteral("deleteSurface"), {{QStringLiteral("surfaceId"), QStringLiteral("s")}}),
            create()
        });
        QVERIFY(!processor);
        QVERIFY(!groupGuard);
        QCOMPARE(about, 1);
        QCOMPARE(disposed, 1);
        QCOMPARE(removed, channel == 2 ? 1 : 0);
        QCOMPARE(finished, 1);
        QVERIFY(surface && surface->isDisposed());
        QCOMPARE(surface->dataModel().diagnostics().accountedBytes, 0);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(!surface);
    }
    void deletionFromCallbackChannels_data()
    {
        QTest::addColumn<int>("channel");
        QTest::newRow("action") << 0;
        QTest::newRow("error") << 1;
        QTest::newRow("data") << 2;
        QTest::newRow("propsChanged") << 3;
    }
    void deletionFromCallbackChannels()
    {
        QFETCH(int, channel);
        MessageProcessor processor({Catalog::basic(QStringLiteral("basic"))});
        processor.processMessages(create({text(QStringLiteral("root"), QJsonObject{{QStringLiteral("@path"), QStringLiteral("/v")}})}));
        auto *surface = processor.model().surface(u"s");
        NodeResolver resolver(*surface);
        QPointer<ComponentNode> root = resolver.rootNode();
        int about = 0, removed = 0, disposed = 0;
        QObject context;
        connect(&processor.model(), &SurfaceGroupModel::surfaceAboutToBeRemoved, &context, [&](const QString &) { ++about; });
        connect(&processor.model(), &SurfaceGroupModel::surfaceRemoved, &context, [&](const QString &) { ++removed; });
        connect(surface, &SurfaceModel::disposed, &context, [&] { ++disposed; });
        const auto erase = [&] { processor.model().deleteSurface(u"s"); };
        Subscription action, error;
        StateSubscription<QJsonValue> data;
        if (channel == 0) action = surface->actions().subscribe([&](const QJsonObject &) { erase(); });
        if (channel == 1) error = surface->errors().subscribe([&](const A2uiErrorInfo &) { erase(); });
        if (channel == 2) data = surface->dataModel().subscribe(JsonPointer::parse(u"/v"), [&](QJsonValue value) { if (!value.isUndefined()) erase(); });
        if (channel == 3) connect(root, &ComponentNode::propsChanged, &context, erase);
        if (channel == 0) surface->dispatchAction({{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("erase")}}}}, QStringLiteral("root"));
        else if (channel == 1) surface->report({QStringLiteral("ExpressionError"), QStringLiteral("EXPRESSION_ERROR"), QStringLiteral("trigger"), {}, {}, {}, {}});
        else surface->dataModel().set(JsonPointer::parse(u"/v"), QStringLiteral("trigger"));
        QVERIFY(!processor.model().surface(u"s"));
        QCOMPARE(about, 1);
        QCOMPARE(removed, 1);
        QCOMPARE(disposed, 1);
        QVERIFY(root && root->disposed());
        QCOMPARE(resolver.diagnostics().mountedNodeCount, 0);
        QCOMPARE(surface->dataModel().diagnostics().accountedBytes, 0);
    }
    void twoWayDataCap()
    {
        ProcessorOptions options;
        options.limits.maxDataModelBytes = 160;
        MessageProcessor processor({Catalog::basic(QStringLiteral("basic"))}, options);
        processor.processMessages(create({text(QStringLiteral("root"), QJsonObject{{QStringLiteral("@path"), QStringLiteral("/v")}})}));
        auto *surface = processor.model().surface(u"s");
        NodeResolver resolver(*surface);
        auto binding = resolver.rootNode()->props().value(QStringLiteral("text")).value<WritableBinding>();
        binding.set(QString(20, QLatin1Char('x')));
        QCOMPARE(surface->dataModel().diagnostics().accountedBytes, 106);
        const auto before = surface->dataModel().jsonSnapshot();
        QVERIFY_THROWS_EXCEPTION(A2uiDataError, binding.set(QString(100, QLatin1Char('x'))));
        QCOMPARE(surface->dataModel().jsonSnapshot(), before);
        QCOMPARE(surface->dataModel().diagnostics().accountedBytes, 106);
        binding.set(QStringLiteral("fits"));
        QCOMPARE(surface->dataModel().get(JsonPointer::parse(u"/v")), QJsonValue(QStringLiteral("fits")));
    }
    void functionStringsAreCharged()
    {
        const auto catalog = extended({{QStringLiteral("echo"), [](const QJsonObject &args, FunctionInvocationContext &) -> FunctionResult {
            return args.value(QStringLiteral("input"));
        }}});
        ProcessorOptions options;
        options.limits.maxEvaluatedTextBytes = 20000;
        MessageProcessor processor({catalog}, options);
        processor.processMessages(create());
        auto *surface = processor.model().surface(u"s");
        surface->dataModel().set(JsonPointer::parse(u"/shared"), QString(10000, QLatin1Char('x')));
        DataContext context(surface->dataModel(), {}, *surface);
        const auto expression = call(QStringLiteral("echo"),
            {{QStringLiteral("input"), QJsonObject{{QStringLiteral("@path"), QStringLiteral("/shared")}}}});
        auto first = context.subscribeDynamicValue(expression, {}, [](const Evaluation &) {});
        QVERIFY(!first.value().failure);
        QCOMPARE(first.value().value.toString().size(), 10000);
        QCOMPARE(surface->diagnostics().evaluatedTextBytes, 20000);
        auto second = context.subscribeDynamicValue(expression, {}, [](const Evaluation &) {});
        QVERIFY(second.value().failure);
        QVERIFY(second.value().value.isNull());
        QCOMPARE(surface->diagnostics().evaluatedTextBytes, 20000);
        first.handle.reset();
        QCOMPARE(surface->diagnostics().evaluatedTextBytes, 0);
    }
    void intermediateFunctionTextBudget()
    {
        int produced = 0, consumed = 0;
        const auto catalog = extended({
            {QStringLiteral("produce"), [&](const QJsonObject &, FunctionInvocationContext &context) -> FunctionResult {
                ++produced;
                return context.read(u"/source");
            }},
            {QStringLiteral("consume"), [&](const QJsonObject &args, FunctionInvocationContext &) -> FunctionResult {
                ++consumed;
                return QJsonValue(args.size() == 2);
            }}
        });
        ProcessorOptions options;
        options.limits.maxEvaluatedTextBytes = 300;
        MessageProcessor processor({catalog}, options);
        processor.processMessages(create());
        auto *surface = processor.model().surface(u"s");
        surface->dataModel().set(JsonPointer::parse(u"/source"), QString(100, QLatin1Char('x')));
        DataContext context(surface->dataModel(), {}, *surface);
        int errors = 0;
        auto error = surface->errors().subscribe([&](const A2uiErrorInfo &info) {
            QCOMPARE(info.code, QStringLiteral("EXPRESSION_ERROR"));
            ++errors;
        });
        const auto expression = call(QStringLiteral("consume"), {
            {QStringLiteral("a"), call(QStringLiteral("produce"))},
            {QStringLiteral("b"), call(QStringLiteral("produce"))}
        });
        const auto refused = context.resolveDynamicValue(expression);
        QVERIFY(refused.failure);
        QVERIFY(refused.value.isNull());
        QCOMPARE(errors, 1);
        QCOMPARE(produced, 2);
        QCOMPARE(consumed, 0);
        QCOMPARE(surface->diagnostics().evaluatedTextBytes, 0);
        QCOMPARE(surface->diagnostics().peakEvaluatedTextBytes, 200);

        // Each result fits alone; their combined temporary charge must fit too,
        // even though consume discards both and retains only a boolean.
        surface->dataModel().set(JsonPointer::parse(u"/source"), QString(50, QLatin1Char('x')));
        const auto recovered = context.resolveDynamicValue(expression);
        QVERIFY(!recovered.failure);
        QCOMPARE(recovered.value, QJsonValue(true));
        QCOMPARE(produced, 4);
        QCOMPARE(consumed, 1);
        QCOMPARE(errors, 1);
        QCOMPARE(surface->diagnostics().evaluatedTextBytes, 0);
    }
    void textLimitUsesTypedReason()
    {
        const auto catalog = extended({{QStringLiteral("sameMessage"), [](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult {
            throw A2uiExpressionError(QStringLiteral("Surface evaluated text byte limit exceeded"));
        }}});
        MessageProcessor processor({catalog});
        processor.processMessages(create());
        auto *surface = processor.model().surface(u"s");
        DataContext context(surface->dataModel(), {}, *surface);
        int errors = 0;
        auto error = surface->errors().subscribe([&](const A2uiErrorInfo &) { ++errors; });
        const auto first = context.resolveDynamicValue(call(QStringLiteral("sameMessage")));
        const auto second = context.resolveDynamicValue(call(QStringLiteral("sameMessage")));
        QVERIFY(first.failure);
        QVERIFY(second.failure);
        // Identical prose from an ordinary expression failure is not a budget
        // failure, so the budget's pass deduplication must not swallow it.
        QCOMPARE(errors, 2);
    }
    void crossSurfaceRemovalCallbacks()
    {
        MessageProcessor processor({Catalog::basic(QStringLiteral("basic"))});
        const auto createNamed = [&](QString id) {
            auto message = create();
            auto body = message.value(QStringLiteral("createSurface")).toObject();
            body.insert(QStringLiteral("surfaceId"), id);
            message.insert(QStringLiteral("createSurface"), body);
            processor.processMessages(message);
        };
        createNamed(QStringLiteral("s"));
        createNamed(QStringLiteral("other"));
        QMap<QString, int> about, removed, disposed;
        QObject context;
        for (const auto &id : processor.model().surfaceIds())
            connect(processor.model().surface(id), &SurfaceModel::disposed, &context, [&, id] { ++disposed[id]; });
        connect(&processor.model(), &SurfaceGroupModel::surfaceAboutToBeRemoved, &context, [&](const QString &id) {
            ++about[id];
            if (id == QLatin1String("s")) {
                processor.model().deleteSurface(u"s");
                processor.model().deleteSurface(u"other");
                createNamed(QStringLiteral("added"));
            }
        });
        connect(&processor.model(), &SurfaceGroupModel::surfaceRemoved, &context, [&](const QString &id) { ++removed[id]; });
        processor.model().deleteSurface(u"s");
        QCOMPARE(processor.model().surfaceIds(), QStringList{QStringLiteral("added")});
        for (const auto &id : {QStringLiteral("s"), QStringLiteral("other")}) {
            QCOMPARE(about.value(id), 1);
            QCOMPARE(removed.value(id), 1);
            QCOMPARE(disposed.value(id), 1);
        }
        // Revoke callbacks that borrow these counters before processor teardown.
        disconnect(&processor.model(), nullptr, &context, nullptr);
    }
    void recreateRemovingSurface_data()
    {
        QTest::addColumn<bool>("duringGroupSignal");
        QTest::newRow("surfaceAboutToBeRemoved") << true;
        QTest::newRow("aboutToDispose") << false;
    }
    void recreateRemovingSurface()
    {
        QFETCH(bool, duringGroupSignal);
        MessageProcessor processor({Catalog::basic(QStringLiteral("basic"))});
        processor.processMessages(create());
        auto *original = processor.model().surface(u"s");
        QVERIFY(original);
        int attempts = 0, removals = 0, disposals = 0;
        QObject context;
        const auto recreate = [&] {
            ++attempts;
            QVERIFY(!processor.model().surface(u"s"));
            QVERIFY_THROWS_EXCEPTION(A2uiIntegrityError, processor.processMessages(create()));
            QVERIFY(!processor.model().surface(u"s"));
        };
        if (duringGroupSignal) {
            connect(&processor.model(), &SurfaceGroupModel::surfaceAboutToBeRemoved, &context,
                [&](const QString &id) {
                    QCOMPARE(id, QStringLiteral("s"));
                    recreate();
                });
        } else {
            connect(original, &SurfaceModel::aboutToDispose, &context, recreate);
        }
        connect(&processor.model(), &SurfaceGroupModel::surfaceRemoved, &context,
            [&](const QString &) { ++removals; });
        connect(original, &SurfaceModel::disposed, &context, [&] { ++disposals; });
        processor.processMessages(envelope(QStringLiteral("deleteSurface"),
            {{QStringLiteral("surfaceId"), QStringLiteral("s")}}));
        QCOMPARE(attempts, 1);
        QCOMPARE(removals, 1);
        QCOMPARE(disposals, 1);
        QVERIFY(original->isDisposed());
        QVERIFY(!processor.model().surface(u"s"));
        processor.processMessages(create());
        auto *replacement = processor.model().surface(u"s");
        QVERIFY(replacement);
        QVERIFY(replacement != original);
        QVERIFY(!replacement->isDisposed());
    }
    void inspectionPathStorage() {
        MessageProcessor processor({Catalog::basic(QStringLiteral("basic"))});
        const QString key(60000, QLatin1Char('k'));
        QJsonArray children;
        for (int i = 0; i < 20000; ++i) children.append(0);
        auto message = create();
        auto body = message.value(QStringLiteral("createSurface")).toObject();
        body.insert(QStringLiteral("dataModel"), QJsonObject{{key, children}});
        message.insert(QStringLiteral("createSurface"), body);
        processor.processMessages(message);
        // This measures the actual path buffer's capacity, not process RSS.
        QVERIFY(processor.diagnostics().inspectionPathBytes < 512 * 1024);
        QCOMPARE(processor.model().surface(u"s")->dataModel().diagnostics().accountedBytes,
                 qsizetype(64 + 2 * key.size() + 32 * children.size()));
        // Stored data is opaque: an @path-shaped member is not a binding.
        processor.processMessages(envelope(QStringLiteral("updateDataModel"), {
            {QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("path"), QStringLiteral("/stored")},
            {QStringLiteral("value"), QJsonObject{{QStringLiteral("@path"), QStringLiteral("/~bad")}}}}));
        const QJsonObject nested{{QStringLiteral("a/b~c"), QJsonArray{QJsonObject{{QStringLiteral("@path"), QStringLiteral("/~bad")}}}}};
        try {
            processor.processMessages(update(QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("root")},
                {QStringLiteral("component"), QStringLiteral("Text")}, {QStringLiteral("text"), nested}}}));
            QFAIL("Malformed pointer accepted");
        } catch (const A2uiValidationError &error) {
            QCOMPARE(error.info().path.value(), QStringLiteral("/components/0/text/a~1b~0c/0/@path"));
        }
    }
    void configurableRetainedLimits() {
        ProcessorOptions options;
        options.limits.maxSurfaces = 1;
        options.limits.maxDataModelBytes = 160;
        MessageProcessor processor({Catalog::basic(QStringLiteral("basic"))}, options);
        processor.processMessages(create());
        QJsonObject outbound;
        processor.setOutboundListener([&](QJsonObject message) { outbound = message; validateOutbound(message); });
        auto *surface = processor.model().surface(u"s");
        surface->dataModel().set(JsonPointer::parse(u"/a"), QString(20, QLatin1Char('a')));
        QCOMPARE(surface->dataModel().diagnostics().accountedBytes, 106);
        const auto before = snapshot(*surface);
        QVERIFY_THROWS_EXCEPTION(A2uiDataError, processor.processMessages(envelope(QStringLiteral("updateDataModel"),
            {{QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("path"), QStringLiteral("/b")}, {QStringLiteral("value"), QString(20, QLatin1Char('b'))}})));
        QCOMPARE(snapshot(*surface), before);
        QCOMPARE(outbound.value(QStringLiteral("error")).toObject().value(QStringLiteral("surfaceId")), QJsonValue(QStringLiteral("s")));
        surface->dataModel().remove(JsonPointer::parse(u"/a"));
        QCOMPARE(surface->dataModel().diagnostics().accountedBytes, 32);
    }
    void incrementalDataAccounting() {
        DataModel model;
        QJsonArray rows;
        for (int i = 0; i < 10000; ++i) rows.append(QJsonObject{{QStringLiteral("leaf"), i}});
        model.set(JsonPointer::parse(u"/rows"), rows);
        const auto before = model.diagnostics().accountedBytes;
        model.set(JsonPointer::parse(u"/rows/5000/leaf"), 42);
        QCOMPARE(model.diagnostics().accountedBytes, before);
        QCOMPARE(model.diagnostics().lastAccountingVisits, 2);
        model.set(JsonPointer::parse(u"/rows/5000/leaf"), QStringLiteral("hello"));
        QCOMPARE(model.diagnostics().accountedBytes, before + 10);
        model.remove(JsonPointer::parse(u"/rows/5000/leaf"));
        QCOMPARE(model.diagnostics().accountedBytes, before - 40);
    }
    void evaluationLedgerCompacts() {
        MessageProcessor processor({Catalog::basic(QStringLiteral("basic"))});
        processor.processMessages(create());
        auto *surface = processor.model().surface(u"s");
        DataContext context(surface->dataModel(), {}, *surface);
        for (int i = 0; i < 2000; ++i) {
            auto binding = context.subscribeDynamicValue(QStringLiteral("hello"), {}, [](const Evaluation &) {});
        }
        QVERIFY(detail::SurfaceAccess::lifetime(*surface).lock()->evaluations.size() <= 256);
        QCOMPARE(surface->subscriptionStats().nodeProps, 0);
    }
    void liveSurfaceLimit() {
        MessageProcessor processor({Catalog::basic(QStringLiteral("basic"))});
        for (int i = 0; i < 32; ++i) {
            auto message = create();
            auto body = message.value(QStringLiteral("createSurface")).toObject();
            body.insert(QStringLiteral("surfaceId"), QString::number(i));
            message.insert(QStringLiteral("createSurface"), body);
            processor.processMessages(message);
        }
        QVERIFY_THROWS_EXCEPTION(A2uiValidationError, processor.processMessages(create()));
        QCOMPARE(processor.model().surfaceIds().size(), 32);
    }
    void retainedDataLimit() {
        MessageProcessor processor({Catalog::basic(QStringLiteral("basic"))});
        processor.processMessages(create());
        auto &model = processor.model().surface(u"s")->dataModel();
        for (int i = 0; i < 8; ++i)
            model.set(JsonPointer{}.child(QString::number(i)), QString(1000000, QLatin1Char('x')));
        const auto before = model.jsonSnapshot();
        QVERIFY_THROWS_EXCEPTION(A2uiDataError, model.set(JsonPointer::parse(u"/overflow"), QString(1000000, QLatin1Char('x'))));
        QCOMPARE(model.jsonSnapshot(), before);
    }
    void disposeStopsBatch() {
        MessageProcessor processor({Catalog::basic(QStringLiteral("basic"))});
        connect(&processor.model(), &SurfaceGroupModel::surfaceAdded, &processor.model(), [&](SurfaceModel *) { processor.dispose(); });
        auto second = create();
        auto body = second.value(QStringLiteral("createSurface")).toObject();
        body.insert(QStringLiteral("surfaceId"), QStringLiteral("second"));
        second.insert(QStringLiteral("createSurface"), body);
        processor.processMessages(QJsonArray{create(), second});
        QVERIFY(processor.model().surfaceIds().isEmpty());
    }
    void reentrantDelete() {
        MessageProcessor processor({Catalog::basic(QStringLiteral("basic"))});
        processor.processMessages(create());
        int about = 0, disposed = 0, removed = 0;
        auto &group = processor.model();
        connect(&group, &SurfaceGroupModel::surfaceAboutToBeRemoved, &group, [&](const QString &id) {
            ++about;
            if (about == 1) group.deleteSurface(id);
        });
        connect(group.surface(u"s"), &SurfaceModel::aboutToDispose, &group, [&] { ++disposed; group.deleteSurface(u"s"); });
        connect(&group, &SurfaceGroupModel::surfaceRemoved, &group, [&](const QString &) { ++removed; });
        group.deleteSurface(u"s");
        QCOMPARE(about, 1);
        QCOMPARE(disposed, 1);
        QCOMPARE(removed, 1);
    }
    void permissiveThemeParsing() {
        const auto basic = Catalog::basic(QStringLiteral("basic"));
        auto themed = create({text(QStringLiteral("root"), QStringLiteral("unchanged"))});
        auto body = themed.value(QStringLiteral("createSurface")).toObject();
        body.insert(QStringLiteral("theme"), QJsonObject{{QStringLiteral("primaryColor"), QStringLiteral("#FF00AA")}});
        themed.insert(QStringLiteral("createSurface"), body);
        QVERIFY_THROWS_EXCEPTION(A2uiValidationError, parseAll(themed));
        for (const auto &config : QList<std::optional<ValidationConfig>>{
                 std::nullopt, ValidationConfig{true, true, true, true, {}}}) {
            ProcessorOptions options; options.validationConfig = config;
            MessageProcessor permissive({basic}, options), plain({basic}, options);
            int errors = 0; permissive.setOutboundListener([&](QJsonObject) { ++errors; });
            permissive.processBytes(QJsonDocument(themed).toJson());
            plain.processMessages(create({text(QStringLiteral("root"), QStringLiteral("unchanged"))}));
            QCOMPARE(snapshot(*permissive.model().surface(u"s")), snapshot(*plain.model().surface(u"s")));
            QCOMPARE(errors, 0);
            // A per-call strict override also controls the parsing boundary.
            MessageProcessor overridden({basic}, options);
            QVERIFY_THROWS_EXCEPTION(A2uiValidationError, overridden.processMessages(themed, {ValidationConfig{}}));
            QVERIFY(!overridden.model().surface(u"s"));
        }
        // Unknown-element tolerance alone must not enable permissive parsing.
        for (const auto &config : {ValidationConfig{}, ValidationConfig{false, false, false, true, {}}}) {
            ProcessorOptions options; options.validationConfig = config;
            MessageProcessor strict({basic}, options); QJsonArray outbound;
            strict.setOutboundListener([&](QJsonObject e) { validateOutbound(e); outbound.append(e); });
            QVERIFY_THROWS_EXCEPTION(A2uiValidationError, strict.processMessages(themed));
            QVERIFY(!strict.model().surface(u"s")); QCOMPARE(outbound.size(), 1);
            QCOMPARE(outbound.first().toObject().value(QStringLiteral("error")).toObject().value(QStringLiteral("code")), QJsonValue(QStringLiteral("VALIDATION_FAILED")));
        }
    }
    void noConfigSkipsGraphValidation() {
        auto document = Catalog::basic(QStringLiteral("basic")).api().document();
        auto components = document.value(QStringLiteral("components")).toObject();
        auto definition = components.value(QStringLiteral("Text")).toObject();
        definition.insert(QStringLiteral("allowedParents"), QJsonArray{QStringLiteral("Row")});
        components.insert(QStringLiteral("Text"), definition); document.insert(QStringLiteral("components"), components);
        const Catalog catalog(CatalogApi::fromJson(document));
        const QJsonArray graphs[] = {
            {text(QStringLiteral("root"), QStringLiteral("disallowed parent"))},
            {text(QStringLiteral("noRoot"), QStringLiteral("missing root"))},
            {text(QStringLiteral("root"), QStringLiteral("root")), text(QStringLiteral("orphan"), QStringLiteral("orphan"))},
            {QJsonObject{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Card")}, {QStringLiteral("child"), QStringLiteral("absent")}}},
            {text(QStringLiteral("root"), 42)}
        };
        for (const auto &graph : graphs) {
            ProcessorOptions options; options.validationConfig.reset();
            MessageProcessor permissive({catalog}, options), strict({catalog});
            permissive.processMessages(create(graph));
            QCOMPARE(permissive.model().surface(u"s")->componentsModel().snapshot().size(), graph.size());
            QVERIFY_THROWS_EXCEPTION(A2uiValidationError, strict.processMessages(create(graph)));
            QVERIFY(!strict.model().surface(u"s"));
        }
        // Without a config, known function argument schemas are skipped too.
        ProcessorOptions options; options.validationConfig.reset();
        MessageProcessor permissive({catalog}, options);
        permissive.processMessages(create({text(QStringLiteral("root"), call(QStringLiteral("not"), {{QStringLiteral("value"), QJsonArray{1}}}))}));
    }
    void permissiveCatalogWalkAndSafety() {
        ProcessorOptions options; options.validationConfig.reset();
        const auto basic = Catalog::basic(QStringLiteral("basic"));
        MessageProcessor processor({basic}, options);
        processor.processMessages(create({text(QStringLiteral("root"), QStringLiteral("stable"))}));
        auto *surface = processor.model().surface(u"s"); const auto before = snapshot(*surface);
        QJsonArray outbound;
        processor.setOutboundListener([&](QJsonObject e) { validateOutbound(e); outbound.append(e); });
        auto bad = text(QStringLiteral("root"), QStringLiteral("wrong catalog"));
        bad.insert(QStringLiteral("@catalogId"), QStringLiteral("missing"));
        QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, processor.processMessages(update({bad})));
        auto inner = call(QStringLiteral("not")); inner.insert(QStringLiteral("catalogId"), QStringLiteral("missing"));
        auto nested = text(QStringLiteral("root"), QStringLiteral("stable"));
        nested.insert(QStringLiteral("extra"), QJsonArray{QJsonObject{{QStringLiteral("inside"), QJsonArray{call(QStringLiteral("not"), {{QStringLiteral("value"), inner}})}}}});
        QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, processor.processMessages(update({nested})));
        auto noDefault = create(); auto body = noDefault.value(QStringLiteral("createSurface")).toObject(); body.remove(QStringLiteral("catalogId"));
        noDefault.insert(QStringLiteral("createSurface"), body);
        MessageProcessor unqualified({basic}, options); unqualified.processMessages(noDefault);
        auto qualified = text(QStringLiteral("root"), call(QStringLiteral("not"), {{QStringLiteral("value"), true}}));
        qualified.insert(QStringLiteral("@catalogId"), QStringLiteral("basic"));
        QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, unqualified.processMessages(update({qualified})));
        QJsonValue deep(1); for (int i = 0; i < 51; ++i) deep = QJsonObject{{QStringLiteral("child"), deep}};
        QVERIFY_THROWS_EXCEPTION(A2uiRecursionError, processor.processMessages(update({text(QStringLiteral("root"), deep)})));
        QVERIFY_THROWS_EXCEPTION(A2uiDataError, processor.processMessages(update({text(QStringLiteral("root"), QJsonObject{{QStringLiteral("__proto__"), 1}})})));
        QCOMPARE(snapshot(*surface), before); QCOMPARE(outbound.size(), 4);
        // These bounds are checked before dropping an unsupported theme.
        for (int limit = 0; limit < 3; ++limit) {
            auto limited = options;
            if (limit == 0) limited.limits.maxBytes = 64;
            if (limit == 1) limited.limits.maxNodes = 8;
            if (limit == 2) limited.limits.maxComponents = 1;
            MessageProcessor bounded({basic}, limited);
            QVERIFY_THROWS_EXCEPTION(A2uiValidationError, bounded.processMessages(create({text(QStringLiteral("root"), QStringLiteral("x")), text(QStringLiteral("other"), QStringLiteral("x"))})));
            QVERIFY(!bounded.model().surface(u"s"));
        }
        auto unsafeTheme = create(); auto themed = unsafeTheme.value(QStringLiteral("createSurface")).toObject();
        themed.insert(QStringLiteral("theme"), deep); unsafeTheme.insert(QStringLiteral("createSurface"), themed);
        MessageProcessor fresh({basic}, options);
        QVERIFY_THROWS_EXCEPTION(A2uiRecursionError, fresh.processMessages(unsafeTheme));
        QVERIFY(!fresh.model().surface(u"s"));
    }
    void cycleProcessingAndResolution_data() {
        QTest::addColumn<int>("cycleLength"); QTest::addColumn<int>("componentCount"); QTest::addColumn<bool>("templated");
        QTest::newRow("self") << 1 << 1 << false;
        QTest::newRow("two-cycle") << 2 << 2 << false;
        QTest::newRow("long-cycle") << 48 << 48 << false;
        QTest::newRow("template-cycle") << 2 << 2 << true;
        QTest::newRow("cyclic-10000-components") << 2 << 10000 << false;
    }
    void cycleProcessingAndResolution() {
        QFETCH(int, cycleLength); QFETCH(int, componentCount); QFETCH(bool, templated);
        auto id = [](int i) { return i == 0 ? QStringLiteral("root") : QStringLiteral("n%1").arg(i); };
        QJsonArray graph;
        for (int i = 0; i < cycleLength; ++i) {
            graph.append(QJsonObject{{QStringLiteral("id"), id(i)}, {QStringLiteral("component"), QStringLiteral("Card")},
                {QStringLiteral("child"), id((i + 1) % cycleLength)}});
        }
        if (templated) {
            graph[0] = QJsonObject{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Column")},
                {QStringLiteral("children"), QJsonObject{{QStringLiteral("componentId"), id(1)}, {QStringLiteral("path"), QStringLiteral("/items")}}}};
            auto loop = graph[1].toObject(); loop.insert(QStringLiteral("child"), id(1)); graph[1] = loop;
        }
        for (int i = cycleLength; i < componentCount; ++i) graph.append(text(id(i), QStringLiteral("leaf")));
        if (componentCount > cycleLength) {
            QJsonArray children;
            for (int i = 1; i < componentCount; ++i) children.append(id(i));
            graph[0] = QJsonObject{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Column")}, {QStringLiteral("children"), children}};
        }
        const auto basic = Catalog::basic(QStringLiteral("basic"));
        // Both strict and explicitly relaxed configs still reject cycles,
        // including a template whose collection is currently empty.
        for (const auto &config : {ValidationConfig{}, ValidationConfig{true, true, true, true, {}}}) {
            ProcessorOptions options; options.validationConfig = config;
            MessageProcessor strict({basic}, options); strict.processMessages(create({text(QStringLiteral("root"), QStringLiteral("stable"))}));
            auto *s = strict.model().surface(u"s"); const auto before = snapshot(*s);
            int errors = 0; strict.setOutboundListener([&](QJsonObject e) { validateOutbound(e); ++errors; });
            QVERIFY_THROWS_EXCEPTION(A2uiRecursionError, strict.processMessages(update(graph)));
            QCOMPARE(snapshot(*s), before); QCOMPARE(errors, 1);
        }
        ProcessorOptions options; options.validationConfig.reset();
        MessageProcessor permissive({basic}, options); permissive.processMessages(create());
        auto *surface = permissive.model().surface(u"s");
        if (templated) surface->dataModel().set(JsonPointer::parse(u"/items"), QJsonArray{QJsonObject{}});
        QJsonArray errors, outbound;
        auto listener = surface->errors().subscribe([&](const A2uiErrorInfo &e) { errors.append(e.code); });
        permissive.setOutboundListener([&](QJsonObject e) { validateOutbound(e); outbound.append(e); });
        NodeResolver resolver(*surface);
        QElapsedTimer timer; timer.start();
        permissive.processMessages(update(graph));
        QCOMPARE(surface->componentsModel().snapshot().size(), componentCount);
        auto *node = resolver.rootNode(); QVERIFY(node);
        if (componentCount > cycleLength) {
            QCOMPARE(node->children()->rowCount(), componentCount - 1);
            QCOMPARE(node->children()->at(componentCount - 2)->state(), ComponentNode::Resolved);
        }
        int nodes = 1;
        while (node->state() == ComponentNode::Resolved) {
            const auto children = node->props().value(QStringLiteral("child")).value<ComponentNode *>();
            node = children ? children : node->children()->at(0); QVERIFY(node);
            QVERIFY(++nodes <= cycleLength + 2);
        }
        QCOMPARE(node->state(), ComponentNode::Cyclic);
        QCOMPARE(nodes, cycleLength + 1);
        QCOMPARE(node->dataPath(), templated ? QStringLiteral("/items/0") : QStringLiteral("/"));
        QCOMPARE(errors, QJsonArray{QStringLiteral("CYCLIC_REFERENCE")}); QCOMPARE(outbound.size(), 1);
        QVERIFY(surface->resolvedComponents().contains(QStringLiteral("root")));
        QCOMPARE(errors.size(), 1); QCOMPARE(outbound.size(), 1);
        QCOMPARE(outbound.first().toObject().value(QStringLiteral("error")).toObject().value(QStringLiteral("code")), QJsonValue(QStringLiteral("CYCLIC_REFERENCE")));
        // Repeated definitions and unrelated data writes cannot duplicate it.
        permissive.processMessages(update(graph));
        surface->dataModel().set(JsonPointer::parse(u"/unrelated"), true);
        QCOMPARE(errors.size(), 1); QCOMPARE(outbound.size(), 1);
        // A changed offending definition starts one new reporting generation.
        const int offending = templated ? 1 : 0;
        auto changed = graph[offending].toObject(); changed.insert(QStringLiteral("weight"), 2);
        permissive.processMessages(update({changed}));
        QCOMPARE(errors.size(), 2); QCOMPARE(outbound.size(), 2);
        permissive.processMessages(update({changed})); QCOMPARE(errors.size(), 2);
        QVERIFY2(timer.elapsed() < 30000, "Cyclic processing/resolution exceeded 30 seconds");
        resolver.dispose(); QCOMPARE(resolver.subscriptionStats().total(), 0);
    }
    void permissiveResolutionDepthBound() {
        // A back edge beyond the mount depth budget must terminate at that
        // budget, even though processing deliberately skips graph traversal.
        QJsonArray graph;
        const int count = 10000;
        auto id = [](int i) { return i == 0 ? QStringLiteral("root") : QStringLiteral("n%1").arg(i); };
        for (int i = 0; i < count; ++i)
            graph.append(QJsonObject{{QStringLiteral("id"), id(i)}, {QStringLiteral("component"), QStringLiteral("Card")}, {QStringLiteral("child"), id((i + 1) % count)}});
        ProcessorOptions options; options.validationConfig.reset();
        MessageProcessor p({Catalog::basic(QStringLiteral("basic"))}, options);
        QElapsedTimer timer; timer.start();
        p.processMessages(create(graph)); auto *surface = p.model().surface(u"s");
        QCOMPARE(surface->componentsModel().snapshot().size(), count);
        QVERIFY_THROWS_EXCEPTION(A2uiRecursionError, surface->resolvedComponents());
        QList<A2uiErrorInfo> errors;
        auto listener = surface->errors().subscribe([&](const A2uiErrorInfo &e) { errors.append(e); });
        NodeResolver resolver(*surface);
        QCOMPARE(errors.size(), 1); QCOMPARE(errors.first().code, QStringLiteral("EXECUTION_ERROR"));
        QVERIFY(errors.first().message.contains(QStringLiteral("Node graph depth limit exceeded")));
        resolver.dispose(); QCOMPARE(resolver.subscriptionStats().total(), 0);
        QVERIFY2(timer.elapsed() < 30000, "Over-depth cycle exceeded 30 seconds");
    }
    void catalogFragmentsAndTransitionAliases() {
        QJsonObject fragment{{QStringLiteral("catalogId"), QStringLiteral("fragment")},
            {QStringLiteral("components"), QJsonObject{{QStringLiteral("Tag"), QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                {QStringLiteral("properties"), QJsonObject{{QStringLiteral("label"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}}}},
                {QStringLiteral("additionalProperties"), false}}}}}};
        QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, CatalogApi::fromJson(fragment));
        const Catalog catalog(CatalogApi::fromJson(fragment, QStringLiteral("1.0")));
        for (const auto &field : {QStringLiteral("requiresUserActivation"), QStringLiteral("allowedCallers")}) {
            auto bad = fragment;
            bad.insert(QStringLiteral("functions"), QJsonObject{{QStringLiteral("unsafe"), QJsonObject{{QStringLiteral("returnType"), QStringLiteral("void")}, {field, QStringLiteral("invalid")}}}});
            QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, CatalogApi::fromJson(bad, QStringLiteral("1.0")));
        }
        const QJsonObject legacy{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Tag")},
            {QStringLiteral("catalogId"), QStringLiteral("fragment")}, {QStringLiteral("label"), QStringLiteral("hello")},
            {QStringLiteral("metadata"), QJsonObject{{QStringLiteral("extensions"), QJsonObject{{QStringLiteral("trace"), 1}}}}}};
        PayloadValidator validator(catalog);
        const auto canonical = validator.normalizeComponent(legacy);
        QVERIFY(canonical.contains(QStringLiteral("@catalogId"))); QVERIFY(!canonical.contains(QStringLiteral("catalogId")));
        validator.validateComponent(legacy);
        auto both = legacy; both.insert(QStringLiteral("@catalogId"), QStringLiteral("fragment"));
        QVERIFY_THROWS_EXCEPTION(A2uiValidationError, validator.normalizeComponent(both));
        auto custom = fragment; auto components = custom.value(QStringLiteral("components")).toObject(); auto tag = components.value(QStringLiteral("Tag")).toObject();
        tag.insert(QStringLiteral("allOf"), QJsonArray{QJsonObject{{QStringLiteral("anyOf"), QJsonArray{QJsonObject{{QStringLiteral("properties"), QJsonObject{{QStringLiteral("catalogId"), QJsonObject{{QStringLiteral("type"), QStringLiteral("number")}}}}}}}}}});
        tag.remove(QStringLiteral("additionalProperties")); components.insert(QStringLiteral("Tag"), tag); custom.insert(QStringLiteral("components"), components);
        const Catalog declared(CatalogApi::fromJson(custom, QStringLiteral("1.0")));
        both.insert(QStringLiteral("catalogId"), 7);
        QCOMPARE(PayloadValidator(declared).normalizeComponent(both).value(QStringLiteral("catalogId")), QJsonValue(7));
        PayloadValidator(declared).validateComponent(both);
        auto referenced = fragment;
        referenced.insert(QStringLiteral("components"), QJsonObject{{QStringLiteral("Tag"), QJsonObject{{QStringLiteral("$ref"), QStringLiteral("#/$defs/TagShape")}}}});
        referenced.insert(QStringLiteral("$defs"), QJsonObject{{QStringLiteral("TagShape"), tag}});
        const Catalog throughRef(CatalogApi::fromJson(referenced, QStringLiteral("1.0")));
        QCOMPARE(PayloadValidator(throughRef).normalizeComponent(both).value(QStringLiteral("catalogId")), QJsonValue(7));
        PayloadValidator(throughRef).validateComponent(both);
        const auto basic = Catalog::basic();
        for (const auto &kind : {QStringLiteral("boolean"), QStringLiteral("number")}) {
            auto doc = basic.api().document(); auto c = doc.value(QStringLiteral("components")).toObject(); auto t = c.value(QStringLiteral("Text")).toObject();
            auto props = t.value(QStringLiteral("properties")).toObject();
            const QJsonArray choices{QJsonObject{{QStringLiteral("type"), kind}},
                QJsonObject{{QStringLiteral("$ref"), QStringLiteral("common_types.json#/$defs/DataBinding")}}};
            props.insert(QStringLiteral("probe"), QJsonObject{{QStringLiteral("oneOf"), choices}});
            t.insert(QStringLiteral("properties"), props); c.insert(QStringLiteral("Text"), t); doc.insert(QStringLiteral("components"), c);
            QCOMPARE(CatalogApi::fromJson(doc).components().value(QStringLiteral("Text")).properties.value(QStringLiteral("probe")).kind,
                     kind == QLatin1String("boolean") ? PropertyKind::DynamicBoolean : PropertyKind::DynamicNumber);
        }
    }
    void atomicUpdatesAndErrorSchemas() {
        MessageProcessor p({Catalog::basic(QStringLiteral("basic"))});
        int emitted = 0; QJsonArray outbound;
        p.setOutboundListener([&](QJsonObject e) { validateOutbound(e); outbound.append(e); ++emitted; });
        p.processMessages(create({text(QStringLiteral("root"), QStringLiteral("stable"))}));
        auto *s = p.model().surface(u"s"); const auto before = snapshot(*s);
        for (const auto &bad : QJsonArray{
            update({text(QStringLiteral("root"), 42)}),
            update({text(QStringLiteral("root"), QStringLiteral("first")), text(QStringLiteral("root"), QStringLiteral("duplicate"))}),
            update({QJsonObject{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Card")}, {QStringLiteral("child"), QStringLiteral("root")}}}),
            update({QJsonObject{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("List")}, {QStringLiteral("children"), QJsonObject{{QStringLiteral("componentId"), QStringLiteral("root")}, {QStringLiteral("path"), QStringLiteral("/empty")}}}}}),
            update({text(QStringLiteral("orphan"), QStringLiteral("orphan"))})}) {
            QVERIFY_THROWS_EXCEPTION(A2uiValidationError, p.processMessages(bad)); QCOMPARE(snapshot(*s), before);
        }
        QCOMPARE(emitted, 5);
        auto unknown = text(QStringLiteral("root"), QStringLiteral("unknown")); unknown.insert(QStringLiteral("@catalogId"), QStringLiteral("absent"));
        QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, p.processMessages(update({unknown}))); QCOMPARE(snapshot(*s), before);
        const auto duplicateCreate = create(); QVERIFY_THROWS_EXCEPTION(A2uiIntegrityError, p.processMessages(duplicateCreate));
        p.processMessages(envelope(QStringLiteral("deleteSurface"), {{QStringLiteral("surfaceId"), QStringLiteral("s")}}));
        QVERIFY(!p.model().surface(u"s")); p.processMessages(create());
        QVERIFY(p.model().surface(u"s"));
    }
    void byteBoundaryAndEveryRefusalReportsOnce() {
        MessageProcessor p({Catalog::basic(QStringLiteral("basic"))});
        int emitted = 0; QJsonArray outbound;
        p.setOutboundListener([&](QJsonObject e) { validateOutbound(e); outbound.append(e); ++emitted; });
        QList<QByteArray> malformed{QByteArray("\xff", 1), QByteArray("{bad"), QByteArray(4 * 1024 * 1024 + 1, ' '), QByteArray(120, '[') + QByteArray(120, ']'), QByteArray(R"({"version":"1.0","createSurface":{"surfaceId":"\ud800"}})")};
        for (const auto &bytes : malformed) { const int before = emitted; QVERIFY_THROWS_EXCEPTION(A2uiError, p.processBytes(bytes)); QCOMPARE(emitted, before + 1); }
        auto functionCall = call(QStringLiteral("formatString"), {{QStringLiteral("value"), QStringLiteral("x")}});
        functionCall.insert(QStringLiteral("catalogId"), QStringLiteral("basic"));
        auto rpc = envelope(QStringLiteral("callRendererFunction"), {{QStringLiteral("functionCallId"), QStringLiteral("c")}, {QStringLiteral("callFunction"), functionCall}});
        QCOMPARE(parseAll(rpc).first().index(), size_t(4));
        const auto beforeRpc = emitted; p.processMessages(rpc); QCOMPARE(emitted, beforeRpc + 1);
        QCOMPARE(outbound.last().toObject().value(QStringLiteral("rendererFunctionResponse")).toObject().value(QStringLiteral("error")).toObject().value(QStringLiteral("code")), QJsonValue(QStringLiteral("INVALID_FUNCTION_CALL")));
        auto response = envelope(QStringLiteral("agentFunctionResponse"), {{QStringLiteral("functionCallId"), QStringLiteral("c")}, {QStringLiteral("value"), 1}});
        QCOMPARE(parseAll(response).first().index(), size_t(5));
        const auto beforeResponse = emitted; p.processMessages(response); QCOMPARE(emitted, beforeResponse);
        QCOMPARE(p.rpc().pendingCallCount(), 0);
        QJsonArray huge; for (int i = 0; i < 1001; ++i) huge.append(create());
        QVERIFY_THROWS_EXCEPTION(A2uiValidationError, p.processMessages(huge));
    }
    void depthWrapperAndSequentialMessages() {
        MessageProcessor p({Catalog::basic(QStringLiteral("basic"))});
        QJsonValue wrappers = create(); for (int i = 0; i < 50; ++i) wrappers = QJsonArray{wrappers}; p.processMessages(wrappers);
        wrappers = QJsonArray{wrappers}; QVERIFY_THROWS_EXCEPTION(A2uiRecursionError, p.processMessages(wrappers));
        QJsonValue deep(1); for (int i = 0; i < 51; ++i) deep = QJsonObject{{QStringLiteral("child"), deep}};
        QVERIFY_THROWS_EXCEPTION(A2uiRecursionError, p.processMessages(QJsonObject{{QStringLiteral("messages"), QJsonArray{}}, {QStringLiteral("ignored"), deep}}));
        MessageProcessor fresh({Catalog::basic(QStringLiteral("basic"))});
        QVERIFY_THROWS_EXCEPTION(A2uiValidationError, fresh.processMessages(QJsonArray{create(), envelope(QStringLiteral("deleteSurface"), {})}));
        QVERIFY(fresh.model().surface(u"s"));
        auto body = QJsonObject{{QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("value"), 1}};
        QVERIFY_THROWS_EXCEPTION(A2uiDataError, fresh.processMessages(envelope(QStringLiteral("updateDataModel"), body)));
        body.insert(QStringLiteral("path"), QStringLiteral("/__proto__/x")); QVERIFY_THROWS_EXCEPTION(A2uiDataError, fresh.processMessages(envelope(QStringLiteral("updateDataModel"), body)));
    }
    void perCallCatalogAndActivation() {
        const auto a = std::make_shared<const Catalog>(Catalog::basic(QStringLiteral("a")));
        const auto b = std::make_shared<const Catalog>(Catalog::basic(QStringLiteral("b")));
        SurfaceModel surface(QStringLiteral("s"), {{QStringLiteral("a"), a}, {QStringLiteral("b"), b}});
        DataContext data(surface.dataModel(), {}, surface);
        auto outer = call(QStringLiteral("formatString"), {{QStringLiteral("value"), QStringLiteral("${pluralize(value: 2, one: 'unit', other: 'units')} ${not(value: not(value: true))}")}}); outer.insert(QStringLiteral("catalogId"), QStringLiteral("a"));
        QCOMPARE(data.resolveDynamicValue(outer).value, QJsonValue(QStringLiteral("units true")));
        auto nested = call(QStringLiteral("formatString"), {{QStringLiteral("value"), call(QStringLiteral("formatString"), {{QStringLiteral("value"), QStringLiteral("x")}})}}); nested.insert(QStringLiteral("catalogId"), QStringLiteral("a"));
        const auto failed = data.resolveDynamicValue(nested); QVERIFY(failed.failure); QCOMPARE(failed.failure->category, QStringLiteral("CatalogError"));
        int opens = 0; surface.hostFunctions().openUrl = [&](const QUrl &) { ++opens; };
        auto open = call(QStringLiteral("openUrl"), {{QStringLiteral("url"), QStringLiteral("https://example.invalid")}}); open.insert(QStringLiteral("catalogId"), QStringLiteral("b"));
        QVERIFY(data.resolveDynamicValue(open).failure); QCOMPARE(opens, 0);
        { UserActivationScope gesture(true); QVERIFY(!data.resolveDynamicValue(open, {EvaluationUse::Action, Caller::Renderer, true}).failure); } QCOMPARE(opens, 1);
        QVERIFY(data.resolveDynamicValue(open, {EvaluationUse::Action, Caller::Renderer, true}).failure); QCOMPARE(opens, 1);
        auto passive = data.subscribeDynamicValue(open, {EvaluationUse::Binding, Caller::Renderer, true}, [](const Evaluation &) {}); QVERIFY(passive.value().failure); QCOMPARE(opens, 1);
        auto index = data.nested(u"/rows/2", 2).nested(u"child"); QCOMPARE(index.resolveDynamicValue(call(QStringLiteral("@index"), {{QStringLiteral("offset"), 1}})).value, QJsonValue(3));
        QVERIFY(data.resolveDynamicValue(call(QStringLiteral("@index"))).failure);
    }
    void dependencyReconciliationAndDeleteLedger() {
        int runs = 0;
        const auto catalog = extended({{QStringLiteral("hidden"), [&](const QJsonObject &, FunctionInvocationContext &c) -> FunctionResult { ++runs; const auto choice = c.read(u"/choice").toString(); return c.read(choice); }}});
        MessageProcessor p({catalog}); p.processMessages(create()); auto *surface = p.model().surface(u"s");
        surface->dataModel().set({}, QJsonObject{{QStringLiteral("choice"), QStringLiteral("/a")}, {QStringLiteral("a"), 1}, {QStringLiteral("b"), 2}});
        DataContext data(surface->dataModel(), {}, *surface);
        int changes = 0;
        auto binding = data.subscribeDynamicValue(call(QStringLiteral("hidden")), {}, [&](const Evaluation &) { ++changes; });
        QCOMPARE(binding.value().dependencies.paths.size(), 2); QCOMPARE(surface->dataModel().subscriptionStats().dataPaths, 2); QCOMPARE(changes, 1);
        surface->dataModel().set(JsonPointer::parse(u"/unrelated"), 5); QCOMPARE(runs, 1);
        surface->dataModel().set(JsonPointer::parse(u"/choice"), QStringLiteral("/b")); QCOMPARE(binding.value().value, QJsonValue(2)); QCOMPARE(surface->dataModel().subscriptionStats().dataPaths, 2);
        const int before = runs; surface->dataModel().set(JsonPointer::parse(u"/a"), 3); QCOMPARE(runs, before);
        QCOMPARE(surface->subscriptionStats().total(), 3);
        qsizetype after = -1; QObject::connect(surface, &SurfaceModel::disposed, [&] { after = surface->subscriptionStats().total(); });
        p.processMessages(envelope(QStringLiteral("deleteSurface"), {{QStringLiteral("surfaceId"), QStringLiteral("s")}}));
        QCOMPARE(after, 0); QVERIFY(!binding.handle.active()); binding.handle.reset();
    }
    void callbacksAndChecks() {
        auto catalog = extended({{QStringLiteral("throws"), [](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { throw std::runtime_error("host fault"); }}, {QStringLiteral("secret"), [](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { Q_UNREACHABLE_RETURN(QJsonValue{}); }}}, {}, {{QStringLiteral("secret"), QStringLiteral("agentOnly")}});
        const auto ptr = std::make_shared<const Catalog>(catalog); SurfaceModel surface(QStringLiteral("s"), {{QStringLiteral("basic"), ptr}}, QStringLiteral("basic"));
        DataContext data(surface.dataModel(), {}, surface); int errors = 0;
        auto error = surface.errors().subscribe([&](const A2uiErrorInfo &) { ++errors; });
        QVERIFY(data.resolveDynamicValue(call(QStringLiteral("throws"))).failure);
        QVERIFY(data.resolveDynamicValue(call(QStringLiteral("secret"))).failure);
        auto listener = data.subscribeDynamicValue(QJsonObject{{QStringLiteral("@path"), QStringLiteral("/x")}}, {}, [](const Evaluation &) { throw 7; });
        surface.dataModel().set(JsonPointer::parse(u"/x"), 1); QVERIFY(errors >= 4);
        surface.dataModel().set(JsonPointer::parse(u"/check"), QJsonObject{{QStringLiteral("valid"), false}, {QStringLiteral("message"), QStringLiteral("condition message")}, {QStringLiteral("severity"), QStringLiteral("warning")}, {QStringLiteral("hint"), 3}});
        const auto check = data.evaluateChecks(QJsonArray{QJsonObject{{QStringLiteral("condition"), QJsonObject{{QStringLiteral("@path"), QStringLiteral("/check")}}}, {QStringLiteral("message"), QStringLiteral("fallback")}}});
        QCOMPARE(check.value(QStringLiteral("isValid")), QJsonValue(true)); QVERIFY(check.value(QStringLiteral("validationErrors")).toArray().isEmpty());
        const auto result = check.value(QStringLiteral("validationResults")).toArray().first().toObject(); QCOMPARE(result.value(QStringLiteral("message")), QJsonValue(QStringLiteral("condition message"))); QCOMPARE(result.value(QStringLiteral("hint")), QJsonValue(3));
        surface.dataModel().set(JsonPointer::parse(u"/check"), QJsonObject{{QStringLiteral("valid"), false}, {QStringLiteral("code"), QStringLiteral("INVALID_EMAIL")}});
        const auto plain = data.evaluateChecks(QJsonArray{QJsonObject{{QStringLiteral("condition"), QJsonObject{{QStringLiteral("@path"), QStringLiteral("/check")}}}}});
        QVERIFY(!plain.value(QStringLiteral("validationResults")).toArray().first().toObject().contains(QStringLiteral("message")));
        const auto stock = std::make_shared<const Catalog>(Catalog::basic(QStringLiteral("stock")));
        SurfaceModel stockSurface(QStringLiteral("stock"), {{QStringLiteral("stock"), stock}}, QStringLiteral("stock"));
        DataContext stockData(stockSurface.dataModel(), {}, stockSurface);
        const auto email = call(QStringLiteral("email"), {{QStringLiteral("value"), QStringLiteral("invalid")}});
        QVERIFY(!stockData.resolveDynamicValue(email).value.toObject().contains(QStringLiteral("message")));
        const auto withDefault = stockData.evaluateChecks(QJsonArray{QJsonObject{{QStringLiteral("condition"), email}}});
        QCOMPARE(withDefault.value(QStringLiteral("validationErrors")).toArray().size(), 1);
        const auto withRule = stockData.evaluateChecks(QJsonArray{QJsonObject{{QStringLiteral("condition"), email}, {QStringLiteral("message"), QStringLiteral("rule text")}}});
        QCOMPARE(withRule.value(QStringLiteral("validationErrors")), QJsonValue(QJsonArray{QStringLiteral("rule text")}));
    }
    void streamReplacement() {
        auto first = std::make_shared<StateSource<QJsonValue>>(1), second = std::make_shared<StateSource<QJsonValue>>(10);
        int executions = 0;
        auto catalog = extended({{QStringLiteral("stream"), [&, first, second](const QJsonObject &args, FunctionInvocationContext &) -> FunctionResult { ++executions; return args.value(QStringLiteral("choice")).toBool() ? first : second; }}});
        const auto ptr = std::make_shared<const Catalog>(catalog); SurfaceModel surface(QStringLiteral("s"), {{QStringLiteral("basic"), ptr}}, QStringLiteral("basic"));
        DataContext data(surface.dataModel(), {}, surface); surface.dataModel().set(JsonPointer::parse(u"/choice"), true);
        auto binding = data.subscribeDynamicValue(call(QStringLiteral("formatString"), {{QStringLiteral("value"), QStringLiteral("${stream(choice: /choice)} ${stream(choice: /choice)}")}}), {}, [](const Evaluation &) {});
        QCOMPARE(binding.value().value, QJsonValue(QStringLiteral("1 1"))); QCOMPARE(first->subscriberCount(), 1); QCOMPARE(executions, 1);
        QCOMPARE(binding.value().dependencies.functionStreams.size(), 1);
        first->set(2); QCOMPARE(binding.value().value, QJsonValue(QStringLiteral("2 2")));
        surface.dataModel().set(JsonPointer::parse(u"/choice"), false); QCOMPARE(binding.value().value, QJsonValue(QStringLiteral("10 10"))); QCOMPARE(first->subscriberCount(), 0); QCOMPARE(second->subscriberCount(), 1);
        first->set(100); QCOMPARE(binding.value().value, QJsonValue(QStringLiteral("10 10"))); surface.dispose(); QCOMPARE(second->subscriberCount(), 0); QVERIFY(!binding.handle.active());
    }
    void reservedObjectsAndCatalogLimits() {
        const auto ptr = std::make_shared<const Catalog>(Catalog::basic(QStringLiteral("basic")));
        SurfaceModel surface(QStringLiteral("s"), {{QStringLiteral("basic"), ptr}}, QStringLiteral("basic"));
        DataContext data(surface.dataModel(), {}, surface);
        surface.dataModel().set(JsonPointer::parse(u"/x"), 8);
        const auto literal = QJsonObject{{QStringLiteral("path"), QStringLiteral("/x")}, {QStringLiteral("call"), QStringLiteral("literal")}, {QStringLiteral("@@path"), QStringLiteral("/x")}, {QStringLiteral("@@@key"), true}};
        QCOMPARE(data.resolveDynamicValue(literal).value, QJsonValue(QJsonObject{{QStringLiteral("path"), QStringLiteral("/x")}, {QStringLiteral("call"), QStringLiteral("literal")}, {QStringLiteral("@path"), QStringLiteral("/x")}, {QStringLiteral("@@key"), true}}));
        for (const auto &key : {QStringLiteral("@"), QStringLiteral("@unknown"), QStringLiteral("@metadata"), QStringLiteral("constructor")})
            QVERIFY(data.resolveDynamicValue(QJsonObject{{QStringLiteral("outer"), QJsonArray{QJsonObject{{key, 1}}}}}).failure);
        auto invalidFunction = Catalog::basic().api().document();
        auto functions = invalidFunction.value(QStringLiteral("functions")).toObject(); auto required = functions.value(QStringLiteral("required")).toObject();
        auto functionProps = required.value(QStringLiteral("properties")).toObject(); auto arguments = functionProps.value(QStringLiteral("args")).toObject(); auto argumentProps = arguments.value(QStringLiteral("properties")).toObject();
        argumentProps.insert(QStringLiteral("@call"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}); arguments.insert(QStringLiteral("properties"), argumentProps); functionProps.insert(QStringLiteral("args"), arguments); required.insert(QStringLiteral("properties"), functionProps); functions.insert(QStringLiteral("required"), required); invalidFunction.insert(QStringLiteral("functions"), functions);
        QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, CatalogApi::fromJson(invalidFunction));
        auto document = Catalog::basic().api().document(); auto components = document.value(QStringLiteral("components")).toObject(); auto definition = components.value(QStringLiteral("Text")).toObject();
        auto props = definition.value(QStringLiteral("properties")).toObject(); QJsonArray alternatives;
        for (int i = 0; i < 21000; ++i) alternatives.append(QJsonObject{{QStringLiteral("const"), i}});
        props.insert(QStringLiteral("value"), QJsonObject{{QStringLiteral("anyOf"), alternatives}}); definition.insert(QStringLiteral("properties"), props); components.insert(QStringLiteral("Text"), definition); document.insert(QStringLiteral("components"), components);
        QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, CatalogApi::fromJson(document));
        document = Catalog::basic().api().document(); components = document.value(QStringLiteral("components")).toObject(); definition = components.value(QStringLiteral("Text")).toObject(); props = definition.value(QStringLiteral("properties")).toObject(); props.insert(QStringLiteral("text"), QJsonObject{{QStringLiteral("$ref"), QStringLiteral("https://example.invalid/untrusted.json")}}); definition.insert(QStringLiteral("properties"), props); components.insert(QStringLiteral("Text"), definition); document.insert(QStringLiteral("components"), components);
        QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, CatalogApi::fromJson(document));
    }
    void multipleParentsAndCatalogSnapshot() {
        auto document = Catalog::basic(QStringLiteral("basic")).api().document(); auto components = document.value(QStringLiteral("components")).toObject();
        auto definition = components.value(QStringLiteral("Text")).toObject(); definition.insert(QStringLiteral("allowedParents"), QJsonArray{QStringLiteral("Row")}); components.insert(QStringLiteral("Text"), definition); document.insert(QStringLiteral("components"), components);
        MessageProcessor processor({Catalog(CatalogApi::fromJson(document))});
        auto row = QJsonObject{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Row")}, {QStringLiteral("children"), QJsonArray{QStringLiteral("leaf"), QStringLiteral("container")}}};
        auto column = QJsonObject{{QStringLiteral("id"), QStringLiteral("container")}, {QStringLiteral("component"), QStringLiteral("Column")}, {QStringLiteral("children"), QJsonArray{QStringLiteral("leaf")}}};
        QVERIFY_THROWS_EXCEPTION(A2uiValidationError, processor.processMessages(create({row, column, text(QStringLiteral("leaf"), QStringLiteral("shared"))})));
        QVERIFY(!processor.model().surface(u"s"));
        processor.processMessages(create()); processor.addCatalog(Catalog::basic(QStringLiteral("late")));
        QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, processor.model().surface(u"s")->resolveCatalog(QStringLiteral("late")));
        const auto capabilities = processor.getRendererCapabilities(true); SchemaValidator validator; const auto registry = SchemaRegistry::bundled();
        QVERIFY(validator.isValid(validator.compile(QJsonDocument::fromJson(SchemaRegistry::bundledBytes(u"renderer_capabilities.json")).object(), registry), capabilities));
    }
    void classificationDefaultsAndCallbackDestruction() {
        const auto basic = Catalog::basic(); const auto &components = basic.api().components();
        QCOMPARE(components.value(QStringLiteral("Row")).properties.value(QStringLiteral("children")).kind, PropertyKind::ChildList);
        QCOMPARE(components.value(QStringLiteral("Icon")).properties.value(QStringLiteral("name")).kind, PropertyKind::DynamicValue);
        const auto tabs = components.value(QStringLiteral("Tabs")).properties.value(QStringLiteral("tabs"));
        QVERIFY(tabs.items); QCOMPARE(tabs.items->properties.value(QStringLiteral("child")).kind, PropertyKind::ComponentId);
        QVERIFY(components.value(QStringLiteral("TextField")).checkable);
        const QJsonObject enabled{{QStringLiteral("$ref"), QStringLiteral("common_types.json#/$defs/DynamicBoolean")}, {QStringLiteral("default"), true}};
        const QJsonObject limits{{QStringLiteral("type"), QStringLiteral("object")}, {QStringLiteral("default"), QJsonObject{}}, {QStringLiteral("properties"), QJsonObject{{QStringLiteral("max"), QJsonObject{{QStringLiteral("type"), QStringLiteral("number")}, {QStringLiteral("default"), 3}}}}}};
        const QJsonObject options{{QStringLiteral("type"), QStringLiteral("object")}, {QStringLiteral("default"), QJsonObject{}}, {QStringLiteral("properties"), QJsonObject{{QStringLiteral("enabled"), enabled}, {QStringLiteral("limits"), limits}}}};
        const QJsonObject args{{QStringLiteral("type"), QStringLiteral("object")}, {QStringLiteral("properties"), QJsonObject{{QStringLiteral("options"), options}}}};
        auto catalog = extended({{QStringLiteral("defaults"), [](const QJsonObject &a, FunctionInvocationContext &) -> FunctionResult { return a; }}}, {{QStringLiteral("defaults"), args}});
        const auto ptr = std::make_shared<const Catalog>(catalog); SurfaceModel surface(QStringLiteral("s"), {{QStringLiteral("basic"), ptr}}, QStringLiteral("basic"));
        DataContext data(surface.dataModel(), {}, surface);
        const auto result = data.resolveDynamicValue(call(QStringLiteral("defaults"))); QVERIFY(!result.failure);
        QCOMPARE(result.value, QJsonValue(QJsonObject{{QStringLiteral("options"), QJsonObject{{QStringLiteral("enabled"), true}, {QStringLiteral("limits"), QJsonObject{{QStringLiteral("max"), 3}}}}}}));
        surface.dataModel().set(JsonPointer::parse(u"/flag"), QStringLiteral("FALSE"));
        const auto bound = data.resolveDynamicValue(call(QStringLiteral("defaults"), {{QStringLiteral("options"), QJsonObject{{QStringLiteral("enabled"), QJsonObject{{QStringLiteral("@path"), QStringLiteral("/flag")}}}}}}));
        QVERIFY(!bound.failure); QCOMPARE(bound.value.toObject().value(QStringLiteral("options")).toObject().value(QStringLiteral("enabled")), QJsonValue(false));
        const auto missing = data.resolveDynamicValue(call(QStringLiteral("required"), {{QStringLiteral("value"), QJsonObject{{QStringLiteral("@path"), QStringLiteral("/missing")}}}}));
        QVERIFY(!missing.failure); QCOMPARE(missing.value.toObject().value(QStringLiteral("valid")), QJsonValue(false));
        QCOMPARE(missing.dependencies.paths.size(), 1);
        std::unique_ptr<SurfaceModel> doomed;
        auto destructive = extended({{QStringLiteral("destroy"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { doomed.reset(); throw std::runtime_error("disposed during callback"); }}});
        const auto destructivePtr = std::make_shared<const Catalog>(destructive);
        doomed = std::make_unique<SurfaceModel>(QStringLiteral("d"), QMap<QString, std::shared_ptr<const Catalog>>{{QStringLiteral("basic"), destructivePtr}}, QStringLiteral("basic"));
        DataContext weak(doomed->dataModel(), {}, *doomed);
        QVERIFY(weak.resolveDynamicValue(call(QStringLiteral("destroy"))).failure); QVERIFY(!doomed);
        auto disposing = std::make_unique<SurfaceModel>(QStringLiteral("d"), QMap<QString, std::shared_ptr<const Catalog>>{{QStringLiteral("basic"), ptr}}, QStringLiteral("basic"));
        QObject::connect(disposing.get(), &SurfaceModel::aboutToDispose, [&] { disposing.reset(); });
        disposing->dispose(); QVERIFY(!disposing);
    }
    void templateArgumentOrder()
    {
        auto catalog = extended({
            {QStringLiteral("setValue"), [](const QJsonObject &, FunctionInvocationContext &context) -> FunctionResult { context.data.set(u"/x", 7); return QJsonValue(0); }},
            {QStringLiteral("pair"), [](const QJsonObject &args, FunctionInvocationContext &) -> FunctionResult { return args.value(QStringLiteral("a")); }}
        });
        const auto ptr = std::make_shared<const Catalog>(catalog);
        SurfaceModel surface(QStringLiteral("s"), {{QStringLiteral("basic"), ptr}}, QStringLiteral("basic"));
        surface.dataModel().set(JsonPointer::parse(u"/x"), 0);
        DataContext context(surface.dataModel(), {}, surface);
        const auto result = context.resolveDynamicValue(call(QStringLiteral("formatString"), {{QStringLiteral("value"), QStringLiteral("${pair(z: setValue(), a: /x)}")}}));
        QVERIFY(!result.failure); QCOMPARE(result.value, QJsonValue(QStringLiteral("7")));
    }
    void rpcCallbackHandleAndErrorVocabulary()
    {
        RpcFixture f;
        std::optional<RpcResult> result;
        auto handle = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), [&](RpcResult r) { result = std::move(r); });
        QCOMPARE(f.calls.size(), 1); QCOMPARE(f.processor->rpc().pendingCallCount(), 1);
        QVERIFY(!QUuid(f.id(0)).isNull()); QVERIFY(!result);
        f.answer(0, 7); QVERIFY(result && !result->error); QCOMPARE(result->value, QJsonValue(7));
        QCOMPARE(f.processor->rpc().pendingCallCount(), 0); QCOMPARE(f.clock.pending(), 0);
        const QStringList expected{QStringLiteral("INVALID_FUNCTION_CALL"), QStringLiteral("EXECUTION_ERROR"), QStringLiteral("TIMEOUT"), QStringLiteral("DUPLICATE"), QStringLiteral("CANCELLED"), QStringLiteral("DISPOSED"), QStringLiteral("NO_LISTENER")};
        for (int i = 0; i < expected.size(); ++i) QCOMPARE(rpcErrorCode(static_cast<RpcErrorCode>(i)), expected[i]);
    }
    void rpcHandleDestructionIsSilent()
    {
        RpcFixture f; int completed = 0;
        {
            auto first = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), [&](RpcResult) { ++completed; });
            auto moved = std::move(first); QCOMPARE(f.processor->rpc().pendingCallCount(), 1);
        }
        QCOMPARE(completed, 0); QCOMPARE(f.processor->rpc().pendingCallCount(), 0); QCOMPARE(f.clock.pending(), 0);
        f.answer(0, 1); QCOMPARE(completed, 0);
    }
    void rpcExplicitIdsDuplicateAndDefaultClock()
    {
        RpcFixture f; std::optional<RpcResult> first, second;
        CallOptions options; options.functionCallId = QStringLiteral("explicit-call");
        auto a = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), [&](RpcResult r) { first = r; }, options);
        auto b = f.processor->rpc().callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), [&](RpcResult r) { second = r; }, options);
        QVERIFY(second && second->error); QCOMPARE(second->error->code, QStringLiteral("DUPLICATE")); QCOMPARE(f.calls.size(), 1);
        f.clock.advance(29999); QVERIFY(!first); f.clock.advance(1);
        QVERIFY(first && first->error); QCOMPARE(first->error->code, QStringLiteral("TIMEOUT"));
        f.answer(0, 3); QCOMPARE(first->error->code, QStringLiteral("TIMEOUT")); QCOMPARE(f.clock.pending(), 0);
    }
    void rpcExplicitCancellationAndDisposeComplete()
    {
        RpcFixture f; std::vector<RpcHandle> handles; QStringList results;
        f.processor->processMessages(envelope(QStringLiteral("createSurface"), {{QStringLiteral("surfaceId"), QStringLiteral("other")}}));
        for (const auto &surface : {QStringLiteral("s"), QStringLiteral("other")}) handles.push_back(f.processor->callAgentFunction(surface, rpcQualified(QStringLiteral("remote")), [&](RpcResult r) { results.append(r.error ? r.error->code : QStringLiteral("success")); }));
        f.processor->rpc().cancelSurfaceCalls(u"s"); QCOMPARE(results, QStringList{QStringLiteral("CANCELLED")}); QCOMPARE(f.processor->rpc().pendingCallCount(), 1);
        f.processor->dispose(); QCOMPARE(results.size(), 2); QCOMPARE(results.last(), QStringLiteral("CANCELLED")); QCOMPARE(f.clock.pending(), 0);
        auto late = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), [&](RpcResult r) { results.append(r.error->code); });
        QCOMPARE(results.last(), QStringLiteral("DISPOSED"));
    }
    void rpcPendingParentsSiblingsAndSelectiveSettlement()
    {
        int outerRuns = 0, unrelatedRuns = 0;
        RpcFixture f(rpcCatalog({{QStringLiteral("outer"), [&](const QJsonObject &a, FunctionInvocationContext &) -> FunctionResult { ++outerRuns; return a; }}, {QStringLiteral("unrelated"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { ++unrelatedRuns; return QJsonValue(1); }}}));
        auto unrelated = f.bind(call(QStringLiteral("unrelated")));
        auto binding = f.bind(call(QStringLiteral("outer"), {{QStringLiteral("a"), call(QStringLiteral("first"))}, {QStringLiteral("b"), call(QStringLiteral("second"))}}));
        QVERIFY(binding.value().pending); QVERIFY(binding.value().value.isNull()); QVERIFY(!binding.value().failure); QCOMPARE(f.calls.size(), 2); QCOMPARE(outerRuns, 0);
        f.answer(1, 20); QVERIFY(binding.value().pending); QCOMPARE(outerRuns, 0); QCOMPARE(unrelatedRuns, 1);
        f.answer(0, 10); QVERIFY(!binding.value().pending); QCOMPARE(outerRuns, 1); QCOMPARE(unrelatedRuns, 1);
        QCOMPARE(binding.value().value.toObject().value(QStringLiteral("a")), QJsonValue(10));
        QCOMPARE(binding.value().value.toObject().value(QStringLiteral("b")), QJsonValue(20));
    }
    void rpcNestedFailureIsReportedOnceAndLateSiblingSilent()
    {
        int runs = 0;
        RpcFixture f(rpcCatalog({{QStringLiteral("outer"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { ++runs; return QJsonValue(0); }}}));
        auto binding = f.bind(call(QStringLiteral("outer"), {{QStringLiteral("a"), call(QStringLiteral("first"))}, {QStringLiteral("b"), call(QStringLiteral("second"))}}));
        QCOMPARE(f.calls.size(), 2); f.fail(0); QCOMPARE(f.errors.size(), 1); QCOMPARE(runs, 0);
        QVERIFY(binding.value().failure); QVERIFY(!binding.value().pending); QVERIFY(binding.value().value.isNull());
        f.fail(1, QStringLiteral("Late sibling failure")); QCOMPARE(f.errors.size(), 1); QCOMPARE(runs, 0);
        QCOMPARE(f.errors.first().toObject().value(QStringLiteral("functionCallId")), QJsonValue(f.id(0)));
        QVERIFY(!f.errors.first().toObject().contains(QStringLiteral("surfaceId")));
    }
    void rpcStructuralMemorySurvivesTemplateShapeChanges()
    {
        RpcFixture f(rpcCatalog({{QStringLiteral("local"), [](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return QJsonValue(1); }}}));
        f.set(QStringLiteral("/template"), QStringLiteral("${local()}"));
        auto binding = f.bind(QJsonObject{{QStringLiteral("a"), call(QStringLiteral("formatString"), {{QStringLiteral("value"), rpcPath(QStringLiteral("/template"))}})}, {QStringLiteral("z"), call(QStringLiteral("remote"))}});
        QCOMPARE(f.calls.size(), 1); f.fail(0); QCOMPARE(f.errors.size(), 1);
        f.set(QStringLiteral("/template"), QStringLiteral("constant")); QCOMPARE(f.calls.size(), 1); QCOMPARE(f.errors.size(), 1); QVERIFY(binding.value().failure);
    }
    void rpcCanonicalSharingAndSurfaceIsolation()
    {
        RpcFixture f;
        const auto nested = QJsonObject{{QStringLiteral("z"), QJsonObject{{QStringLiteral("b"), 2.0}, {QStringLiteral("a"), 0.0}}}, {QStringLiteral("a"), QJsonArray{QStringLiteral("exact"), 3}}};
        auto first = f.bind(call(QStringLiteral("remote"), nested));
        const auto reordered = QJsonObject{{QStringLiteral("a"), QJsonArray{QStringLiteral("exact"), 3.0}}, {QStringLiteral("z"), QJsonObject{{QStringLiteral("a"), -0.0}, {QStringLiteral("b"), 2}}}};
        auto second = f.bind(rpcQualified(QStringLiteral("remote"), reordered)); QCOMPARE(f.calls.size(), 1);
        f.answer(0, QJsonObject{{QStringLiteral("value"), 9}}); QCOMPARE(first.value().value, second.value().value);
        auto third = f.bind(call(QStringLiteral("remote"), nested)); QCOMPARE(f.calls.size(), 1); QCOMPARE(third.value().value, first.value().value);
        f.processor->processMessages(envelope(QStringLiteral("createSurface"), {{QStringLiteral("surfaceId"), QStringLiteral("other")}, {QStringLiteral("catalogId"), QStringLiteral("basic")}}));
        auto *other = f.processor->model().surface(u"other"); auto fourth = DataContext(other->dataModel(), {}, *other).subscribeDynamicValue(call(QStringLiteral("remote"), nested), {EvaluationUse::Binding}, [](const Evaluation &) {});
        QCOMPARE(f.calls.size(), 2); QVERIFY(fourth.value().pending);
    }
    void rpcFailedBindingMemoryAndCancellationRetry()
    {
        RpcFixture f; f.set(QStringLiteral("/argument"), 1); f.set(QStringLiteral("/label"), 0);
        const auto expression = call(QStringLiteral("outer"), {{QStringLiteral("label"), rpcPath(QStringLiteral("/label"))}, {QStringLiteral("remote"), call(QStringLiteral("remote"), {{QStringLiteral("v"), rpcPath(QStringLiteral("/argument"))}})}});
        auto binding = f.bind(expression); f.fail(0); QCOMPARE(f.calls.size(), 1);
        f.set(QStringLiteral("/label"), 1); QCOMPARE(f.calls.size(), 1); QCOMPARE(f.errors.size(), 1);
        f.set(QStringLiteral("/argument"), 2); QCOMPARE(f.calls.size(), 2); QVERIFY(binding.value().pending);
        f.processor->rpc().cancelSurfaceCalls(u"s"); QCOMPARE(f.errors.size(), 1); QCOMPARE(f.calls.size(), 2);
        f.set(QStringLiteral("/label"), 2); QCOMPARE(f.calls.size(), 3); QVERIFY(binding.value().pending);
        auto remounted = f.bind(expression); QCOMPARE(f.calls.size(), 3);
    }
    void rpcOneShotNeverSendsOrWritesMemory()
    {
        RpcFixture f; DataContext data(f.surface()->dataModel(), {}, *f.surface());
        auto memory = std::make_shared<EvaluationMemory>(); EvaluationOptions options; options.memory = memory;
        QVERIFY(data.resolveDynamicValue(call(QStringLiteral("remote")), options).failure); QCOMPARE(f.calls.size(), 0);
        auto binding = f.bind(call(QStringLiteral("remote"))); QCOMPARE(f.calls.size(), 1); f.answer(0, 4);
        QCOMPARE(data.resolveDynamicValue(call(QStringLiteral("remote")), options).value, QJsonValue(4));
        QVERIFY(memory->calls.empty()); QVERIFY(memory->positions.empty()); QVERIFY(memory->completed.empty()); QCOMPARE(f.calls.size(), 1);
    }
    void rpcTemplatesOnlyRefuseRemoteParts()
    {
        RpcFixture f; auto remote = f.bind(call(QStringLiteral("remote"), {{QStringLiteral("x"), 1}})); f.answer(0, 9);
        auto binding = f.bind(call(QStringLiteral("formatString"), {{QStringLiteral("value"), QStringLiteral("Rate ${remote(x: 1)}")}}));
        QCOMPARE(binding.value().value, QJsonValue(QStringLiteral("Rate "))); QCOMPARE(f.calls.size(), 1); QCOMPARE(f.errors.size(), 1);
        QVERIFY(!binding.value().failure);
        auto index = f.bind(call(QStringLiteral("formatString"), {{QStringLiteral("value"), QStringLiteral("${@index()}")}}));
        QVERIFY(index.value().failure); QVERIFY(index.value().value.isNull());
        DataContext data(f.surface()->dataModel(), {}, *f.surface());
        QVERIFY(data.resolveDynamicValue(call(QStringLiteral("formatString"), {{QStringLiteral("value"), QStringLiteral("${remote(x: 1)}")}})).failure);
        QCOMPARE(f.calls.size(), 1);
    }
    void rpcSchemaOnlyDefaultsBoundariesAndCatalogs()
    {
        const auto schema = QJsonDocument::fromJson(R"({"type":"object","properties":{"name":{"type":"string"},"options":{"type":"object","properties":{"flag":{"type":"boolean","default":true}}}},"required":["name"]})").object();
        RpcFixture f(rpcCatalog({}, {{QStringLiteral("declared"), schema}, {QStringLiteral("secret"), QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}}}}, {{QStringLiteral("secret"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("agentOnly")}}}}));
        auto binding = f.bind(call(QStringLiteral("declared"), {{QStringLiteral("name"), QStringLiteral("n")}, {QStringLiteral("options"), QJsonObject{}}}));
        QCOMPARE(f.calls.first().toObject().value(QStringLiteral("callFunction")).toObject().value(QStringLiteral("args")).toObject().value(QStringLiteral("options")).toObject().value(QStringLiteral("flag")), QJsonValue(true));
        auto invalid = f.bind(call(QStringLiteral("declared"), {{QStringLiteral("name"), 5}})); QVERIFY(invalid.value().failure); QCOMPARE(f.calls.size(), 1);
        auto secret = f.bind(call(QStringLiteral("secret"))); QVERIFY(secret.value().failure); QCOMPARE(f.calls.size(), 1);
        auto missing = f.bind(rpcQualified(QStringLiteral("remote"), {}, QStringLiteral("missing"))); QVERIFY(missing.value().failure); QCOMPARE(missing.value().failure->code, QStringLiteral("CATALOG_ERROR"));
        auto system = f.bind(call(QStringLiteral("@unknown"))); QVERIFY(system.value().failure); QCOMPARE(f.calls.size(), 1);
    }
    void rpcActionsSnapshotEveryCompletedSubexpression()
    {
        int effects = 0, streamCalls = 0, finishes = 0; QJsonObject received;
        auto stream = std::make_shared<StateSource<QJsonValue>>(QJsonValue(7));
        RpcFixture f(rpcCatalog({
            {QStringLiteral("effect"), [&](const QJsonObject &args, FunctionInvocationContext &) -> FunctionResult { ++effects; return args.value(QStringLiteral("value")); }},
            {QStringLiteral("stream"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { ++streamCalls; return stream; }},
            {QStringLiteral("finish"), [&](const QJsonObject &args, FunctionInvocationContext &) -> FunctionResult { ++finishes; received = args; return QJsonValue{}; }}
        }));
        f.set(QStringLiteral("/value"), 3);
        f.action(call(QStringLiteral("finish"), {{QStringLiteral("aEffect"), call(QStringLiteral("effect"), {{QStringLiteral("value"), rpcPath(QStringLiteral("/value"))}})}, {QStringLiteral("bPath"), rpcPath(QStringLiteral("/value"))}, {QStringLiteral("cStream"), call(QStringLiteral("stream"))}, {QStringLiteral("zRemote"), call(QStringLiteral("remote"))}}));
        QCOMPARE(effects, 1); QCOMPARE(streamCalls, 1); QCOMPARE(finishes, 0); QCOMPARE(f.calls.size(), 1);
        f.set(QStringLiteral("/value"), 100); stream->set(200); f.answer(0, 9);
        QCOMPARE(effects, 1); QCOMPARE(streamCalls, 1); QCOMPARE(finishes, 1);
        QCOMPARE(received.value(QStringLiteral("aEffect")), QJsonValue(3)); QCOMPARE(received.value(QStringLiteral("bPath")), QJsonValue(3)); QCOMPARE(received.value(QStringLiteral("cStream")), QJsonValue(7));
        QCOMPARE(f.surface()->diagnostics().retainedActionBytes, 0); QCOMPARE(f.surface()->subscriptionStats().functions, 0);
    }
    void rpcActionsAreFreshAndMayFinishOutOfOrder()
    {
        RpcFixture f;
        const QJsonObject event{{QStringLiteral("name"), QStringLiteral("event")}, {QStringLiteral("context"), QJsonObject{{QStringLiteral("answer"), call(QStringLiteral("remote"))}}}};
        for (int i = 0; i < 2; ++i) f.surface()->dispatchAction({{QStringLiteral("event"), event}}, QStringLiteral("source"), {}, QStringLiteral("/"), {}, ActivationIntent::UserGesture);
        QCOMPARE(f.calls.size(), 2); QVERIFY(f.id(0) != f.id(1));
        f.answer(1, 2); f.answer(0, 1); QCOMPARE(f.actions.size(), 2);
        QCOMPARE(f.actions[0].toObject().value(QStringLiteral("context")).toObject().value(QStringLiteral("answer")), QJsonValue(2));
        f.action(call(QStringLiteral("remote"))); QCOMPARE(f.calls.size(), 3);
        auto binding = f.bind(call(QStringLiteral("remote"))); QCOMPARE(f.calls.size(), 4); QVERIFY(binding.value().pending);
    }
    void rpcActivationDoesNotSurviveAwait()
    {
        int opens = 0; RpcFixture f;
        f.surface()->hostFunctions().openUrl = [&](const QUrl &) { ++opens; };
        f.action(call(QStringLiteral("openUrl"), {{QStringLiteral("url"), call(QStringLiteral("remote"))}}));
        QCOMPARE(f.calls.size(), 1); f.answer(0, QStringLiteral("https://example.invalid"));
        QCOMPARE(opens, 0); QCOMPARE(f.errors.size(), 1); QCOMPARE(f.errors.last().toObject().value(QStringLiteral("code")), QJsonValue(QStringLiteral("EXPRESSION_ERROR")));
        {   // Nor can the answer borrow a later gesture.
            f.action(call(QStringLiteral("openUrl"), {{QStringLiteral("url"), call(QStringLiteral("remote"))}}));
            UserActivationScope laterGesture(true);
            f.answer(1, QStringLiteral("https://example.invalid")); QCOMPARE(opens, 0);
        }
        f.action(call(QStringLiteral("openUrl"), {{QStringLiteral("url"), QStringLiteral("https://example.invalid")}})); QCOMPARE(opens, 1);
        RpcFixture declared(rpcCatalog({}, {{QStringLiteral("confirm"), QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}}}}, {{QStringLiteral("confirm"), QJsonObject{{QStringLiteral("requiresUserActivation"), true}}}}));
        auto passive = declared.bind(call(QStringLiteral("confirm"))); QVERIFY(passive.value().failure); QCOMPARE(declared.calls.size(), 0);
        declared.action(call(QStringLiteral("confirm"), {{QStringLiteral("value"), call(QStringLiteral("remote"))}})); QCOMPARE(declared.calls.size(), 1);
        declared.answer(0, true); QCOMPARE(declared.calls.size(), 1); QCOMPARE(declared.errors.size(), 2);
        declared.action(call(QStringLiteral("confirm"))); QCOMPARE(declared.calls.size(), 2);
    }
    void rpcEventMapOrderUserMessageAndContinuationLifetime()
    {
        RpcFixture f; f.processor->processMessages(update({text(QStringLiteral("root"), QStringLiteral("mounted"))}));
        auto resolver = std::make_unique<NodeResolver>(*f.surface());
        const QJsonObject event{{QStringLiteral("name"), QStringLiteral("send")}, {QStringLiteral("context"), QJsonObject{{QStringLiteral("b"), call(QStringLiteral("second"))}, {QStringLiteral("a"), call(QStringLiteral("first"))}}}, {QStringLiteral("userMessage"), call(QStringLiteral("message"))}};
        f.surface()->dispatchAction({{QStringLiteral("event"), event}}, QStringLiteral("root"), {}, QStringLiteral("/"), {}, ActivationIntent::UserGesture);
        QCOMPARE(f.calls.size(), 1); QCOMPARE(f.calls[0].toObject().value(QStringLiteral("callFunction")).toObject().value(QStringLiteral("@call")), QJsonValue(QStringLiteral("first")));
        QVERIFY(f.surface()->subscriptionStats().functions > 0); resolver.reset();
        f.processor->processMessages(update({text(QStringLiteral("root"), QStringLiteral("replacement"))}));
        f.answer(0, 1); QCOMPARE(f.calls.size(), 2); f.answer(1, 2); QCOMPARE(f.calls.size(), 3); f.answer(2, QStringLiteral("done"));
        QCOMPARE(f.actions.size(), 1); QCOMPARE(f.actions[0].toObject().value(QStringLiteral("context")), QJsonValue(QJsonObject{{QStringLiteral("a"), 1}, {QStringLiteral("b"), 2}}));
        QCOMPARE(f.actions[0].toObject().value(QStringLiteral("userMessage")), QJsonValue(QStringLiteral("done")));
        QCOMPARE(f.surface()->subscriptionStats().functions, 0); QCOMPARE(f.surface()->diagnostics().retainedActionBytes, 0);
    }
    void rpcEventFailureStopsLaterCallsAndInvalidMessageRefuses()
    {
        RpcFixture f; const QJsonObject event{{QStringLiteral("name"), QStringLiteral("send")}, {QStringLiteral("context"), QJsonObject{{QStringLiteral("a"), call(QStringLiteral("first"))}, {QStringLiteral("b"), call(QStringLiteral("second"))}}}};
        f.surface()->dispatchAction({{QStringLiteral("event"), event}}, QStringLiteral("source"), {}, QStringLiteral("/"), {}, ActivationIntent::UserGesture);
        f.fail(0); QCOMPARE(f.calls.size(), 1); QCOMPARE(f.errors.size(), 1); QCOMPARE(f.actions.size(), 0);
        f.surface()->dispatchAction({{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("send")}, {QStringLiteral("userMessage"), call(QStringLiteral("message"))}}}}, QStringLiteral("source"), {}, QStringLiteral("/"), {}, ActivationIntent::UserGesture);
        f.answer(1, 42); QCOMPARE(f.actions.size(), 0); QCOMPARE(f.errors.last().toObject().value(QStringLiteral("code")), QJsonValue(QStringLiteral("INVALID_ACTION")));
        f.surface()->dispatchAction({{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("send")}, {QStringLiteral("context"), QJsonObject{{QStringLiteral("bad"), QJsonObject{{QStringLiteral("@unknown"), 1}}}}}}}}, QStringLiteral("source"), {}, QStringLiteral("/"), {}, ActivationIntent::UserGesture);
        QVERIFY(f.errors.last().toObject().value(QStringLiteral("message")).toString().contains(QStringLiteral("context entry 'bad' is invalid")));
        QCOMPARE(f.surface()->diagnostics().retainedActionBytes, 0);
    }
    void rpcNodeChecksNeverResendOnPress()
    {
        for (int mode = 0; mode < 3; ++mode) {
            RpcFixture f;
            const QJsonObject button{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Button")}, {QStringLiteral("child"), QStringLiteral("label")}, {QStringLiteral("action"), QJsonObject{{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("submit")}}}}}, {QStringLiteral("@checks"), QJsonArray{QJsonObject{{QStringLiteral("condition"), call(QStringLiteral("check"))}}}}};
            f.processor->processMessages(update({button, text(QStringLiteral("label"), QStringLiteral("Submit"))})); NodeResolver resolver(*f.surface());
            QCOMPARE(f.calls.size(), 1);
            if (mode == 0) f.fail(0); else if (mode == 1) f.answer(0, false);
            // Evict settled cache entries while retaining the mounted check.
            if (mode != 2) for (int i = 0; i < 257; ++i) { auto b = f.bind(call(QStringLiteral("evict"), {{QStringLiteral("i"), i}})); f.answer(f.calls.size() - 1, true); }
            const auto sent = f.calls.size();
            resolver.rootNode()->invokeAction(u"action", {}, ActivationIntent::UserGesture);
            QCOMPARE(f.calls.size(), sent); QCOMPARE(f.actions.size(), mode == 2 ? 1 : 0);
            if (mode == 2) continue;
            // Losing the peer must not reopen a refused action.
            f.processor->cancelAgentCalls();
            resolver.rootNode()->invokeAction(u"action", {}, ActivationIntent::UserGesture);
            f.processor->setOutboundListener([&](QJsonObject message) { f.record(message); });
            resolver.rootNode()->invokeAction(u"action", {}, ActivationIntent::UserGesture);
            QCOMPARE(f.calls.size(), sent); QCOMPARE(f.actions.size(), 0);
        }
    }
    void rpcInboundSuccessVoidStreamAndPrivacy()
    {
        auto stream = std::make_shared<StateSource<QJsonValue>>(QJsonValue(8));
        RpcFixture f(rpcCatalog({{QStringLiteral("echo"), rpcEcho}, {QStringLiteral("voidResult"), [](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return QJsonValue(QJsonValue::Undefined); }}, {QStringLiteral("streamResult"), [stream](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return stream; }}, {QStringLiteral("explode"), [](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { throw std::runtime_error("host-private-secret"); }}}, {}, {{QStringLiteral("echo"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("agentOnly")}}}, {QStringLiteral("voidResult"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("rendererOrAgent")}}}, {QStringLiteral("streamResult"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("rendererOrAgent")}}}, {QStringLiteral("explode"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("rendererOrAgent")}}}}));
        f.set(QStringLiteral("/secret"), QStringLiteral("surface-secret"));
        f.processor->processMessages(rpcInbound(QStringLiteral("echo"), {{QStringLiteral("value"), rpcPath(QStringLiteral("/secret"))}}));
        QCOMPARE(f.responses.last().toObject().value(QStringLiteral("value")).toObject().value(QStringLiteral("value")), QJsonValue(QJsonValue::Null));
        f.processor->processMessages(rpcInbound(QStringLiteral("echo"), {{QStringLiteral("value"), rpcPath(QStringLiteral("/secret"))}}, QStringLiteral("s")));
        QCOMPARE(f.responses.last().toObject().value(QStringLiteral("value")).toObject().value(QStringLiteral("value")), QJsonValue(QStringLiteral("surface-secret")));
        f.processor->processMessages(rpcInbound(QStringLiteral("voidResult"))); QVERIFY(f.responses.last().toObject().value(QStringLiteral("value")).isNull());
        f.processor->processMessages(rpcInbound(QStringLiteral("streamResult"))); QCOMPARE(f.responses.last().toObject().value(QStringLiteral("value")), QJsonValue(8)); QCOMPARE(stream->subscriberCount(), 0);
        f.processor->processMessages(rpcInbound(QStringLiteral("explode"))); QCOMPARE(f.responses.last().toObject().value(QStringLiteral("error")).toObject().value(QStringLiteral("message")), QJsonValue(QStringLiteral("An error occurred during function execution.")));
        QCOMPARE(f.responses.size(), 5); QVERIFY(!QJsonDocument(f.outbound).toJson().contains("host-private-secret"));
    }
    void rpcInboundStaticPreflightAndTemplateBoundaryPrecedence()
    {
        int effects = 0;
        RpcFixture f(rpcCatalog({{QStringLiteral("echo"), rpcEcho}, {QStringLiteral("side"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { ++effects; return QJsonValue(1); }}, {QStringLiteral("blocked"), rpcEcho}, {QStringLiteral("render"), [](const QJsonObject &a, FunctionInvocationContext &c) -> FunctionResult { return c.formatString(a.value(QStringLiteral("value"))); }}}, {}, {{QStringLiteral("echo"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("rendererOrAgent")}}}, {QStringLiteral("side"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("rendererOrAgent")}}}, {QStringLiteral("render"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("rendererOrAgent")}}}}));
        f.processor->processMessages(rpcInbound(QStringLiteral("echo"), {{QStringLiteral("a"), call(QStringLiteral("side"))}, {QStringLiteral("z"), call(QStringLiteral("blocked"))}}, QStringLiteral("s")));
        QCOMPARE(effects, 0); QCOMPARE(f.responses.size(), 1); QCOMPARE(f.responses.last().toObject().value(QStringLiteral("error")).toObject().value(QStringLiteral("code")), QJsonValue(QStringLiteral("INVALID_FUNCTION_CALL")));
        f.processor->processMessages(rpcInbound(QStringLiteral("render"), {{QStringLiteral("value"), QStringLiteral("${missing()}${blocked()}")}}, QStringLiteral("s")));
        QCOMPARE(f.responses.last().toObject().value(QStringLiteral("error")).toObject().value(QStringLiteral("code")), QJsonValue(QStringLiteral("INVALID_FUNCTION_CALL")));
        QCOMPARE(f.calls.size(), 0); QCOMPARE(f.errors.size(), 0);
    }
    void rpcInboundCannotRouteOrClaimActivation()
    {
        RpcFixture f(rpcCatalog({{QStringLiteral("echo"), rpcEcho}}, {}, {{QStringLiteral("echo"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("rendererOrAgent")}}}}));
        auto binding = f.bind(call(QStringLiteral("remote"))); f.answer(0, 9);
        f.processor->processMessages(rpcInbound(QStringLiteral("echo"), {{QStringLiteral("v"), call(QStringLiteral("remote"))}}, QStringLiteral("s")));
        QCOMPARE(f.calls.size(), 1); QCOMPARE(f.responses.last().toObject().value(QStringLiteral("error")).toObject().value(QStringLiteral("code")), QJsonValue(QStringLiteral("EXECUTION_ERROR")));
        UserActivationScope gesture(true);
        f.processor->processMessages(rpcInbound(QStringLiteral("openUrl"), {{QStringLiteral("url"), QStringLiteral("https://example.invalid")}}, QStringLiteral("s")));
        QCOMPARE(f.responses.last().toObject().value(QStringLiteral("error")).toObject().value(QStringLiteral("code")), QJsonValue(QStringLiteral("INVALID_FUNCTION_CALL")));
    }
    void rpcInboundMalformedAndDepthReturnRequiredEnvelopes()
    {
        RpcFixture f(rpcCatalog({{QStringLiteral("echo"), rpcEcho}}, {}, {{QStringLiteral("echo"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("rendererOrAgent")}}}}));
        const auto malformed = envelope(QStringLiteral("callRendererFunction"), {{QStringLiteral("functionCallId"), QStringLiteral("malformed")}});
        QVERIFY_THROWS_EXCEPTION(A2uiValidationError, f.processor->processMessages(malformed)); QCOMPARE(f.errors.size(), 1); QCOMPARE(f.errors.last().toObject().value(QStringLiteral("functionCallId")), QJsonValue(QStringLiteral("malformed")));
        QJsonValue deep(1); for (int i = 0; i < 55; ++i) deep = QJsonObject{{QStringLiteral("nested"), deep}};
        f.processor->processMessages(rpcInbound(QStringLiteral("echo"), {{QStringLiteral("v"), deep}}, QStringLiteral("s")));
        QCOMPARE(f.responses.size(), 1); QCOMPARE(f.responses.last().toObject().value(QStringLiteral("error")).toObject().value(QStringLiteral("code")), QJsonValue(QStringLiteral("EXECUTION_ERROR")));
        auto unknown = rpcInbound(QStringLiteral("echo")); auto body = unknown.value(QStringLiteral("callRendererFunction")).toObject(); auto function = body.value(QStringLiteral("callFunction")).toObject(); function.insert(QStringLiteral("catalogId"), QStringLiteral("missing")); body.insert(QStringLiteral("callFunction"), function); unknown.insert(QStringLiteral("callRendererFunction"), body);
        f.processor->processMessages(unknown); QCOMPARE(f.responses.last().toObject().value(QStringLiteral("error")).toObject().value(QStringLiteral("code")), QJsonValue(QStringLiteral("INVALID_FUNCTION_CALL")));
    }
    void rpcInboundBadResultsAndListenerReplacement()
    {
        MessageProcessor *processor = nullptr; QJsonArray newPeer;
        RpcFixture f(rpcCatalog({{QStringLiteral("oversized"), [](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return QJsonValue(QString(limits::RpcAnswerBytes + 1, QLatin1Char('x'))); }}, {QStringLiteral("invalidUnicode"), [](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return QJsonValue(QString(QChar(0xd800))); }}, {QStringLiteral("replace"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { processor->setOutboundListener([&](QJsonObject e) { newPeer.append(e); }); return QJsonValue(1); }}}, {}, {{QStringLiteral("oversized"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("agentOnly")}}}, {QStringLiteral("invalidUnicode"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("agentOnly")}}}, {QStringLiteral("replace"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("agentOnly")}}}})); processor = f.processor.get();
        f.processor->processMessages(rpcInbound(QStringLiteral("oversized"))); f.processor->processMessages(rpcInbound(QStringLiteral("invalidUnicode")));
        QCOMPARE(f.responses.size(), 2); for (const auto &response : f.responses) QCOMPARE(response.toObject().value(QStringLiteral("error")).toObject().value(QStringLiteral("code")), QJsonValue(QStringLiteral("EXECUTION_ERROR")));
        f.processor->processMessages(rpcInbound(QStringLiteral("replace"))); QCOMPARE(f.responses.size(), 2); QCOMPARE(newPeer.size(), 0);
    }
    void rpcOrderingReentrantRepliesAndDrainBound()
    {
        RpcFixture f(rpcCatalog({{QStringLiteral("echo"), rpcEcho}}, {}, {{QStringLiteral("echo"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("agentOnly")}}}}));
        f.processor->processMessages(QJsonArray{envelope(QStringLiteral("updateDataModel"), {{QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("path"), QStringLiteral("/value")}, {QStringLiteral("value"), 5}}), rpcInbound(QStringLiteral("echo"), {{QStringLiteral("v"), rpcPath(QStringLiteral("/value"))}}, QStringLiteral("s"))});
        QCOMPARE(f.responses.last().toObject().value(QStringLiteral("value")).toObject().value(QStringLiteral("v")), QJsonValue(5));
        int depth = 0, peak = 0, answers = 0; std::vector<RpcHandle> handles;
        f.processor->setOutboundListener([&](QJsonObject e) {
            ++depth; peak = qMax(peak, depth); f.record(e);
            const auto body = e.value(QStringLiteral("callAgentFunction")).toObject();
            if (!body.isEmpty()) { ++answers; f.reply(body.value(QStringLiteral("functionCallId")).toString(), {{QStringLiteral("value"), 1}}); }
            --depth;
        });
        std::function<void(RpcResult)> complete;
        QString terminal; int completed = 0;
        complete = [&](RpcResult result) {
            if (result.error) { terminal = result.error->code; return; }
            if (++completed < 1000) handles.push_back(f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), complete));
        };
        handles.push_back(f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), complete));
        QCOMPARE(peak, 1); QVERIFY(answers > 1); QVERIFY(answers <= limits::DrainWaves); QVERIFY(completed < 1000);
        int turns = 0;
        while (completed < 1000 && turns++ < 100) {
            const auto before = answers; f.clock.advance(0);
            QVERIFY(answers - before <= limits::DrainWaves);
        }
        QCOMPARE(completed, 1000); QCOMPARE(answers, 1000); QVERIFY(terminal.isEmpty());
        QCOMPARE(peak, 1); QCOMPARE(f.processor->rpc().pendingCallCount(), 0); QCOMPARE(f.clock.pending(), 0);
    }
    void rpcReentrantRendererResponsesAreIterative()
    {
        int runs = 0, depth = 0, peak = 0;
        RpcFixture f(rpcCatalog({{QStringLiteral("ping"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { ++runs; return QJsonValue(runs); }}}, {}, {{QStringLiteral("ping"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("agentOnly")}}}}));
        f.processor->setOutboundListener([&](QJsonObject e) { ++depth; peak = qMax(peak, depth); validateOutbound(e); if (runs < 1000) f.processor->processMessages(rpcInbound(QStringLiteral("ping"))); --depth; });
        f.processor->processMessages(rpcInbound(QStringLiteral("ping"))); QCOMPARE(peak, 1); QVERIFY(runs > 1); QVERIFY(runs <= limits::DrainWaves + 1);
        int turns = 0;
        while (runs < 1000 && turns++ < 100) { const auto before = runs; f.clock.advance(0); QVERIFY(runs - before <= limits::DrainWaves); }
        QCOMPARE(runs, 1000); QCOMPARE(peak, 1); QCOMPARE(f.processor->rpc().pendingCallCount(), 0); QCOMPARE(f.clock.pending(), 0);
    }
    void rpcPendingCountArgumentAndByteLimits()
    {
        RpcFixture f; std::vector<RpcHandle> handles; std::optional<RpcResult> refused;
        for (int i = 0; i < limits::SurfacePendingAgentCalls; ++i) handles.push_back(f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), [](RpcResult) {}));
        auto extra = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), [&](RpcResult r) { refused = r; });
        QVERIFY(refused && refused->limitExceeded); QCOMPARE(refused->error->code, QStringLiteral("EXPRESSION_ERROR")); QCOMPARE(f.calls.size(), limits::SurfacePendingAgentCalls);
        f.processor->rpc().cancelAgentCalls(); QCOMPARE(f.processor->rpc().pendingRequestBytes(), 0); handles.clear(); refused.reset();
        const QString large(50000, QLatin1Char('x'));
        for (int i = 0; i < 100; ++i) handles.push_back(f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote"), {{QStringLiteral("value"), large}}), [&](RpcResult r) { if (r.error) refused = r; }));
        QVERIFY(refused && refused->limitExceeded); QVERIFY(f.processor->rpc().pendingRequestBytes() <= limits::PendingRequestBytes); QVERIFY(f.processor->rpc().pendingCallCount() < 100);
        f.processor->rpc().cancelAgentCalls(); handles.clear(); refused.reset();
        auto oversized = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote"), {{QStringLiteral("value"), QString(65536, QLatin1Char('x'))}}), [&](RpcResult r) { refused = r; });
        QVERIFY(refused && refused->limitExceeded); QCOMPARE(f.processor->rpc().pendingCallCount(), 0);
    }
    void rpcProcessorWidePendingLimit()
    {
        RpcFixture f; std::vector<RpcHandle> handles;
        for (int i = 0; i < limits::PendingAgentCalls; ++i) {
            const auto id = QStringLiteral("surface-%1").arg(i / limits::SurfacePendingAgentCalls);
            if (!f.processor->model().surface(id)) f.processor->processMessages(envelope(QStringLiteral("createSurface"), {{QStringLiteral("surfaceId"), id}}));
            handles.push_back(f.processor->callAgentFunction(id, rpcQualified(QStringLiteral("remote")), [](RpcResult) {}));
        }
        f.processor->processMessages(envelope(QStringLiteral("createSurface"), {{QStringLiteral("surfaceId"), QStringLiteral("extra")}}));
        QCOMPARE(f.processor->rpc().pendingCallCount(), limits::PendingAgentCalls);
        std::optional<RpcResult> result;
        auto extra = f.processor->callAgentFunction(QStringLiteral("extra"), rpcQualified(QStringLiteral("remote")), [&](RpcResult r) { result = r; });
        QVERIFY(result && result->limitExceeded); f.processor->rpc().cancelAgentCalls(); QCOMPARE(f.processor->rpc().pendingCallCount(), 0); QCOMPARE(f.clock.pending(), 0);
    }
    void rpcWaitingActionCountBytesAndThrowCleanup()
    {
        RpcFixture f;
        for (int i = 0; i < limits::WaitingActions; ++i) f.action(call(QStringLiteral("remote")));
        QCOMPARE(f.calls.size(), limits::WaitingActions); f.action(call(QStringLiteral("remote"))); QCOMPARE(f.calls.size(), limits::WaitingActions); QCOMPARE(f.errors.size(), 1);
        QCOMPARE(f.surface()->subscriptionStats().functions, limits::WaitingActions);
        f.processor->cancelAgentCalls(); QCOMPARE(f.surface()->subscriptionStats().functions, 0); QCOMPARE(f.surface()->diagnostics().retainedActionBytes, 0);
        f.processor->setOutboundListener([&](QJsonObject e) { f.record(e); });
        const auto hugeContext = QJsonObject{{QStringLiteral("a"), QString(900000, QLatin1Char('x'))}, {QStringLiteral("z"), call(QStringLiteral("remote"))}};
        f.surface()->dispatchAction({{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("send")}, {QStringLiteral("context"), hugeContext}}}}, QStringLiteral("source"), {}, QStringLiteral("/"), {}, ActivationIntent::UserGesture);
        QVERIFY(f.surface()->diagnostics().retainedActionBytes <= limits::WaitingActionBytes);
        f.processor->cancelAgentCalls(); QCOMPARE(f.surface()->diagnostics().retainedActionBytes, 0);
        f.processor->setOutboundListener([&](QJsonObject e) { f.record(e); });
        f.surface()->hostFunctions().timestamp = []() -> QString { throw std::runtime_error("clock failed"); };
        f.surface()->dispatchAction({{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("send")}, {QStringLiteral("userMessage"), call(QStringLiteral("message"))}}}}, QStringLiteral("source"), {}, QStringLiteral("/"), {}, ActivationIntent::UserGesture);
        f.answer(f.calls.size() - 1, QStringLiteral("hello"));
        QCOMPARE(f.surface()->diagnostics().retainedActionBytes, 0); QCOMPARE(f.surface()->subscriptionStats().functions, 0); QCOMPARE(f.actions.size(), 0);
    }
    void rpcAnswerCacheEvictionRetentionAndBudgets()
    {
        RpcFixture f; auto original = f.bind(call(QStringLiteral("remote"), {{QStringLiteral("id"), -1}})); f.answer(0, 11);
        for (int i = 0; i < 257; ++i) { auto b = f.bind(call(QStringLiteral("remote"), {{QStringLiteral("id"), i}})); f.answer(f.calls.size() - 1, i); }
        const auto before = f.calls.size(); QCOMPARE(original.value().value, QJsonValue(11));
        const auto cache = detail::SurfaceAccess::lifetime(*f.surface()).lock()->agentCalls; QVERIFY(cache->answers.size() <= size_t(limits::RpcCacheEntries)); QVERIFY(cache->bytes <= limits::RpcCacheBytes);
        auto same = f.bind(call(QStringLiteral("remote"), {{QStringLiteral("id"), -1}})); QCOMPARE(f.calls.size(), before + 1); QVERIFY(same.value().pending);
        for (int i = 0; i < 6; ++i) { auto b = f.bind(call(QStringLiteral("big"), {{QStringLiteral("id"), i}})); f.answer(f.calls.size() - 1, QString(800000, QLatin1Char('x'))); }
        QVERIFY(cache->bytes <= limits::RpcCacheBytes);
        f.processor->cancelAgentCalls(); QCOMPARE(cache->bytes, 0);
        ProcessorOptions limits; limits.limits.maxDataModelBytes = 512; limits.limits.maxEvaluatedTextBytes = 512;
        RpcFixture bounded(Catalog::basic(QStringLiteral("basic")), limits); auto b = bounded.bind(call(QStringLiteral("remote"))); bounded.answer(0, QString(800, QLatin1Char('x')));
        QVERIFY(b.value().failure); QCOMPARE(bounded.errors.size(), 1); QCOMPARE(detail::SurfaceAccess::lifetime(*bounded.surface()).lock()->agentCalls->bytes, 0);
    }
    void rpcAgentErrorTextCannotMasqueradeAsLimit()
    {
        RpcFixture f;
        const auto expression = QJsonObject{{QStringLiteral("a"), call(QStringLiteral("one"))}, {QStringLiteral("b"), call(QStringLiteral("two"))}};
        auto a = f.bind(call(QStringLiteral("first"))); auto b = f.bind(call(QStringLiteral("second")));
        { ReactiveBatch batch(detail::SurfaceAccess::scheduler(*f.surface())); f.fail(0, QStringLiteral("limit exceeded ") + QString(9000, QLatin1Char('x'))); f.fail(1, QStringLiteral("limit exceeded but remote")); }
        QCOMPARE(f.errors.size(), 2); QCOMPARE(f.errors.first().toObject().value(QStringLiteral("message")).toString().size(), limits::RpcErrorMessageUnits);
        Q_UNUSED(expression);
    }
    void rpcNoListenerAndListenerReplacementRejectOldAnswers()
    {
        RpcFixture f; auto first = f.bind(call(QStringLiteral("remote"))); const auto oldId = f.id(0);
        f.processor->setOutboundListener({}); QCOMPARE(f.processor->rpc().pendingCallCount(), 0); QCOMPARE(f.clock.pending(), 0);
        std::optional<RpcResult> failure; auto missing = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), [&](RpcResult r) { failure = r; });
        QVERIFY(failure && failure->error); QCOMPARE(failure->error->code, QStringLiteral("NO_LISTENER"));
        f.processor->setOutboundListener([&](QJsonObject e) { f.record(e); });
        auto second = f.bind(call(QStringLiteral("remote"))); QCOMPARE(f.calls.size(), 2); f.reply(oldId, {{QStringLiteral("value"), 100}}); QVERIFY(second.value().pending);
        f.answer(1, 3); QCOMPARE(second.value().value, QJsonValue(3));
    }
    void rpcDeleteInsideSendCompletionFunctionActionAndTimer()
    {
        for (int phase = 0; phase < 5; ++phase) {
            MessageProcessor *processor = nullptr;
            auto catalog = rpcCatalog({{QStringLiteral("deleteSurface"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { processor->model().deleteSurface(u"s"); return QJsonValue(1); }}}, {}, {{QStringLiteral("deleteSurface"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("agentOnly")}}}});
            RpcFixture f(catalog); processor = f.processor.get(); QPointer<SurfaceModel> surface = f.surface();
            if (phase == 0) {
                f.processor->setOutboundListener([&](QJsonObject e) { f.record(e); if (e.contains(QStringLiteral("callAgentFunction"))) f.processor->model().deleteSurface(u"s"); });
                auto binding = f.bind(call(QStringLiteral("remote")));
            } else if (phase == 1) {
                auto handle = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), [&](RpcResult) { f.processor->model().deleteSurface(u"s"); }); f.answer(0, 1);
            } else if (phase == 2) { f.processor->processMessages(rpcInbound(QStringLiteral("deleteSurface"), {}, QStringLiteral("s"))); QCOMPARE(f.responses.size(), 1); }
            else if (phase == 3) {
                auto listener = f.surface()->actions().subscribe([&](const QJsonObject &) { f.processor->model().deleteSurface(u"s"); });
                f.surface()->dispatchAction({{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("delete")}}}}, QStringLiteral("source"), {}, QStringLiteral("/"), {}, ActivationIntent::UserGesture);
            } else {
                auto handle = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), [&](RpcResult r) { if (r.error) f.processor->model().deleteSurface(u"s"); }); f.clock.advance(30000);
            }
            QVERIFY(!f.surface()); QVERIFY(surface && surface->isDisposed()); QCOMPARE(surface->subscriptionStats().total(), 0); QCOMPARE(surface->diagnostics().evaluatedTextBytes, 0); QCOMPARE(surface->diagnostics().retainedActionBytes, 0); QCOMPARE(f.processor->rpc().pendingCallCount(), 0); QCOMPARE(f.clock.pending(), 0);
        }
    }
    void rpcDeleteInsideAwaitAndProcessorDestruction()
    {
        RpcFixture f; auto binding = f.bind(call(QStringLiteral("remote"))); f.action(call(QStringLiteral("remote")));
        QPointer<SurfaceModel> surface = f.surface(); const auto calls = f.calls;
        f.remove(); QCOMPARE(f.processor->rpc().pendingCallCount(), 0); QCOMPARE(f.clock.pending(), 0); QCOMPARE(f.errors.size(), 0);
        f.reply(calls.first().toObject().value(QStringLiteral("functionCallId")).toString(), {{QStringLiteral("value"), 1}}); QCOMPARE(f.errors.size(), 0); QCOMPARE(surface->subscriptionStats().total(), 0);
        std::unique_ptr<MessageProcessor> doomed; ProcessorOptions options; options.rpcScheduler = f.clock.scheduler();
        auto catalog = rpcCatalog({{QStringLiteral("destroy"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { doomed.reset(); return QJsonValue(1); }}}, {}, {{QStringLiteral("destroy"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("agentOnly")}}}});
        doomed = std::make_unique<MessageProcessor>(QList<Catalog>{catalog}, options); int sent = 0; doomed->setOutboundListener([&](QJsonObject) { ++sent; });
        doomed->processMessages(rpcInbound(QStringLiteral("destroy"))); QVERIFY(!doomed); QCOMPARE(sent, 0);
    }
    void rpcTemplateThousandRowsSettleLinearly()
    {
        const auto run = [&](int count) {
            int localRuns = 0; RpcFixture f(rpcCatalog({{QStringLiteral("local"), [&](const QJsonObject &args, FunctionInvocationContext &) -> FunctionResult { ++localRuns; return args.value(QStringLiteral("v")); }}}));
            QJsonArray rows; for (int i = 0; i < count; ++i) rows.append(i); f.set(QStringLiteral("/rows"), rows);
            const QJsonObject root{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Column")}, {QStringLiteral("children"), QJsonObject{{QStringLiteral("componentId"), QStringLiteral("row")}, {QStringLiteral("path"), QStringLiteral("/rows")}}}};
            f.processor->processMessages(update({root, text(QStringLiteral("row"), call(QStringLiteral("local"), {{QStringLiteral("v"), call(QStringLiteral("remote"))}}))}));
            QElapsedTimer timer; timer.start(); NodeResolver resolver(*f.surface()); const auto mount = timer.nsecsElapsed();
            QCOMPARE(f.calls.size(), 1); QCOMPARE(localRuns, 0); timer.restart(); f.answer(0, QStringLiteral("settled")); const auto settle = timer.nsecsElapsed();
            QCOMPARE(localRuns, count); QCOMPARE(resolver.rootNode()->children()->rowCount(), count);
            for (int i = 0; i < count; ++i) QCOMPARE(resolver.rootNode()->children()->at(i)->props().value(QStringLiteral("text")).value<ResolvedBinding>().value, QJsonValue(QStringLiteral("settled")));
            QCOMPARE(f.calls.size(), 1); QCOMPARE(resolver.diagnostics().lastResolvedNodeCount, count);
            qInfo() << "RPC template rows" << count << "mount ns" << mount << "settle ns" << settle << "local runs" << localRuns;
        };
        run(500); run(1000);
    }
    void rpcD6AgentFailurePreservesEarlierEffects()
    {
        RpcFixture f(rpcCatalog({
            {QStringLiteral("mark"), [](const QJsonObject &, FunctionInvocationContext &c) -> FunctionResult { c.data.set(u"/started", true); return QJsonValue(true); }},
            {QStringLiteral("finish"), [](const QJsonObject &, FunctionInvocationContext &c) -> FunctionResult { c.data.set(u"/finished", true); return QJsonValue(true); }}
        }));
        const auto invocation = call(QStringLiteral("finish"), {{QStringLiteral("steps"), QJsonArray{call(QStringLiteral("mark")), call(QStringLiteral("remote"))}}});
        const QJsonObject button{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Button")}, {QStringLiteral("child"), QStringLiteral("label")}, {QStringLiteral("action"), QJsonObject{{QStringLiteral("functionCall"), invocation}}}};
        f.processor->processMessages(update({button, text(QStringLiteral("label"), QStringLiteral("Still mounted"))})); NodeResolver resolver(*f.surface());
        resolver.rootNode()->invokeAction(u"action", {}, ActivationIntent::UserGesture);
        QCOMPARE(f.surface()->dataModel().get(JsonPointer::parse(u"/started")), QJsonValue(true));
        f.fail(0, QStringLiteral("Action remote failed"));
        QVERIFY(f.surface()->dataModel().get(JsonPointer::parse(u"/finished")).isUndefined());
        QCOMPARE(f.errors.size(), 1); QCOMPARE(f.errors.first().toObject().value(QStringLiteral("functionCallId")), QJsonValue(f.id(0)));
        QVERIFY(resolver.rootNode()); QCOMPARE(resolver.rootNode()->state(), ComponentNode::Resolved);
        QCOMPARE(f.surface()->diagnostics().retainedActionBytes, 0);
    }
    void rpcMissingArrayArgumentAndNonFiniteNumbersRefuse()
    {
        RpcFixture f;
        auto binding = f.bind(call(QStringLiteral("remote"), {{QStringLiteral("values"), QJsonArray{rpcPath(QStringLiteral("/missing"))}}}));
        QVERIFY(binding.value().failure); QCOMPARE(f.calls.size(), 0);
        QVERIFY_THROWS_EXCEPTION(A2uiDataError, jsonNumber(std::numeric_limits<double>::quiet_NaN()));
        QVERIFY_THROWS_EXCEPTION(A2uiDataError, jsonNumber(std::numeric_limits<double>::infinity()));
        auto optional = f.bind(call(QStringLiteral("remote"), {{QStringLiteral("optional"), rpcPath(QStringLiteral("/missing"))}}));
        QCOMPARE(f.calls.size(), 1); QVERIFY(!f.calls.first().toObject().value(QStringLiteral("callFunction")).toObject().value(QStringLiteral("args")).toObject().contains(QStringLiteral("optional")));
    }
    void rpcDefaultTimerRefusesMissingDispatcher()
    {
        bool refused = false;
        std::thread worker([&] { try { auto timer = defaultRpcScheduler()(std::chrono::milliseconds(1), [] {}); } catch (const A2uiStateError &) { refused = true; } });
        worker.join(); QVERIFY(refused);
    }
    void rpcInboundSurfaceDataAndLateCatalogSnapshot()
    {
        auto catalog = rpcCatalog({{QStringLiteral("inspect"), [](const QJsonObject &, FunctionInvocationContext &c) -> FunctionResult {
            const auto before = c.data.get(u"/value"); c.data.set(u"/written", true);
            return QJsonObject{{QStringLiteral("before"), before}, {QStringLiteral("path"), c.data.path().toString()}};
        }}}, {}, {{QStringLiteral("inspect"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("agentOnly")}}}});
        RpcFixture f; f.set(QStringLiteral("/value"), 12);
        auto doc = catalog.api().document(); doc.insert(QStringLiteral("catalogId"), QStringLiteral("late")); doc.insert(QStringLiteral("$id"), QStringLiteral("late"));
        f.processor->addCatalog(Catalog(CatalogApi::fromJson(doc), {{QStringLiteral("inspect"), *catalog.implementation(u"inspect")}}));
        auto request = rpcInbound(QStringLiteral("inspect"), {}, QStringLiteral("s")); auto body = request.value(QStringLiteral("callRendererFunction")).toObject();
        body.insert(QStringLiteral("callFunction"), rpcQualified(QStringLiteral("inspect"), {}, QStringLiteral("late"))); request.insert(QStringLiteral("callRendererFunction"), body);
        f.processor->processMessages(request);
        QCOMPARE(f.responses.size(), 1); QCOMPARE(f.responses.first().toObject().value(QStringLiteral("value")).toObject().value(QStringLiteral("before")), QJsonValue(12));
        QCOMPARE(f.surface()->dataModel().get(JsonPointer::parse(u"/written")), QJsonValue(true));
        QVERIFY(!f.surface()->availableCatalogs().contains(QStringLiteral("late")));
    }
    void rpcPureBindingsKeepLocalFastPath()
    {
        int runs = 0; RpcFixture f(rpcCatalog({{QStringLiteral("local"), [&](const QJsonObject &a, FunctionInvocationContext &) -> FunctionResult { ++runs; return a.value(QStringLiteral("v")); }}}));
        f.set(QStringLiteral("/value"), 1); std::vector<StateSubscription<Evaluation>> bindings;
        QElapsedTimer timer; timer.start();
        for (int i = 0; i < 1000; ++i) bindings.push_back(f.bind(call(QStringLiteral("local"), {{QStringLiteral("v"), rpcPath(QStringLiteral("/value"))}})));
        const auto mount = timer.nsecsElapsed(); QCOMPARE(runs, 1000); timer.restart(); f.set(QStringLiteral("/value"), 2); const auto update = timer.nsecsElapsed();
        QCOMPARE(runs, 2000); QCOMPARE(f.calls.size(), 0); QCOMPARE(f.processor->rpc().pendingCallCount(), 0);
        QVERIFY(detail::SurfaceAccess::lifetime(*f.surface()).lock()->agentCalls->entries.empty());
        for (const auto &binding : bindings) { QCOMPARE(binding.value().value, QJsonValue(2)); QVERIFY(binding.value().agentCalls.empty()); QVERIFY(binding.value().agentStreams.empty()); }
        qInfo() << "1000 pure local bindings mount ns" << mount << "update ns" << update;
    }
    void rpcHostNestedEvaluationKeepsAgentBoundary()
    {
        int opens = 0;
        RpcFixture f(rpcCatalog({{QStringLiteral("nested"), [](const QJsonObject &, FunctionInvocationContext &c) -> FunctionResult {
            c.data.resolveDynamicValue(rpcQualified(QStringLiteral("openUrl"), {{QStringLiteral("url"), QStringLiteral("https://example.invalid")}}), {EvaluationUse::Action, Caller::Renderer, true});
            return QJsonValue(QStringLiteral("ignored failure"));
        }}}, {}, {{QStringLiteral("nested"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("agentOnly")}}}}));
        f.surface()->hostFunctions().openUrl = [&](const QUrl &) { ++opens; };
        UserActivationScope gesture(true);
        f.processor->processMessages(rpcInbound(QStringLiteral("nested"), {}, QStringLiteral("s")));
        QCOMPARE(opens, 0); QCOMPARE(f.responses.size(), 1);
        QCOMPARE(f.responses.first().toObject().value(QStringLiteral("error")).toObject().value(QStringLiteral("code")), QJsonValue(QStringLiteral("INVALID_FUNCTION_CALL")));
    }
    void rpcDirectCallAfterSurfaceDisposalIsCancelled()
    {
        RpcFixture f; std::optional<RpcResult> cancelled;
        auto pending = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), [&](RpcResult r) { cancelled = r; });
        f.surface()->dispose(); QVERIFY(cancelled && cancelled->error); QCOMPARE(cancelled->error->code, QStringLiteral("CANCELLED"));
        std::optional<RpcResult> result;
        auto handle = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), [&](RpcResult r) { result = r; });
        QVERIFY(result && result->error); QCOMPARE(result->error->code, QStringLiteral("CANCELLED")); QCOMPARE(f.calls.size(), 1); QCOMPARE(f.clock.pending(), 0);
    }
    void rpcOutboundSchemaUsesCatalogPlaceholderStrictly()
    {
        const auto request = envelope(QStringLiteral("callAgentFunction"), {{QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("functionCallId"), QStringLiteral("id")}, {QStringLiteral("callFunction"), rpcQualified(QStringLiteral("customUndeclared"), {{QStringLiteral("value"), 1}})}});
        validateOutbound(request);
        auto malformed = request; auto body = malformed.value(QStringLiteral("callAgentFunction")).toObject(); auto function = body.value(QStringLiteral("callFunction")).toObject();
        function.insert(QStringLiteral("unknown"), true); body.insert(QStringLiteral("callFunction"), function); malformed.insert(QStringLiteral("callAgentFunction"), body);
        QVERIFY_THROWS_EXCEPTION(A2uiStateError, validateOutbound(malformed));
        function.remove(QStringLiteral("unknown")); function.insert(QStringLiteral("args"), QStringLiteral("not-object")); body.insert(QStringLiteral("callFunction"), function); malformed.insert(QStringLiteral("callAgentFunction"), body);
        QVERIFY_THROWS_EXCEPTION(A2uiStateError, validateOutbound(malformed));
        function.insert(QStringLiteral("args"), QJsonObject{{QStringLiteral("not-an-identifier"), 1}}); body.insert(QStringLiteral("callFunction"), function); malformed.insert(QStringLiteral("callAgentFunction"), body);
        QVERIFY_THROWS_EXCEPTION(A2uiStateError, validateOutbound(malformed));
        QVERIFY_THROWS_EXCEPTION(A2uiStateError, validateOutbound(envelope(QStringLiteral("rendererFunctionResponse"), {{QStringLiteral("functionCallId"), QStringLiteral("id")}, {QStringLiteral("value"), 1}, {QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), QStringLiteral("EXECUTION_ERROR")}, {QStringLiteral("message"), QStringLiteral("bad")}}}})));
    }
    void rpcQtTimerZeroDelayDisposalIntegration()
    {
        // Backend integration only: zero-delay delivery uses no wall-clock
        // wait. All timeout-policy tests above use the injected fake clock.
        ProcessorOptions options; options.rpcScheduler = defaultRpcScheduler(); options.defaultRpcTimeout = std::chrono::milliseconds(0);
        auto processor = std::make_unique<MessageProcessor>(QList<Catalog>{Catalog::basic(QStringLiteral("basic"))}, options);
        processor->setOutboundListener([](QJsonObject e) { validateOutbound(e); }); processor->processMessages(create());
        int completed = 0;
        auto handle = processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), [&](RpcResult r) {
            if (r.error && r.error->code == QLatin1String("TIMEOUT")) { ++completed; processor.reset(); }
        });
        QCoreApplication::processEvents(); QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(!processor); QCOMPARE(completed, 1);
        QCoreApplication::processEvents(); QCOMPARE(completed, 1);
    }
    void rpcResponseValueDepthFiftyIsIndependentOfFraming()
    {
        RpcFixture f; QJsonValue fifty(1); for (int i = 0; i < 50; ++i) fifty = QJsonArray{fifty};
        auto binding = f.bind(call(QStringLiteral("remote"))); f.answer(0, fifty);
        QVERIFY(!binding.value().failure); QCOMPARE(binding.value().value, fifty);
        auto refused = f.bind(call(QStringLiteral("second"))); f.answer(1, QJsonArray{fifty});
        QVERIFY(refused.value().failure); QCOMPARE(f.errors.size(), 1);
    }
    void rpcLocalStreamAndAgentStatusHaveSeparateSubscriptions()
    {
        auto stream = std::make_shared<StateSource<QJsonValue>>(QJsonValue(1));
        RpcFixture f(rpcCatalog({{QStringLiteral("stream"), [stream](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return stream; }}, {QStringLiteral("echo"), rpcEcho}}));
        auto binding = f.bind(call(QStringLiteral("echo"), {{QStringLiteral("a"), call(QStringLiteral("stream"))}, {QStringLiteral("b"), call(QStringLiteral("remote"))}}));
        QCOMPARE(binding.value().streams.size(), 1); QCOMPARE(binding.value().agentStreams.size(), 1); QCOMPARE(f.surface()->subscriptionStats().functions, 2);
        f.answer(0, 4); QCOMPARE(binding.value().agentStreams.size(), 0); QCOMPARE(binding.value().value.toObject().value(QStringLiteral("a")), QJsonValue(1));
        stream->set(2); QCOMPARE(binding.value().value.toObject().value(QStringLiteral("a")), QJsonValue(2)); QCOMPARE(binding.value().value.toObject().value(QStringLiteral("b")), QJsonValue(4));
        QCOMPARE(f.calls.size(), 1); binding.handle.reset(); QCOMPARE(stream->subscriberCount(), 0);
    }
    void rpcPeerChangesRetainMountedChargesUntilDisposal()
    {
        RpcFixture f; auto binding = f.bind(call(QStringLiteral("remote"))); f.answer(0, QJsonArray{1, 2, 3});
        const auto snapshot = binding.value(); QPointer<SurfaceModel> surface = f.surface();
        QVERIFY(surface->dataModel().diagnostics().retainedExternalBytes > 0);
        for (int i = 0; i < 3; ++i) f.processor->setOutboundListener([&](QJsonObject e) { f.record(e); });
        QVERIFY(surface->dataModel().diagnostics().retainedExternalBytes > 0);
        QCOMPARE(binding.value().value, QJsonValue(QJsonArray{1, 2, 3}));
        f.remove(); QCOMPARE(surface->dataModel().diagnostics().retainedExternalBytes, 0); QCOMPARE(surface->diagnostics().evaluatedTextBytes, 0);
        QCOMPARE(snapshot.value, QJsonValue(QJsonArray{1, 2, 3})); // host-owned value snapshot
    }
    void rpcPeerReplacementCancelsQueuedRawAnswer()
    {
        RpcFixture f; std::optional<RpcResult> result; QJsonArray nextPeer;
        f.processor->setOutboundListener([&](QJsonObject message) {
            f.record(message);
            const auto request = message.value(QStringLiteral("callAgentFunction")).toObject();
            if (!request.isEmpty()) {
                f.reply(request.value(QStringLiteral("functionCallId")).toString(), {{QStringLiteral("value"), 7}});
                f.processor->setOutboundListener([&](QJsonObject next) { nextPeer.append(next); });
                QCOMPARE(f.processor->rpc().pendingCallCount(), 0);
            }
        });
        auto handle = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), [&](RpcResult r) { result = r; });
        QVERIFY(result && result->error); QCOMPARE(result->error->code, QStringLiteral("CANCELLED"));
        QCOMPARE(nextPeer.size(), 0); QCOMPARE(f.clock.pending(), 0); f.answer(0, 100); QCOMPARE(result->error->code, QStringLiteral("CANCELLED"));
        f.processor->setOutboundListener([&](QJsonObject message) {
            f.record(message);
            if (message.contains(QStringLiteral("callAgentFunction"))) f.processor->setOutboundListener([&](QJsonObject next) { nextPeer.append(next); });
        });
        f.action(call(QStringLiteral("remote"))); QCOMPARE(f.surface()->diagnostics().retainedActionBytes, 0);
        QCOMPARE(f.surface()->subscriptionStats().functions, 0); QCOMPARE(nextPeer.size(), 0);
        f.processor->setOutboundListener([&](QJsonObject message) {
            f.record(message);
            if (message.contains(QStringLiteral("callAgentFunction"))) f.processor->setOutboundListener([&](QJsonObject next) { nextPeer.append(next); });
        });
        const auto before = f.calls.size(); auto binding = f.bind(call(QStringLiteral("remote")));
        QCOMPARE(f.calls.size(), before + 1); QCOMPARE(nextPeer.size(), 0); binding.handle.reset();
        QCOMPARE(f.surface()->subscriptionStats().functions, 0);
    }
    void rpcYieldPreservesActionsAndErrors()
    {
        RpcFixture f; int messages = 0, actions = 0, errors = 0, depth = 0, peak = 0;
        f.processor->setOutboundListener([&](QJsonObject message) {
            ++depth; peak = qMax(peak, depth); validateOutbound(message); ++messages;
            actions += message.contains(QStringLiteral("action")); errors += message.contains(QStringLiteral("error"));
            if (messages < 1000) {
                if (messages % 2) f.surface()->report({QStringLiteral("ExpressionError"), QStringLiteral("EXPRESSION_ERROR"), QStringLiteral("expected"), {}, {}, {}, {}});
                else f.surface()->dispatchAction({{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("next")}}}}, QStringLiteral("source"));
            }
            --depth;
        });
        // Start from the RPC queue: an action published inside another action's
        // publication is bounded by the reactive scheduler instead.
        auto first = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), [](RpcResult) {});
        QVERIFY(messages > 0 && messages <= limits::DrainWaves); int turns = 0;
        while (messages < 1000 && turns++ < 100) { const auto before = messages; f.clock.advance(0); QVERIFY(messages - before <= limits::DrainWaves); }
        first.reset();
        QCOMPARE(messages, 1000); QCOMPARE(actions, 499); QCOMPARE(errors, 500); QCOMPARE(peak, 1); QCOMPARE(f.clock.pending(), 0);
    }
    void rpcEndlessDeliveryYieldsAndDisposeStops()
    {
        ProcessorOptions options; options.validationConfig.reset();
        MessageProcessor processor({Catalog::basic(QStringLiteral("basic"))}, options);
        processor.processMessages(create());
        int sent = 0, depth = 0, peak = 0, completions = 0;
        std::vector<RpcHandle> handles;
        processor.setOutboundListener([&](QJsonObject envelope) {
            ++depth; peak = qMax(peak, depth); validateOutbound(envelope);
            const auto request = envelope.value(QStringLiteral("callAgentFunction")).toObject();
            if (!request.isEmpty()) {
                ++sent;
                processor.processMessages(::envelope(QStringLiteral("agentFunctionResponse"), {{QStringLiteral("functionCallId"), request.value(QStringLiteral("functionCallId"))}, {QStringLiteral("value"), 1}}));
            }
            --depth;
        });
        std::function<void(RpcResult)> next;
        next = [&](RpcResult result) { if (!result.error) { ++completions; handles.push_back(processor.callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), next)); } };
        handles.push_back(processor.callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), next));
        QVERIFY(sent > 0 && sent <= limits::DrainWaves); QCOMPARE(peak, 1);
        bool heartbeat = false;
        QTimer::singleShot(0, [&] { heartbeat = true; processor.dispose(); });
        for (int turn = 0; turn < 10 && !heartbeat; ++turn) QCoreApplication::processEvents();
        QVERIFY(heartbeat); const auto stopped = sent;
        for (int turn = 0; turn < 3; ++turn) QCoreApplication::processEvents();
        QCOMPARE(sent, stopped); QVERIFY(completions > 0); QCOMPARE(peak, 1);
        QCOMPARE(processor.rpc().pendingCallCount(), 0); QCOMPARE(processor.rpc().pendingRequestBytes(), 0);
    }
    void rpcReentrantProcessingIsSynchronousAndThrows()
    {
        MessageProcessor *processor = nullptr; bool ran = false;
        RpcFixture f(rpcCatalog({{QStringLiteral("host"), [&](const QJsonObject &, FunctionInvocationContext &context) -> FunctionResult {
            processor->processMessages(envelope(QStringLiteral("updateDataModel"), {{QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("path"), QStringLiteral("/fresh")}, {QStringLiteral("value"), 7}}));
            ran = context.data.get(u"/fresh") == QJsonValue(7);
            bool threw = false;
            try { processor->processMessages(create()); } // Already exists.
            catch (const A2uiIntegrityError &) { threw = true; }
            return QJsonValue(threw);
        }}}, {}, {{QStringLiteral("host"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("agentOnly")}}}}));
        processor = f.processor.get();
        f.processor->processMessages(rpcInbound(QStringLiteral("host"), {}, QStringLiteral("s"))); QVERIFY(ran);
        QCOMPARE(f.responses.last().toObject().value(QStringLiteral("value")), QJsonValue(true));
        bool listenerRan = false;
        f.processor->setOutboundListener([&](QJsonObject message) {
            if (!message.contains(QStringLiteral("callAgentFunction"))) return;
            f.set(QStringLiteral("/fresh"), 9); QCOMPARE(f.surface()->dataModel().get(JsonPointer::parse(u"/fresh")), QJsonValue(9));
            QVERIFY_THROWS_EXCEPTION(A2uiIntegrityError, f.processor->processMessages(create()));
            listenerRan = true;
        });
        auto h = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), [](RpcResult) {}); QVERIFY(listenerRan);
    }
    void rpcMixedChecksRefreshLocalAtPressTime()
    {
        bool local = false; int evaluations = 0;
        RpcFixture f(rpcCatalog({{QStringLiteral("localCheck"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { ++evaluations; return QJsonValue(local); }}}));
        const QJsonObject button{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Button")}, {QStringLiteral("child"), QStringLiteral("label")}, {QStringLiteral("action"), QJsonObject{{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("go")}}}}}, {QStringLiteral("@checks"), QJsonArray{QJsonObject{{QStringLiteral("condition"), call(QStringLiteral("localCheck"))}}, QJsonObject{{QStringLiteral("condition"), call(QStringLiteral("remoteCheck"))}}}}};
        f.processor->processMessages(update({button, text(QStringLiteral("label"), QStringLiteral("Go"))}));
        NodeResolver resolver(*f.surface()); QCOMPARE(f.calls.size(), 1);
        f.answer(0, true); const auto before = evaluations;
        local = true; resolver.rootNode()->invokeAction(u"action"); QCOMPARE(f.actions.size(), 1); QVERIFY(evaluations > before);
        local = false; resolver.rootNode()->invokeAction(u"action"); QCOMPARE(f.actions.size(), 1); QCOMPARE(f.calls.size(), 1);
    }
    void rpcPureActionsKeepLargeAndDeepModelValues()
    {
        for (const bool deep : {false, true}) {
            RpcFixture f; QJsonValue value = QString(900000, QLatin1Char('x'));
            if (deep) { value = 1; for (int i = 0; i < 45; ++i) value = QJsonArray{value}; }
            f.surface()->dataModel().set(JsonPointer::parse(u"/value"), value);
            const auto external = f.surface()->dataModel().diagnostics().retainedExternalBytes;
            f.surface()->dispatchAction({{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("large")}, {QStringLiteral("context"), QJsonObject{{QStringLiteral("value"), rpcPath(QStringLiteral("/value"))}}}}}}, QStringLiteral("source"));
            QCOMPARE(f.errors.size(), 0); QCOMPARE(f.actions.size(), 1);
            QCOMPARE(f.actions[0].toObject().value(QStringLiteral("context")).toObject().value(QStringLiteral("value")), value);
            QCOMPARE(f.surface()->diagnostics().retainedActionBytes, 0); QCOMPARE(f.surface()->dataModel().diagnostics().retainedExternalBytes, external);
            QCOMPARE(f.calls.size(), 0); QCOMPARE(f.surface()->subscriptionStats().functions, 0);
            for (int i = 0; i < limits::WaitingActions; ++i) f.action(call(QStringLiteral("remote")));
            QCOMPARE(f.calls.size(), limits::WaitingActions);
            const auto charged = f.surface()->diagnostics().retainedActionBytes;
            f.surface()->dispatchAction({{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("still-local")}, {QStringLiteral("context"), QJsonObject{{QStringLiteral("value"), rpcPath(QStringLiteral("/value"))}}}}}}, QStringLiteral("source"));
            QCOMPARE(f.errors.size(), 0); QCOMPARE(f.actions.size(), 2); QCOMPARE(f.surface()->diagnostics().retainedActionBytes, charged);
            f.processor->cancelAgentCalls(); QCOMPARE(f.surface()->subscriptionStats().functions, 0);
        }
    }
    void rpcActionIgnoresSettledAndPendingBindingCalls()
    {
        RpcFixture f;
        auto settled = f.bind(call(QStringLiteral("remote"))); f.answer(0, 1);
        f.action(call(QStringLiteral("remote"))); QCOMPARE(f.calls.size(), 2);
        auto pending = f.bind(call(QStringLiteral("waiting"))); QCOMPARE(f.calls.size(), 3);
        f.action(call(QStringLiteral("waiting"))); QCOMPARE(f.calls.size(), 4);
        // The action's answers are not shared with bindings either.
        f.answer(1, 99); f.answer(3, 99);
        QCOMPARE(settled.value().value, QJsonValue(1)); QVERIFY(pending.value().pending);
        auto later = f.bind(call(QStringLiteral("remote"))); QCOMPARE(later.value().value, QJsonValue(1)); QCOMPARE(f.calls.size(), 4);
    }
    void rpcYieldTimerInsideNestedEventLoop()
    {
        // The zero-delay continuation fires while a delivery is still running.
        RpcFixture f; int sent = 0; bool nested = false;
        std::vector<RpcHandle> handles;
        f.processor->setOutboundListener([&](QJsonObject message) {
            const auto request = message.value(QStringLiteral("callAgentFunction")).toObject();
            if (request.isEmpty()) return;
            ++sent;
            if (nested) { nested = false; f.clock.advance(0); }
            f.reply(request.value(QStringLiteral("functionCallId")).toString(), {{QStringLiteral("value"), 1}});
        });
        std::function<void(RpcResult)> next;
        next = [&](RpcResult r) { if (!r.error && sent < 400) handles.push_back(f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), next)); };
        handles.push_back(f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), next));
        const auto first = sent; QVERIFY(first > 0 && first < 400);
        nested = true;
        for (int i = 0; i < 100 && sent < 400; ++i) f.clock.advance(0);
        QCOMPARE(sent, 400);
        bool ran = false;
        auto after = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), [&](RpcResult) { ran = true; });
        for (int i = 0; i < 5 && !ran; ++i) f.clock.advance(0);
        QVERIFY(ran); QCOMPARE(f.processor->rpc().pendingCallCount(), 0);
    }
    void rpcYieldTimerWhileEvaluationHoldsDelivery()
    {
        // A local function runs the event loop in the middle of an evaluation
        // that has already queued a call, while a continuation is scheduled.
        RpcFixture *fixture = nullptr; bool fire = false;
        RpcFixture f(rpcCatalog({{QStringLiteral("spin"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { if (std::exchange(fire, false)) fixture->clock.advance(0); return QJsonValue(1); }}}));
        fixture = &f; int sent = 0; std::vector<RpcHandle> handles; std::function<void(RpcResult)> next;
        f.processor->setOutboundListener([&](QJsonObject message) {
            const auto request = message.value(QStringLiteral("callAgentFunction")).toObject();
            if (request.isEmpty()) return;
            ++sent; f.reply(request.value(QStringLiteral("functionCallId")).toString(), {{QStringLiteral("value"), 1}});
        });
        next = [&](RpcResult r) { if (!r.error && sent < 150) handles.push_back(f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), next)); };
        handles.push_back(f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), next));
        QVERIFY(sent < 150);
        fire = true;
        auto binding = f.bind(QJsonObject{{QStringLiteral("a"), call(QStringLiteral("agent"))}, {QStringLiteral("b"), call(QStringLiteral("spin"))}});
        QVERIFY(!fire);
        for (int i = 0; i < 10; ++i) f.clock.advance(0);
        QCOMPARE(sent, 150); QCOMPARE(f.processor->rpc().pendingCallCount(), 0);
        QVERIFY(!binding.value().pending); // Its call is one of the 150.
    }
    void rpcCancelKeepsCallerAndDropsCache()
    {
        RpcFixture f; auto binding = f.bind(call(QStringLiteral("remote"))); f.answer(0, 3);
        auto pending = f.bind(call(QStringLiteral("pending"))); QCOMPARE(f.calls.size(), 2);
        const auto old = f.id(1); f.processor->cancelAgentCalls(); QCOMPARE(f.processor->rpc().pendingCallCount(), 0);
        auto fresh = f.bind(call(QStringLiteral("remote"))); QCOMPARE(f.calls.size(), 3); QVERIFY(fresh.value().pending);
        f.reply(old, {{QStringLiteral("value"), 999}}); QVERIFY(fresh.value().pending);
        f.answer(2, 8); QCOMPARE(fresh.value().value, QJsonValue(8)); QCOMPARE(binding.value().value, QJsonValue(3));
        binding.handle.reset(); pending.handle.reset(); fresh.handle.reset(); f.remove(); QCOMPARE(f.clock.pending(), 0);
    }
    void rpcRendererHostExceptionsAreLocalWarnings()
    {
        RpcFixture f(rpcCatalog({{QStringLiteral("privateFailure"), [](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { throw std::runtime_error("private-host-detail"); }}}));
        QJsonArray warnings;
        auto warning = f.surface()->warnings().subscribe([&](const A2uiErrorInfo &info) { warnings.append(info.message); });
        auto binding = f.bind(call(QStringLiteral("privateFailure")));
        auto check = f.bind(call(QStringLiteral("privateFailure")), EvaluationUse::Check);
        f.action(call(QStringLiteral("privateFailure")));
        QCOMPARE(warnings.size(), 3); QCOMPARE(f.errors.size(), 3);
        for (const auto &value : warnings) QCOMPARE(value, QJsonValue(QStringLiteral("private-host-detail")));
        for (const auto &value : f.errors) QCOMPARE(value.toObject().value(QStringLiteral("message")), QJsonValue(QStringLiteral("An error occurred during function execution.")));
        const auto before = f.outbound.size();
        detail::SurfaceAccess::warnings(*f.surface()).publish({QStringLiteral("Error"), QStringLiteral("EXECUTION_ERROR"), QStringLiteral("warning-only-secret"), {}, {}, {}, {}});
        QCOMPARE(f.outbound.size(), before);
        for (const auto &sent : f.outbound) QVERIFY(!QJsonDocument(sent.toObject()).toJson().contains("private-host-detail"));
    }
    void rpcParserCountsRpcPayloadNodes()
    {
        QJsonArray huge; for (int i = 0; i < 200001; ++i) huge.append(1);
        QVERIFY_THROWS_EXCEPTION(A2uiRecursionError, parseAll(rpcInbound(QStringLiteral("echo"), {{QStringLiteral("payload"), huge}})));
        QVERIFY_THROWS_EXCEPTION(A2uiRecursionError, parseAll(envelope(QStringLiteral("agentFunctionResponse"), {{QStringLiteral("functionCallId"), QStringLiteral("pending")}, {QStringLiteral("value"), huge}})));
        RpcFixture f(rpcCatalog({{QStringLiteral("echo"), rpcEcho}}, {}, {{QStringLiteral("echo"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("agentOnly")}}}}));
        QJsonValue deep(1); for (int i = 0; i < 60; ++i) deep = QJsonArray{deep};
        f.processor->processMessages(rpcInbound(QStringLiteral("echo"), {{QStringLiteral("value"), deep}}));
        QCOMPARE(f.responses.size(), 1); QCOMPARE(f.responses[0].toObject().value(QStringLiteral("error")).toObject().value(QStringLiteral("code")), QJsonValue(QStringLiteral("EXECUTION_ERROR")));
    }
    void rpcFixedSeedLifecycleRandomized()
    {
        RpcFixture f; std::mt19937 random(0xA2B17001); std::vector<StateSubscription<Evaluation>> bindings; std::vector<RpcHandle> handles; std::vector<QPointer<SurfaceModel>> removed;
        for (int step = 0; step < 1000; ++step) {
            if (!f.surface()) f.processor->processMessages(create());
            switch (random() % 7) {
            case 0: bindings.push_back(f.bind(call(QStringLiteral("remote"), {{QStringLiteral("id"), int(random() % 16)}, {QStringLiteral("path"), rpcPath(QStringLiteral("/value"))}}))); break;
            case 1: if (!f.calls.isEmpty()) f.answer(random() % f.calls.size(), int(random() % 100)); break;
            case 2: f.processor->rpc().cancelSurfaceCalls(u"s"); break;
            case 3: f.set(QStringLiteral("/value"), int(random() % 100)); break;
            case 4: removed.push_back(f.surface()); f.remove(); bindings.clear(); handles.clear(); break;
            case 5: f.action(call(QStringLiteral("remote"), {{QStringLiteral("id"), step}})); break;
            case 6: handles.push_back(f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("direct")), [](RpcResult) {})); if (handles.size() > 20) handles.erase(handles.begin()); break;
            }
            QVERIFY(f.processor->rpc().pendingCallCount() <= limits::PendingAgentCalls); QVERIFY(f.processor->rpc().pendingRequestBytes() <= limits::PendingRequestBytes);
        }
        if (f.surface()) removed.push_back(f.surface());
        f.processor->dispose();
        bindings.clear();
        handles.clear();
        QCOMPARE(f.processor->rpc().pendingCallCount(), 0); QCOMPARE(f.processor->rpc().pendingRequestBytes(), 0); QCOMPARE(f.clock.pending(), 0);
        for (const auto &surface : removed) if (surface) { QCOMPARE(surface->subscriptionStats().total(), 0); QCOMPARE(surface->diagnostics().evaluatedTextBytes, 0); QCOMPARE(surface->diagnostics().retainedActionBytes, 0); QCOMPARE(surface->dataModel().diagnostics().accountedBytes, 0); QCOMPARE(surface->dataModel().diagnostics().retainedExternalBytes, 0); }
        qInfo() << "RPC randomized lifecycle seed 0xA2B17001, 1000 operations";
    }
    void publishedExamplesAccepted() {
        QDir dir(QStringLiteral(A2UI_EXAMPLES));
        const auto files = dir.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
        QCOMPARE(files.size(), 43);
        int messages = 0;
        for (const auto &name : files) {
            QFile file(dir.filePath(name)); QVERIFY(file.open(QIODevice::ReadOnly));
            const auto sample = QJsonDocument::fromJson(file.readAll()).object();
            const auto input = sample.value(QStringLiteral("messages")); QVERIFY(input.isArray()); messages += input.toArray().size();
            ProcessorOptions streaming; streaming.validationConfig = ValidationConfig{true, true, true, false, {}};
            MessageProcessor processor({Catalog::basic()}, streaming);
            try {
                processor.processMessages(input);
                for (const auto &id : processor.model().surfaceIds()) processor.model().surface(id)->resolvedComponents();
            } catch (const A2uiError &e) { QFAIL(qPrintable(name + QStringLiteral(": ") + e.info().message)); }
        }
        QCOMPARE(messages, 126);
    }
    void deterministicMutations() {
        QDir dir(QStringLiteral(A2UI_EXAMPLES)); const auto files = dir.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
        QVERIFY(!files.isEmpty()); QList<QByteArray> examples;
        for (const auto &name : files) { QFile f(dir.filePath(name)); QVERIFY(f.open(QIODevice::ReadOnly)); const auto doc = QJsonDocument::fromJson(f.readAll()); const auto messages = doc.object().value(QStringLiteral("messages")); QVERIFY(messages.isArray()); examples.append(QJsonDocument(messages.toArray()).toJson(QJsonDocument::Compact)); }
        const auto basic = Catalog::basic(); std::mt19937 random(0xA2B12026); int errors = 0, schemaFailures = 0;
        QElapsedTimer timer; timer.start();
        for (int iteration = 0; iteration < 2000; ++iteration) {
            QByteArray bytes = examples[qsizetype(random() % examples.size())];
            const auto position = qsizetype(random() % (bytes.size() + 1));
            switch (iteration % 5) {
            case 0: bytes.insert(position, QByteArray(1, char(random() & 255))); break;
            case 1: if (position < bytes.size()) bytes.remove(position, qMin(qsizetype(8), bytes.size() - position)); break;
            case 2: if (position < bytes.size()) bytes[position] = char(random() & 255); break;
            case 3: bytes.insert(position, QByteArray("{\"@unknown\":true}")); break;
            case 4: bytes.truncate(position); break;
            }
            MessageProcessor p({basic});
            p.setOutboundListener([&](QJsonObject e) { ++errors; try { validateOutbound(e); } catch (...) { ++schemaFailures; } });
            try { p.processBytes(bytes); } catch (const A2uiError &) {}
            QVERIFY2(timer.elapsed() < 60000, "Mutation run exceeded 60 seconds");
        }
        QCOMPARE(schemaFailures, 0); QVERIFY(errors > 0);
        qInfo() << "2000 seeded mutations; errors:" << errors << "milliseconds:" << timer.elapsed();
    }
};
QTEST_GUILESS_MAIN(ProcessingTest)
#include "tst_processing.moc"
