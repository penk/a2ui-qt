// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <core/datamodel/datacontext.h>
#include <core/expressions/expression.h>
#include <core/common/identifier.h>
#include <QtCore/QElapsedTimer>
#include <QtCore/QJsonArray>
#include <QtTest/QTest>
#include <cmath>
#include <limits>
#include <type_traits>
#include <random>
using namespace a2ui;
static JsonPointer pointer(const QString &text) { return JsonPointer::parse(text); }
static const auto root = pointer(QStringLiteral("/"));
static const auto x = pointer(QStringLiteral("/x"));
// Independent, deliberately slow oracle: discover holes by public presence
// reads, then count unique ancestor nodes/edges. It never reads cached totals.
struct RecomputedStorage {
    qsizetype json = 0, sparse = 0, holes = 0;
};
static RecomputedStorage recomputeStorage(const DataModel &model)
{
    RecomputedStorage result;
    QSet<QString> presencePaths;
    const auto visit = [&](auto &&self, QJsonValue value, const JsonPointer &path) -> void {
        if (value.isUndefined()) return;
        result.json += limits::JsonNodeBytes;
        if (value.isString()) result.json += value.toString().size() * 2;
        else if (value.isObject()) {
            const auto object = value.toObject();
            for (auto it = object.begin(); it != object.end(); ++it) {
                result.json += it.key().size() * 2;
                self(self, it.value(), path.child(it.key()));
            }
        } else if (value.isArray()) {
            const auto array = value.toArray();
            for (qsizetype i = 0; i < array.size(); ++i) {
                const auto child = path.child(QString::number(i));
                if (model.get(child).isUndefined()) {
                    ++result.holes;
                    auto ancestor = path;
                    for (;;) {
                        presencePaths.insert(ancestor.toString());
                        if (ancestor.segments().isEmpty()) break;
                        ancestor = ancestor.parent();
                    }
                }
                self(self, array[i], child);
            }
        }
    };
    visit(visit, model.jsonSnapshot(), {});
    result.sparse = result.holes * limits::SparseIndexBytes;
    for (const auto &path : presencePaths) {
        result.sparse += limits::PresenceNodeBytes;
        const auto segments = JsonPointer::parse(path).segments();
        if (!segments.isEmpty()) result.sparse += limits::PresenceEdgeBytes + segments.last().size() * 2;
    }
    return result;
}
class DataModelTest : public QObject {
    Q_OBJECT
private slots:
    void sparsePresenceCowAndRefusal()
    {
        DataModel model(QJsonObject{{QStringLiteral("a"), QJsonArray{QJsonValue(QJsonValue::Null)}}},
                        ReactiveScheduler(), {256, limits::Listeners, 4096});
        model.set(pointer(QStringLiteral("/a/2")), 1);
        QCOMPARE(model.diagnostics().sparseHoleCount, 1);
        QVERIFY(model.get(pointer(QStringLiteral("/a/1"))).isUndefined());
        QVERIFY(model.get(pointer(QStringLiteral("/a/0"))).isNull());
        const auto saved = model.jsonSnapshot();
        const auto bytes = model.diagnostics().accountedBytes;
        int calls = 0;
        auto watcher = model.subscribe(pointer(QStringLiteral("/a")), [&](QJsonValue) { ++calls; });
        QVERIFY_THROWS_EXCEPTION(A2uiDataError, model.set(pointer(QStringLiteral("/a/9999")), 2));
        QCOMPARE(model.jsonSnapshot(), saved);
        QCOMPARE(model.diagnostics().accountedBytes, bytes);
        QCOMPARE(model.diagnostics().sparseHoleCount, 1);
        QCOMPARE(calls, 1);
        // Equal JSON, different presence: replacing the array fills its holes.
        model.set(pointer(QStringLiteral("/a")), saved.toObject().value(QStringLiteral("a")));
        QCOMPARE(calls, 2);
        QCOMPARE(model.diagnostics().sparseHoleCount, 0);
        QVERIFY(model.get(pointer(QStringLiteral("/a/1"))).isNull());
        model.remove(pointer(QStringLiteral("/a/2")));
        QCOMPARE(model.diagnostics().sparseHoleCount, 1);
        QVERIFY(model.get(pointer(QStringLiteral("/a/2"))).isUndefined());
        const auto recomputed = recomputeStorage(model);
        QCOMPARE(model.diagnostics().accountedBytes, recomputed.json + recomputed.sparse);
    }
    void randomizedRetainedAccounting()
    {
        DataModel model(QJsonObject{}, ReactiveScheduler(), {256, limits::Listeners, 4096});
        std::mt19937 random(0xA2u);
        int accepted = 0, refused = 0, sparse = 0;
        for (int operation = 0; operation < 10000; ++operation) {
            QString path = QStringLiteral("/a%1").arg(random() % 8);
            const auto shape = random() % 4;
            if (shape >= 1) path += QLatin1Char('/') + QString::number(random() % 16);
            if (shape >= 2) path += QStringLiteral("/leaf");
            QJsonValue value;
            switch (random() % 7) {
            case 0: value = QJsonValue(QJsonValue::Undefined); break;
            case 1: value = QJsonValue(QJsonValue::Null); break;
            case 2: value = int(random() % 1000); break;
            case 3: value = QString(int(random() % 80), QLatin1Char('x')); break;
            case 4: value = QJsonObject{{QStringLiteral("value"), int(random() % 100)}}; break;
            case 5: value = QJsonArray{QJsonValue(QJsonValue::Null), 7}; break;
            default: value = QJsonObject{}; break;
            }
            const auto before = model.jsonSnapshot();
            const auto beforeBytes = model.diagnostics().accountedBytes;
            const auto beforeHoles = model.diagnostics().sparseHoleCount;
            try {
                if (operation % 127 == 0) model.set(root, QJsonObject{});
                else model.set(pointer(path), value);
                ++accepted;
            } catch (const A2uiDataError &) {
                ++refused;
                QCOMPARE(model.jsonSnapshot(), before);
                QCOMPARE(model.diagnostics().accountedBytes, beforeBytes);
                QCOMPARE(model.diagnostics().sparseHoleCount, beforeHoles);
            }
            const auto expected = recomputeStorage(model);
            QCOMPARE(model.diagnostics().accountedBytes, expected.json + expected.sparse);
            QCOMPARE(model.diagnostics().sparseBookkeepingBytes, expected.sparse);
            QCOMPARE(model.diagnostics().sparseHoleCount, expected.holes);
            sparse += expected.holes > 0;
        }
        QVERIFY(accepted > 0);
        QVERIFY(refused > 0);
        QVERIFY(sparse > 0);
    }
    void leafWriteBenchmark()
    {
        QJsonArray rows;
        for (int i = 0; i < 10000; ++i)
            rows.append(QJsonObject{{QStringLiteral("value"), i}, {QStringLiteral("label"), QStringLiteral("row")}});
        DataModel model(QJsonObject{{QStringLiteral("rows"), rows}});
        const auto target = pointer(QStringLiteral("/rows/9999/value"));
        QList<qint64> samples;
        for (int round = 0; round < 7; ++round) {
            QElapsedTimer timer; timer.start();
            for (int i = 0; i < 1000; ++i) model.set(target, round * 1000 + i);
            samples.append(timer.nsecsElapsed());
        }
        std::sort(samples.begin(), samples.end());
        qInfo() << "10k rows, 1000 leaf writes, median ns:" << samples[3] << "samples:" << samples;
        QCOMPARE(model.get(target), QJsonValue(6999));
    }
    void exactArrayIndexBound()
    {
        DataModel model(QJsonObject{{QStringLiteral("rows"), QJsonArray{}}});
        model.set(pointer(QStringLiteral("/rows/10000")), 1);
        QCOMPARE(model.get(pointer(QStringLiteral("/rows"))).toArray().size(), 10001);
        const auto before = model.jsonSnapshot();
        QVERIFY_THROWS_EXCEPTION(A2uiDataError, model.set(pointer(QStringLiteral("/rows/10001")), 2));
        QCOMPARE(model.jsonSnapshot(), before);
    }
    void templateLengthLimitIsIndependent()
    {
        // One literal part, no interpolation and no nesting: only the length
        // guard can reject this, including when it counts astral code points.
        for (const auto &unit : {QStringLiteral("x"), QStringLiteral("𠮷")}) {
            QCOMPARE(parseExpressionTemplate(unit.repeated(10000)).parts.size(), 1);
            bool rejected = false;
            try { parseExpressionTemplate(unit.repeated(10001)); }
            catch (const A2uiExpressionError &error) {
                rejected = true;
                QVERIFY(error.info().message.contains(QStringLiteral("length")));
                QVERIFY(error.info().message.contains(QStringLiteral("10000")));
            }
            QVERIFY(rejected);
        }
    }
    void schedulerKeysAndExpiredIdentity()
    {
        ReactiveScheduler scheduler;
        QList<int> delivered;
        int storage = 0;
        {
            ReactiveBatch batch(scheduler);
            auto first = std::shared_ptr<void>(&storage, [](void *) {});
            scheduler.enqueue(first, [&] { delivered.append(1); });
            first.reset();
            auto second = std::shared_ptr<void>(&storage, [](void *) {});
            scheduler.enqueue(second, [&] { delivered.append(2); });
            scheduler.enqueue(second, [&] { delivered.append(3); });
        }
        QCOMPARE(delivered, (QList<int>{1, 3}));
        int calls = 0;
        std::vector<std::shared_ptr<int>> keys;
        {
            ReactiveBatch batch(scheduler);
            for (int i = 0; i < 10000; ++i) {
                keys.push_back(std::make_shared<int>(i));
                scheduler.enqueue(keys.back(), [&] { calls += 100; });
                scheduler.enqueue(keys.back(), [&] { ++calls; });
            }
        }
        QCOMPARE(calls, 10000);
    }
    void errors()
    {
        static_assert(std::is_base_of_v<A2uiValidationError, A2uiIntegrityError>);
        static_assert(std::is_base_of_v<A2uiValidationError, A2uiRecursionError>);
        static_assert(!std::is_base_of_v<A2uiValidationError, A2uiDataError>);
        static_assert(std::is_base_of_v<A2uiError, A2uiRpcError>);
        A2uiExpressionError error(QStringLiteral("failure"));
        const auto copy = error;
        QCOMPARE(QByteArray(copy.what()), QByteArray("failure"));
        QCOMPARE(copy.info().category, QStringLiteral("ExpressionError"));
        QCOMPARE(copy.info().code, QStringLiteral("EXPRESSION_ERROR"));
        QVERIFY_THROWS_EXCEPTION(A2uiValidationError, throw A2uiIntegrityError(QStringLiteral("invalid")));
        QVERIFY_THROWS_EXCEPTION(A2uiValidationError, throw A2uiRecursionError(QStringLiteral("deep")));
    }
    void pointers()
    {
        for (const auto &[wire, decoded] : QList<QPair<QString, QString>>{
                 {QStringLiteral("~01"), QStringLiteral("~1")}, {QStringLiteral("~10"), QStringLiteral("/0")},
                 {QStringLiteral("~00"), QStringLiteral("~0")}, {QStringLiteral("~11"), QStringLiteral("/1")},
                 {QStringLiteral("a~0b~1c"), QStringLiteral("a~b/c")}}) {
            const auto p = pointer(QLatin1Char('/') + wire);
            QCOMPARE(p.segments(), QStringList{decoded});
            QCOMPARE(pointer(p.toString()), p);
        }
        for (const auto &bad : {QStringLiteral("/a~"), QStringLiteral("/~2"), QStringLiteral("/a/~x"), QStringLiteral("/constructor"), QStringLiteral("/prototype/a"), QStringLiteral("/__proto__")})
            QVERIFY_THROWS_EXCEPTION(A2uiDataError, pointer(bad));
        QCOMPARE(pointer(QStringLiteral("//a///b//")).toString(), QStringLiteral("/a/b"));
        QVERIFY(!pointer(QStringLiteral("/foo")).isAncestorOf(pointer(QStringLiteral("/foobar"))));
        QVERIFY(pointer(QStringLiteral("/foo")).isAncestorOf(pointer(QStringLiteral("/foo/a"))));
        QVERIFY_THROWS_EXCEPTION(A2uiDataError, root.child(QStringLiteral("constructor")));
    }
    void sparsePresenceAndReplacement()
    {
        DataModel model(QJsonObject{{QStringLiteral("items"), QJsonArray{1, QJsonValue(QJsonValue::Null), 3}}});
        const auto items = pointer(QStringLiteral("/items"));
        const auto index = pointer(QStringLiteral("/items/1"));
        QVERIFY(model.get(index).isNull());
        int parent = 0, child = 0;
        auto a = model.subscribe(items, [&](QJsonValue) { ++parent; });
        auto b = model.subscribe(index, [&](QJsonValue) { ++child; });
        parent = child = 0;
        model.remove(index);
        QVERIFY(model.get(index).isUndefined());
        QCOMPARE(model.get(items).toArray().size(), 3);
        QVERIFY(model.jsonSnapshot().toObject().value(QStringLiteral("items")).toArray()[1].isNull());
        QCOMPARE(parent, 1); QCOMPARE(child, 1);
        model.remove(index); QCOMPARE(parent, 1); QCOMPARE(child, 1);
        model.set(items, QJsonArray{1, QJsonValue(QJsonValue::Null), 3});
        QVERIFY(model.get(index).isNull()); QCOMPARE(parent, 2); QCOMPARE(child, 2);
        model.set(pointer(QStringLiteral("/items/4/a")), true);
        QVERIFY(model.get(pointer(QStringLiteral("/items/3"))).isUndefined());
        model.set(pointer(QStringLiteral("/items/3/b")), 2);
        QCOMPARE(model.get(pointer(QStringLiteral("/items/3/b"))), QJsonValue(2));
        model.set(root, QJsonObject{{QStringLiteral("items"), QJsonArray{QJsonValue(QJsonValue::Null)}}});
        QVERIFY(model.get(pointer(QStringLiteral("/items/0"))).isNull());
        model.remove(root); QCOMPARE(model.jsonSnapshot(), QJsonValue(QJsonObject{}));
    }
    void nullNoopAndPrimitives()
    {
        DataModel model(QJsonObject{{QStringLiteral("x"), 1}, {QStringLiteral("0"), 2}});
        int count = 0; auto sub = model.subscribe(root, [&](QJsonValue) { ++count; }); count = 0;
        model.set(pointer(QStringLiteral("/x/y")), QJsonValue(QJsonValue::Null));
        model.set(pointer(QStringLiteral("/new/deep/10000000")), QJsonValue(QJsonValue::Null));
        QCOMPARE(count, 0); QCOMPARE(model.get(x), QJsonValue(1));
        QVERIFY_THROWS_EXCEPTION(A2uiDataError, model.set(pointer(QStringLiteral("/x/y")), 3));
        QCOMPARE(count, 0);
        QCOMPARE(model.get(pointer(QStringLiteral("/0"))), QJsonValue(2));
        model.set(pointer(QStringLiteral("/01")), 4);
        QCOMPARE(model.get(pointer(QStringLiteral("/01"))), QJsonValue(4));
        model.set(root, false);
        QVERIFY_THROWS_EXCEPTION(A2uiDataError, model.set(x, 3));
        QCOMPARE(model.jsonSnapshot(), QJsonValue(false));
    }
    void atomicLimitsAndDeepSet()
    {
        DataModel model;
        for (const auto &suffix : {QStringLiteral("10001"), QStringLiteral("99999999999999999999999999999999")}) {
            QVERIFY_THROWS_EXCEPTION(A2uiDataError, model.set(pointer(QStringLiteral("/new/") + suffix + QStringLiteral("/field")), 1));
            QCOMPARE(model.jsonSnapshot(), QJsonValue(QJsonObject{}));
        }
        model.set(pointer(QStringLiteral("/list/10000")), 1);
        QCOMPARE(model.get(pointer(QStringLiteral("/list"))).toArray().size(), 10001);
        QVERIFY(model.get(pointer(QStringLiteral("/list/9999"))).isUndefined());
        for (const auto &bad : {QStringLiteral("01"), QStringLiteral("-1"), QStringLiteral("foo"), QStringLiteral("١")})
            QVERIFY_THROWS_EXCEPTION(A2uiDataError, model.set(pointer(QStringLiteral("/list/") + bad), 2));
        QVERIFY(model.get(pointer(QStringLiteral("/list/99999999999999999999999"))).isUndefined());
        const auto deep = pointer(QStringLiteral("/a").repeated(256));
        model.set(deep, 7); QCOMPARE(model.get(deep), QJsonValue(7));
        const auto before = model.jsonSnapshot();
        QVERIFY_THROWS_EXCEPTION(A2uiDataError, model.set(deep.child(QStringLiteral("b")), 1));
        QCOMPARE(model.jsonSnapshot(), before);
        DataModel limited(QJsonObject{}, ReactiveScheduler(), DataModelLimits{256, 5});
        QVERIFY_THROWS_EXCEPTION(A2uiDataError, limited.set(pointer(QStringLiteral("/a/3/b/3")), 1));
        QCOMPARE(limited.jsonSnapshot(), QJsonValue(QJsonObject{}));
    }
    void reentrancyWaveSnapshots()
    {
        DataModel model;
        QStringList order;
        bool inside = false;
        auto first = model.subscribe(x, [&](QJsonValue value) {
            if (value.isUndefined()) return;
            QVERIFY(!inside); inside = true;
            order.append(QStringLiteral("a%1").arg(value.toInt()));
            if (value.toInt() == 1) model.set(x, 2);
            inside = false;
        });
        auto second = model.subscribe(x, [&](QJsonValue value) {
            if (value.isUndefined()) return;
            QVERIFY(!inside);
            order.append(QStringLiteral("b%1").arg(value.toInt()));
            // The callback gets wave 1 while reads see the committed wave 2.
            QCOMPARE(model.get(x), QJsonValue(2));
        });
        model.set(x, 1);
        QCOMPARE(order, (QStringList{QStringLiteral("a1"), QStringLiteral("b1"), QStringLiteral("a2"), QStringLiteral("b2")}));
    }
    void sharedSchedulerFreezesAllSources()
    {
        ReactiveScheduler scheduler;
        DataModel first(QJsonObject{}, scheduler), second(QJsonObject{}, scheduler);
        StateSource<int> state(0, scheduler);
        QList<int> modelValues, stateValues;
        auto a = first.subscribe(x, [&](QJsonValue value) {
            if (value.toInt() == 1) { second.set(x, 3); state.set(3); }
        });
        auto b = second.subscribe(x, [&](QJsonValue value) { if (!value.isUndefined()) modelValues.append(value.toInt()); });
        auto c = state.subscribe([&](int value) { if (value) stateValues.append(value); });
        {
            ReactiveBatch batch(scheduler);
            first.set(x, 1); second.set(x, 2); state.set(2);
        }
        QCOMPARE(modelValues, (QList<int>{2, 3}));
        QCOMPARE(stateValues, (QList<int>{2, 3}));
    }
    void unsubscribeDuringDispatch()
    {
        DataModel model;
        StateSubscription<QJsonValue> self, other;
        int count = 0;
        self = model.subscribe(x, [&](QJsonValue value) { if (value.isUndefined()) return; ++count; self.handle.reset(); other.handle.reset(); });
        other = model.subscribe(x, [&](QJsonValue value) { if (!value.isUndefined()) count += 100; });
        model.set(x, 1); model.set(x, 2);
        QCOMPARE(count, 1); QCOMPARE(model.subscriptionStats().total(), 0);
        QVERIFY(!self.handle.active()); QVERIFY(!other.handle.active());
    }
    void subscribeDuringDispatch()
    {
        DataModel model;
        StateSubscription<QJsonValue> late;
        QList<int> received;
        auto first = model.subscribe(x, [&](QJsonValue value) {
            if (value.toInt() != 1) return;
            late = model.subscribe(x, [&](QJsonValue next) { received.append(next.toInt()); });
        });
        model.set(x, 1); QCOMPARE(received, QList<int>{1});
        model.set(x, 2); QCOMPARE(received, (QList<int>{1, 2}));
    }
    void destructionInsideCallback()
    {
        auto model = std::make_unique<DataModel>();
        StateSubscription<QJsonValue> first, second;
        first = model->subscribe(x, [&](QJsonValue value) { if (!value.isUndefined()) model.reset(); });
        int calls = 0;
        second = model->subscribe(x, [&](QJsonValue value) { if (!value.isUndefined()) ++calls; });
        model->set(x, 1);
        QVERIFY(!model); QCOMPARE(calls, 0);
        QVERIFY(!first.handle.active()); QVERIFY(!second.handle.active());
        QVERIFY(second.value().isUndefined());
        first.handle.reset(); second.handle.reset();
    }
    void handleAndBatchOutliveModel()
    {
        StateSubscription<QJsonValue> handle;
        auto model = std::make_unique<DataModel>();
        auto context = std::make_unique<DataContext>(*model);
        int calls = 0;
        {
            auto batch = model->batch();
            handle = model->subscribe(x, [&](QJsonValue) { ++calls; });
            model->set(x, 1);
            model.reset();
            QVERIFY(!handle.handle.active());
        }
        QCOMPARE(calls, 1); handle.handle.reset();
        QVERIFY_THROWS_EXCEPTION(A2uiStateError, context->get(QStringLiteral("x")));
        QVERIFY_THROWS_EXCEPTION(A2uiStateError, context->set(QStringLiteral("x"), 1));
        QVERIFY_THROWS_EXCEPTION(A2uiStateError, (void)context->subscribe(QStringLiteral("x"), [](QJsonValue) {}));
    }
    void destructionDuringInitialReplay()
    {
        auto model = std::make_unique<DataModel>();
        auto handle = model->subscribe(x, [&](QJsonValue) { model.reset(); });
        QVERIFY(!model); QVERIFY(!handle.handle.active()); handle.handle.reset();
    }
    void throwingCallbacks()
    {
        ReactiveScheduler scheduler;
        int errors = 0;
        scheduler.setErrorHandler([&](std::exception_ptr failure) { ++errors; QVERIFY(failure != nullptr); });
        DataModel model(QJsonObject{}, scheduler);
        auto throws = model.subscribe(x, [](QJsonValue) { throw std::runtime_error("callback"); });
        int count = 0;
        auto survives = model.subscribe(x, [&](QJsonValue) { ++count; });
        QCOMPARE(errors, 1);
        { auto batch = model.batch(); model.set(x, 1); }
        QCOMPARE(errors, 2); QCOMPARE(count, 2);
        model.set(x, 2); QCOMPARE(errors, 3); QCOMPARE(count, 3);
    }
    void nestedBatches()
    {
        DataModel model;
        QList<QJsonValue> values;
        auto sub = model.subscribe(x, [&](QJsonValue value) { values.append(value); }); values.clear();
        {
            auto outer = model.batch(); model.set(x, 1);
            { auto inner = model.batch(); model.set(x, 2); }
            QVERIFY(values.isEmpty()); QCOMPARE(sub.value(), QJsonValue(2));
            model.set(x, 3);
        }
        QCOMPARE(values, QList<QJsonValue>{QJsonValue(3)});
        { auto batch = model.batch(); model.set(x, 5); model.set(x, 3); }
        QCOMPARE(values.size(), 1);
    }
    void boundedCallbackLoop()
    {
        ReactiveScheduler scheduler;
        int errors = 0, calls = 0;
        scheduler.setErrorHandler([&](std::exception_ptr failure) {
            try { std::rethrow_exception(failure); } catch (const A2uiStateError &e) { QVERIFY(e.info().message.contains(QStringLiteral("wave limit"))); ++errors; }
        });
        DataModel model(QJsonObject{}, scheduler);
        auto sub = model.subscribe(x, [&](QJsonValue value) { if (value.isUndefined()) return; ++calls; model.set(x, value.toInt() + 1); });
        model.set(x, 1);
        QCOMPARE(errors, 1); QCOMPARE(calls, 100); QCOMPARE(model.get(x), QJsonValue(101));
        sub.handle.reset(); model.set(x, 0); QCOMPARE(model.get(x), QJsonValue(0));
    }
    void eventAndStateSources()
    {
        ReactiveScheduler scheduler;
        int errors = 0; scheduler.setErrorHandler([&](std::exception_ptr) { ++errors; });
        EventSource<int> events(scheduler);
        auto bad = events.subscribe([](int) { throw std::runtime_error("bad"); });
        QList<int> received;
        auto good = events.subscribe([&](int value) { received.append(value); });
        QVERIFY(received.isEmpty());
        { ReactiveBatch batch(scheduler); events.publish(1); events.publish(2); QVERIFY(received.isEmpty()); }
        QCOMPARE(received, (QList<int>{1, 2})); QCOMPARE(errors, 2);
        StateSource<int> state(0, scheduler);
        received.clear(); auto handle = state.subscribe([&](int value) { received.append(value); });
        QCOMPARE(received, QList<int>{0});
        { ReactiveBatch batch(scheduler); state.set(1); state.set(2); QCOMPARE(handle.value(), 2); }
        QCOMPARE(received, (QList<int>{0, 2}));
        { ReactiveBatch batch(scheduler); state.set(3); state.set(2); }
        QCOMPARE(received.size(), 2);
        state.dispose(); QVERIFY(!handle.handle.active()); QCOMPARE(state.subscriberCount(), 0);
    }
    void sourceDestructionAndUnsubscribe()
    {
        auto events = std::make_unique<EventSource<int>>();
        Subscription first, second;
        first = events->subscribe([&](int) { events.reset(); });
        int count = 0; second = events->subscribe([&](int) { ++count; });
        events->publish(1); QCOMPARE(count, 0); QVERIFY(!first.active()); QVERIFY(!second.active());
        auto state = std::make_unique<StateSource<int>>(0);
        StateSubscription<int> a, b;
        a = state->subscribe([&](int value) { if (value) { a.handle.reset(); b.handle.reset(); } });
        b = state->subscribe([&](int value) { if (value) ++count; });
        state->set(1); QCOMPARE(count, 0); QCOMPARE(state->subscriberCount(), 0);
        a = state->subscribe([&](int value) { if (value == 2) state.reset(); });
        b = state->subscribe([&](int value) { if (value == 2) ++count; });
        state->set(2); QCOMPARE(count, 0); QVERIFY(!a.handle.active()); QVERIFY(!b.handle.active());
    }
    void scopedDependencies()
    {
        DataModel model;
        DataContext context(model, pointer(QStringLiteral("/items/2")), 2);
        context.set(QStringLiteral("name"), QStringLiteral("value"));
        QCOMPARE(context.get(QStringLiteral("name")), QJsonValue(QStringLiteral("value")));
        QCOMPARE(context.resolvePath(QStringLiteral("/global")), pointer(QStringLiteral("/global")));
        QCOMPARE(context.nested(QStringLiteral("child")).path(), pointer(QStringLiteral("/items/2/child")));
        QCOMPARE(context.nested(QStringLiteral("child")).templateIndex(), std::optional<qsizetype>(2));
        QCOMPARE(context.nested(QStringLiteral("child"), 0).templateIndex(), std::optional<qsizetype>(0));
        DependencySet dependencies;
        DependencyReader reader(context, dependencies);
        reader.read(QStringLiteral("name")); reader.read(QStringLiteral("name")); reader.read(QStringLiteral("missing"));
        reader.functionStream(QStringLiteral("stream"));
        QCOMPARE(dependencies.paths.size(), 2); QVERIFY(dependencies.paths.contains(pointer(QStringLiteral("/items/2/missing"))));
        QCOMPARE(dependencies.functionStreams.size(), 1);
    }
    void unicodeIdentifiersAndPaths()
    {
        QVERIFY(isIdentifier(QStringLiteral("𠮷_name"))); QVERIFY(isIdentifier(QStringLiteral("_a")));
        QVERIFY(!isIdentifier(QStringLiteral("🚀"))); QVERIFY(!isIdentifier(QStringLiteral("1name")));
        QVERIFY(!isIdentifier(QStringLiteral("a½"))); QVERIFY(isIdentifier(QStringLiteral("gru\u0308ße")));
        const auto parsed = parseExpressionTemplate(QStringLiteral("${𠮷(𠮷: /a/\u0301b/𠮷~1)}"));
        const auto &call = *std::get<std::shared_ptr<const CallExpr>>(std::get<Expr>(parsed.parts[0]).ast);
        QCOMPARE(call.name, QStringLiteral("𠮷")); QCOMPARE(call.args[0].first, QStringLiteral("𠮷"));
        QVERIFY_THROWS_EXCEPTION(A2uiExpressionError, parseExpressionTemplate(QStringLiteral("${a🚀}")));
    }
    void parserBoundsAndNumericSafety()
    {
        QVERIFY(parseExpressionTemplate(QStringLiteral("x").repeated(10000)).parts.size() == 1);
        QVERIFY(parseExpressionTemplate(QStringLiteral("𠮷").repeated(10000)).parts.size() == 1);
        QVERIFY_THROWS_EXCEPTION(A2uiExpressionError, parseExpressionTemplate(QStringLiteral("x").repeated(10001)));
        QCOMPARE(parseExpressionTemplate(QStringLiteral("${x}").repeated(1000)).parts.size(), 1000);
        QVERIFY_THROWS_EXCEPTION(A2uiExpressionError, parseExpressionTemplate(QStringLiteral("${x}").repeated(1001)));
        const auto nested = QStringLiteral("${").repeated(100) + QStringLiteral("x") + QStringLiteral("}").repeated(100);
        QCOMPARE(parseExpressionTemplate(nested).parts.size(), 1);
        QVERIFY_THROWS_EXCEPTION(A2uiExpressionError, parseExpressionTemplate(QStringLiteral("${") + nested + QStringLiteral("}")));
        QVERIFY_THROWS_EXCEPTION(A2uiExpressionError, parseExpressionTemplate(QStringLiteral("${") + QStringLiteral("f(a:").repeated(101) + QStringLiteral("1") + QStringLiteral(")").repeated(101) + QStringLiteral("}")));
        for (const auto &bad : {QStringLiteral("${1e400}"), QStringLiteral("${-1e400}"), QStringLiteral("${1.2.3}"), QStringLiteral("${'unterminated}"), QStringLiteral("${@index}"), QStringLiteral("${@🚀()}"), QStringLiteral("${f(a:)}")})
            QVERIFY_THROWS_EXCEPTION(A2uiExpressionError, parseExpressionTemplate(bad));
        for (const auto &value : {QStringLiteral("-0"), QStringLiteral("-0.0"), QStringLiteral("-1e-999")}) {
            const auto ast = parseExpressionTemplate(QStringLiteral("${") + value + QStringLiteral("}"));
            const auto number = std::get<LiteralExpr>(std::get<Expr>(ast.parts[0]).ast).value.toDouble();
            QCOMPARE(number, 0.0); QVERIFY(!std::signbit(number));
        }
        const auto nan = parseExpressionTemplate(QStringLiteral("${NaN}"));
        QCOMPARE(std::get<PathExpr>(std::get<Expr>(nan.parts[0]).ast).path, QStringLiteral("NaN"));
        QVERIFY_THROWS_EXCEPTION(A2uiDataError, jsonNumber(std::numeric_limits<double>::quiet_NaN()));
        QVERIFY_THROWS_EXCEPTION(A2uiDataError, jsonNumber(std::numeric_limits<double>::infinity()));
        QVERIFY(!std::signbit(jsonNumber(-0.0).toDouble()));
        QVERIFY_THROWS_EXCEPTION(A2uiDataError, (void)DataModel{std::numeric_limits<double>::quiet_NaN()});
        DataModel finite;
        finite.set(x, 5);
        QVERIFY_THROWS_EXCEPTION(A2uiDataError, finite.set(x, std::numeric_limits<double>::quiet_NaN()));
        DataContext context(finite);
        QVERIFY_THROWS_EXCEPTION(A2uiDataError, context.set(QStringLiteral("x"), std::numeric_limits<double>::infinity()));
        QCOMPARE(finite.get(x), QJsonValue(5));
    }
    void parserAdversarialWork()
    {
        // Four input sizes, repeated to make timings visible. Ratio includes a
        // generous fixed allowance for host scheduling; absolute guard prevents
        // an accidentally quadratic brace-extraction parser from hanging CI.
        QList<qint64> timings;
        for (int size : {1000, 2000, 4000, 8000}) {
            const auto literal = QStringLiteral("x").repeated(size);
            const auto bad = QStringLiteral("${").repeated(size / 2);
            QElapsedTimer timer; timer.start();
            for (int repeat = 0; repeat < 100; ++repeat) {
                parseExpressionTemplate(literal);
                try { parseExpressionTemplate(bad); QFAIL("Expected error"); } catch (const A2uiExpressionError &) {}
                try { parseExpressionTemplate(QStringLiteral("${'") + literal); QFAIL("Expected error"); } catch (const A2uiExpressionError &) {}
                try { parseExpressionTemplate(QStringLiteral("${") + QStringLiteral("9").repeated(size) + QStringLiteral("..}")); QFAIL("Expected error"); } catch (const A2uiExpressionError &) {}
            }
            timings.append(timer.nsecsElapsed());
        }
        qInfo() << "parser 100 repetitions, 1k/2k/4k/8k ns:" << timings;
        QVERIFY(timings.last() < 12 * timings.first() + 100000000);
        // The absolute guard only catches a hang. Sanitizer builds run several times slower.
#if defined(__SANITIZE_ADDRESS__) || defined(__has_feature)
#  if defined(__SANITIZE_ADDRESS__)
        constexpr qint64 limit = 10000000000;
#  elif __has_feature(address_sanitizer)
        constexpr qint64 limit = 10000000000;
#  else
        constexpr qint64 limit = 2000000000;
#  endif
#else
        constexpr qint64 limit = 2000000000;
#endif
        QVERIFY(timings.last() < limit);
    }
};
QTEST_GUILESS_MAIN(DataModelTest)
#include "tst_datamodel.moc"
