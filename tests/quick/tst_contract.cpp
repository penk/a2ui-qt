// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <QtQuickTest/quicktest.h>
#include "mocksource.h"
#include "quick/contract/safemarkdown.h"
#include <QAbstractItemModelTester>
#include <QDir>
#include <QBuffer>
#include <QFile>
#include <QImage>
#include <QFont>
#include <QFontDatabase>
#include <QPalette>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QQmlNetworkAccessManagerFactory>
#include <QQuickItemGrabResult>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextList>
#include <memory>

class RecordingManager : public QNetworkAccessManager
{
public:
    using QNetworkAccessManager::QNetworkAccessManager;
    QStringList *requests = nullptr;
protected:
    QNetworkReply *createRequest(Operation operation, const QNetworkRequest &request, QIODevice *outgoing) override {
        *requests << request.url().toString();
        // Nothing reaches the network, even if a regression requests an image.
        QImage image(1, 1, QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        QByteArray bytes;
        QBuffer buffer(&bytes); buffer.open(QIODevice::WriteOnly); image.save(&buffer, "PNG");
        QNetworkRequest inert{QUrl(QStringLiteral("data:image/png;base64,") + QString::fromLatin1(bytes.toBase64()))};
        return QNetworkAccessManager::createRequest(operation, inert, outgoing);
    }
};
class RecordingFactory : public QQmlNetworkAccessManagerFactory
{
public:
    QStringList requests;
    QNetworkAccessManager *create(QObject *parent) override {
        auto *manager = new RecordingManager(parent);
        manager->requests = &requests;
        return manager;
    }
};

static QList<QQuickItem *> visualDescendants(QQuickItem *root)
{
    QList<QQuickItem *> result;
    for (auto *child : root->childItems()) {
        result << child;
        result << visualDescendants(child);
    }
    return result;
}
static QQuickItem *visualFind(QQuickItem *root, const QString &name)
{
    for (auto *item : visualDescendants(root))
        if (item->objectName() == name) return item;
    return nullptr;
}

class ContractTest : public QObject
{
    Q_OBJECT
private slots:
    void init() { QTest::failOnWarning(QRegularExpression(QStringLiteral(".*"))); }
    void facade();
    void constructionPublication();
    void childrenProxy();
    void propertyUpdatesAndInput_data();
    void propertyUpdatesAndInput();
    void buttonSynchronous();
    void variantsAndValidation();
    void layout_data();
    void layout();
    void delegateIdentity();
    void markdownSubset();
    void hostileMarkdown();
    void scaffoldScreenshots();
};

void ContractTest::constructionPublication()
{
    MockSource source(QStringLiteral("Column")), a(QStringLiteral("Text")), b(QStringLiteral("Text"));
    source.list.entries.append({QStringLiteral("a"), &a});
    MockList extraChildren;
    extraChildren.entries.append({QStringLiteral("b"), &b});
    source.values.insert(QStringLiteral("slots"), QVariant::fromValue(static_cast<QAbstractItemModel *>(&extraChildren)));
    Node node(&source, nullptr, true);
    auto *children = node.children();
    auto *other = node.props().value(QStringLiteral("slots")).value<QAbstractItemModel *>();
    QVERIFY(other);
    QCOMPARE(children->rowCount(), 0);
    QCOMPARE(other->rowCount(), 0);
    QSignalSpy inserts(children, &QAbstractItemModel::rowsInserted);
    QSignalSpy resets(children, &QAbstractItemModel::modelReset);
    source.list.insert(1, QStringLiteral("b"), &b);
    QCOMPARE(children->rowCount(), 0);
    // Rendering deferral does not defer a write or an action.
    QVERIFY(node.write(QStringLiteral("value"), 7));
    QCOMPARE(source.writes, 1);
    bool invoked = false;
    source.onAction = [&] { invoked = true; };
    QVERIFY(node.invokeAction(QStringLiteral("action")));
    QVERIFY(invoked);
    node.completeCreation();
    QCOMPARE(node.children(), children);
    QCOMPARE(children->rowCount(), 2);
    QCOMPARE(other->rowCount(), 1);
    QCOMPARE(inserts.count(), 1);
    QCOMPARE(resets.count(), 0);
    auto *first = children->data(children->index(0, 0), ChildrenModel::NodeRole).value<Node *>();
    source.list.move(0, 1, 2);
    QCOMPARE(children->data(children->index(1, 0), ChildrenModel::NodeRole).value<Node *>(), first);
    node.completeCreation();
    QCOMPARE(inserts.count(), 1);
    QCOMPARE(resets.count(), 0);
}

void ContractTest::facade()
{
    MockSource source(QStringLiteral("Text")), child(QStringLiteral("Text"));
    source.values = {{QStringLiteral("text"), QStringLiteral("one")},
                     {QStringLiteral("child"), QVariant::fromValue<NodeSource *>(&child)},
                     {QStringLiteral("nested"), QVariantList{QVariantMap{{QStringLiteral("ref"), QVariant::fromValue<NodeSource *>(&child)}}}},
                     {QStringLiteral("@accessibility"), QVariantMap{}}, {QStringLiteral("@checks"), QVariantList{}}};
    Node node(&source);
    QSignalSpy props(&node, &Node::propsChanged);
    QVERIFY(!node.props().contains(QStringLiteral("@accessibility")));
    auto *ref = node.props().value(QStringLiteral("child")).value<Node *>();
    QVERIFY(ref);
    QVERIFY(node.props().value(QStringLiteral("nested")).toList()[0].toMap().value(QStringLiteral("ref")).value<Node *>());
    QCOMPARE(source.metadataLeases, 0);
    source.envelope = QStringLiteral("separate"); emit source.metadataChanged();
    QCOMPARE(props.count(), 0);
    QSignalSpy metadata(&node, &Node::metadataChanged);
    QTRY_COMPARE(source.metadataLeases, 1);
    metadata.clear();
    source.envelope = QStringLiteral("next"); emit source.metadataChanged();
    QCOMPARE(metadata.count(), 1); QCOMPARE(props.count(), 0);
    QCOMPARE(node.metadata().toString(), QStringLiteral("next"));
    source.set(QStringLiteral("text"), QStringLiteral("two"));
    QCOMPARE(props.count(), 1); QCOMPARE(metadata.count(), 1);
    QCOMPARE(node.props().value(QStringLiteral("child")).value<Node *>(), ref);
    MockSource replacement(QStringLiteral("Text"));
    source.set(QStringLiteral("child"), QVariant::fromValue<NodeSource *>(&replacement));
    QCOMPARE(node.props().value(QStringLiteral("child")).value<Node *>(), ref);
    QCOMPARE(ref->source(), &replacement);
    source.writable = false;
    QVERIFY(!node.write(QStringLiteral("text"), 42));
    QCOMPARE(node.props().value(QStringLiteral("text")).toString(), QStringLiteral("two"));
    source.throws = true;
    QVERIFY(!node.write(QStringLiteral("text"), 42)); QVERIFY(!node.invokeAction(QStringLiteral("action")));
    source.throws = false;
    QVERIFY(node.invokeAction(QStringLiteral("nested.action"), {{QStringLiteral("metadata"), QStringLiteral("trace")}}));
    QCOMPARE(source.lastProperty, QStringLiteral("nested.action"));
    QCOMPARE(source.lastOptions.value(QStringLiteral("metadata")).toString(), QStringLiteral("trace"));
    node.setSource(nullptr);
    QCOMPARE(source.metadataLeases, 0);
    QVERIFY(node.props().isEmpty()); QVERIFY(!node.write(QStringLiteral("value"), 1));
    QVERIFY(!node.invokeAction(QStringLiteral("action")));
    auto *temporary = new MockSource(QStringLiteral("Text"));
    node.setSource(temporary); delete temporary;
    QVERIFY(node.type().isEmpty()); QVERIFY(node.props().isEmpty());
}

void ContractTest::childrenProxy()
{
    MockSource a(QStringLiteral("Text"), QStringLiteral("a")), b(QStringLiteral("Text"), QStringLiteral("b"));
    MockSource c(QStringLiteral("Text"), QStringLiteral("c")), d(QStringLiteral("Text"), QStringLiteral("d"));
    MockList list;
    ChildrenModel proxy;
    QAbstractItemModelTester tester(&proxy, QAbstractItemModelTester::FailureReportingMode::QtTest);
    QSignalSpy reset(&proxy, &QAbstractItemModel::modelReset);
    proxy.setSource(&list);
    list.insert(0, QStringLiteral("a"), &a); list.insert(1, QStringLiteral("b"), &b);
    auto *aFacade = proxy.data(proxy.index(0), ChildrenModel::NodeRole).value<Node *>();
    list.insert(1, QStringLiteral("c"), &c); list.insert(3, QStringLiteral("d"), &d);
    list.move(0, 2, 4);
    QCOMPARE(proxy.data(proxy.index(2), ChildrenModel::NodeRole).value<Node *>(), aFacade);
    list.move(2, 2, 0);
    QCOMPARE(proxy.data(proxy.index(0), ChildrenModel::NodeRole).value<Node *>(), aFacade);
    list.replace(0, &d);
    QCOMPARE(proxy.data(proxy.index(0), ChildrenModel::NodeRole).value<Node *>(), aFacade);
    QCOMPARE(aFacade->source(), &d);
    MockList replacement;
    replacement.insert(0, QStringLiteral("b"), &b);
    replacement.insert(1, QStringLiteral("a"), &a);
    proxy.setSource(&replacement);
    QCOMPARE(proxy.rowCount(), 2);
    QCOMPARE(proxy.data(proxy.index(1), ChildrenModel::NodeRole).value<Node *>(), aFacade);
    replacement.remove(0);
    QCOMPARE(proxy.rowCount(), 1);
    proxy.setSource(nullptr); QCOMPARE(proxy.rowCount(), 0); QCOMPARE(reset.count(), 0);
}

void ContractTest::propertyUpdatesAndInput_data()
{
    QTest::addColumn<QString>("variant");
    for (const auto &variant : {"shortText", "longText", "obscured", "number"})
        QTest::newRow(variant) << QString::fromLatin1(variant);
}
void ContractTest::propertyUpdatesAndInput()
{
    QFETCH(QString, variant);
    MockSource source(QStringLiteral("TextField"));
    source.values = {{QStringLiteral("label"), QStringLiteral("Value")}, {QStringLiteral("value"), QStringLiteral("12345")},
                     {QStringLiteral("variant"), variant}, {QStringLiteral("placeholder"), QStringLiteral("Hint")}};
    Node node(&source);
    Scene scene(&node);
    auto *control = scene.implementation();
    QTRY_VERIFY(control->property("input").value<QObject *>());
    auto *input = qobject_cast<QQuickItem *>(control->property("input").value<QObject *>());
    QVERIFY(input);
    QCOMPARE(input->property("text").toString(), QStringLiteral("12345"));
    QCOMPARE(source.writes, 0);
    input->setProperty("cursorPosition", 2);
    source.set(QStringLiteral("value"), QStringLiteral("123456"));
    QCOMPARE(input->property("cursorPosition").toInt(), 2);
    QCOMPARE(source.writes, 0);
    QVERIFY(QMetaObject::invokeMethod(input, "select", Q_ARG(int, 1), Q_ARG(int, 3)));
    source.set(QStringLiteral("value"), QStringLiteral("987654"));
    QCOMPARE(input->property("selectionStart").toInt(), 1);
    QCOMPARE(input->property("selectionEnd").toInt(), 3);
    QCOMPARE(source.writes, 0);
    input->setProperty("cursorPosition", 3);
    input->forceActiveFocus();
    QTest::keyClick(&scene.window, Qt::Key_7);
    QCOMPARE(source.writes, 1); // native edit -> synchronous write -> props echo
    QCOMPARE(source.lastProperty, QStringLiteral("value"));
    QCOMPARE(source.lastValue.toString(), QStringLiteral("9877654"));
    QCOMPARE(input->property("cursorPosition").toInt(), 4);
    source.set(QStringLiteral("label"), QStringLiteral("Updated label"));
    QCOMPARE(source.writes, 1);
    source.set(QStringLiteral("value"), QStringLiteral("8"));
    QCOMPARE(input->property("cursorPosition").toInt(), 1);
    QCOMPARE(source.writes, 1);
    input->setProperty("text", QStringLiteral("42"));
    QCOMPARE(source.writes, 1); // programmatic native property assignment is not an edit
}

void ContractTest::buttonSynchronous()
{
    MockSource source(QStringLiteral("Button")), label(QStringLiteral("Text"));
    label.values = {{QStringLiteral("text"), QStringLiteral("Continue")}};
    source.values = {{QStringLiteral("child"), QVariant::fromValue<NodeSource *>(&label)}, {QStringLiteral("action"), true}};
    Node node(&source);
    Scene scene(&node);
    auto *button = qobject_cast<QQuickItem *>(scene.implementation()->property("control").value<QObject *>());
    QVERIFY(button);
    bool inClick = false, observed = false;
    source.onAction = [&] { observed = inClick; };
    QTRY_VERIFY(button->width() > 0 && button->height() >= 44);
    const QPoint center = button->mapToScene(QPointF(button->width()/2, button->height()/2)).toPoint();
    inClick = true;
    QTest::mouseClick(&scene.window, Qt::LeftButton, Qt::NoModifier, center);
    inClick = false;
    QCOMPARE(source.invocations, 1); QVERIFY(observed);
    source.set(QStringLiteral("isValid"), false);
    QVERIFY(!button->isEnabled());
    QTest::mouseClick(&scene.window, Qt::LeftButton, Qt::NoModifier, center);
    QCOMPARE(source.invocations, 1);
    source.set(QStringLiteral("isValid"), true);
    QVERIFY(button->isEnabled());
}

void ContractTest::variantsAndValidation()
{
    MockSource source(QStringLiteral("Text"));
    source.values = {{QStringLiteral("text"), QStringLiteral("Body")}};
    Node node(&source);
    Scene scene(&node);
    auto *text = scene.implementation();
    auto *label = text->property("contentItem").value<QObject *>();
    QVERIFY(label);
    const auto body = label->property("font").value<QFont>();
    source.set(QStringLiteral("variant"), QStringLiteral("caption"));
    auto caption = label->property("font").value<QFont>();
    QVERIFY(caption.pointSizeF() < body.pointSizeF()); QVERIFY(caption.italic());
    source.set(QStringLiteral("text"), QStringLiteral("**Updated**"));
    QVERIFY(text->property("text").toString().contains(QStringLiteral("Updated")));

    MockSource field(QStringLiteral("TextField"));
    field.values = {{QStringLiteral("label"), QStringLiteral("Details")}, {QStringLiteral("value"), QString{}},
                    {QStringLiteral("isValid"), false},
                    {QStringLiteral("validationErrors"), QStringList{QStringLiteral("Required value")}},
                    {QStringLiteral("validationResults"), QVariantList{
                         QVariantMap{{QStringLiteral("valid"), false}, {QStringLiteral("severity"), QStringLiteral("warning")},
                                     {QStringLiteral("message"), QStringLiteral("Short value")}},
                         QVariantMap{{QStringLiteral("valid"), false}, {QStringLiteral("severity"), QStringLiteral("info")},
                                     {QStringLiteral("message"), QStringLiteral("Optional detail")}}}}};
    Node fieldNode(&field); Scene fieldScene(&fieldNode);
    auto *input = qobject_cast<QQuickItem *>(fieldScene.implementation()->property("input").value<QObject *>());
    QVERIFY(input->isEnabled());
    QStringList labels;
    for (auto *object : visualDescendants(fieldScene.implementation()))
        if (object->isVisible() && object->property("text").isValid()) labels << object->property("text").toString();
    QVERIFY(labels.contains(QStringLiteral("Required value")));
    QVERIFY(labels.contains(QStringLiteral("Warning: Short value")));
    QVERIFY(labels.contains(QStringLiteral("Info: Optional detail")));
    field.set(QStringLiteral("variant"), QStringLiteral("longText"));
    auto *longInput = qobject_cast<QQuickItem *>(fieldScene.implementation()->property("input").value<QObject *>());
    QVERIFY(longInput); QVERIFY(longInput->height() >= 120);
}

void ContractTest::layout_data()
{
    QTest::addColumn<QString>("type"); QTest::addColumn<QString>("justify"); QTest::addColumn<QString>("align");
    for (const auto &type : {"Row", "Column"})
        for (const auto &justify : {"start", "center", "end", "spaceBetween", "spaceAround", "spaceEvenly", "stretch"})
            for (const auto &align : {"start", "center", "end", "stretch"}) {
                const auto name = QByteArray(type) + '-' + justify + '-' + align;
                QTest::newRow(name) << QString::fromLatin1(type) << QString::fromLatin1(justify) << QString::fromLatin1(align);
            }
}
void ContractTest::layout()
{
    QFETCH(QString, type); QFETCH(QString, justify); QFETCH(QString, align);
    MockSource source(type), a(QStringLiteral("Box"), QStringLiteral("a")), b(QStringLiteral("Box"), QStringLiteral("b"));
    MockSource pending(QStringLiteral("pending"));
    source.values = {{QStringLiteral("justify"), justify}, {QStringLiteral("align"), align}};
    source.list.insert(0, QStringLiteral("a"), &a);
    source.list.insert(1, QStringLiteral("empty"), &pending);
    source.list.insert(2, QStringLiteral("b"), &b);
    Node node(&source); Scene scene(&node);
    auto *layout = scene.implementation();
    const bool row = type == QLatin1String("Row");
    const qreal natural = row ? 40 : 20, main = row ? 640 : 480, cross = row ? 480 : 640;
    const qreal naturalCross = row ? 20 : 40;
    QList<ChildView *> views;
    for (auto *item : layout->childItems()) if (auto *v = qobject_cast<ChildView *>(item)) views << v;
    QCOMPARE(views.size(), 3);
    auto *first = views[0], *empty = views[1], *last = views[2];
    auto at = [row](QQuickItem *i) { return row ? i->x() : i->y(); };
    auto extent = [row](QQuickItem *i) { return row ? i->width() : i->height(); };
    auto crossAt = [row](QQuickItem *i) { return row ? i->y() : i->x(); };
    auto crossExtent = [row](QQuickItem *i) { return row ? i->height() : i->width(); };
    qreal expectedFirst = 0, expectedLast = natural, expectedExtent = natural;
    const qreal extra = main - 2 * natural;
    if (justify == QLatin1String("center")) { expectedFirst = extra/2; expectedLast += extra/2; }
    else if (justify == QLatin1String("end")) { expectedFirst = extra; expectedLast += extra; }
    else if (justify == QLatin1String("spaceBetween")) expectedLast = main-natural;
    else if (justify == QLatin1String("spaceAround")) { expectedFirst = extra/4; expectedLast = natural+extra*3/4; }
    else if (justify == QLatin1String("spaceEvenly")) { expectedFirst = extra/3; expectedLast = natural+extra*2/3; }
    else if (justify == QLatin1String("stretch")) { expectedExtent = main/2; expectedLast = main/2; }
    QTRY_VERIFY(qAbs(at(first)-expectedFirst) < 0.01);
    QTRY_VERIFY(qAbs(at(last)-expectedLast) < 0.01);
    QVERIFY(qAbs(extent(first)-expectedExtent) < 0.01);
    const qreal expectedCrossExtent = align == QLatin1String("stretch") ? cross : naturalCross;
    const qreal expectedCrossAt = align == QLatin1String("center") ? (cross-naturalCross)/2
        : align == QLatin1String("end") ? cross-naturalCross : 0;
    QVERIFY(qAbs(crossAt(first)-expectedCrossAt) < 0.01);
    QVERIFY(qAbs(crossExtent(first)-expectedCrossExtent) < 0.01);
    QVERIFY(!empty->renders()); QCOMPARE(empty->size(), QSizeF(0,0)); QCOMPARE(empty->weight(), 0.);
    pending.set(QStringLiteral("weight"), 1000);
    a.set(QStringLiteral("weight"), 1); b.set(QStringLiteral("weight"), 3);
    QTRY_VERIFY(qAbs(extent(first)-(natural+extra/4)) < 0.01);
    QTRY_VERIFY(qAbs(extent(last)-(natural+extra*3/4)) < 0.01);
    pending.changeType(QStringLiteral("Box"));
    QTRY_VERIFY(empty->renders());
    QTRY_VERIFY(extent(empty) > natural);
    pending.changeType(QStringLiteral("cyclic"));
    QTRY_VERIFY(!empty->renders());
    QTRY_VERIFY(qAbs(extent(first)-(natural+extra/4)) < 0.01);
}

void ContractTest::delegateIdentity()
{
    MockSource source(QStringLiteral("Row")), a(QStringLiteral("TextField"), QStringLiteral("a"));
    MockSource b(QStringLiteral("Text"), QStringLiteral("b")), c(QStringLiteral("Text"), QStringLiteral("c"));
    a.values = {{QStringLiteral("value"), QStringLiteral("Keep cursor")}, {QStringLiteral("label"), QStringLiteral("Edit")}};
    b.values = {{QStringLiteral("text"), QStringLiteral("B")}};
    c.values = {{QStringLiteral("text"), QStringLiteral("C")}};
    source.list.insert(0, QStringLiteral("a"), &a); source.list.insert(1, QStringLiteral("b"), &b);
    Node node(&source); Scene scene(&node);
    auto *layout = scene.implementation();
    auto *field = visualFind(layout, QStringLiteral("mock.a")); QVERIFY(field);
    auto *input = field->property("input").value<QObject *>(); input->setProperty("cursorPosition", 4);
    source.list.insert(1, QStringLiteral("c"), &c);
    QCOMPARE(visualFind(layout, QStringLiteral("mock.a")), field);
    source.list.move(0, 1, 3);
    QTRY_VERIFY(field->mapToScene(QPointF()).x() > visualFind(layout, QStringLiteral("mock.b"))->mapToScene(QPointF()).x());
    QCOMPARE(visualFind(layout, QStringLiteral("mock.a")), field);
    QCOMPARE(input->property("cursorPosition").toInt(), 4);
    MockSource replacement(QStringLiteral("TextField"), QStringLiteral("a")); replacement.values = a.values;
    source.list.replace(2, &replacement);
    QCOMPARE(visualFind(layout, QStringLiteral("mock.a")), field);
    QCOMPARE(input->property("cursorPosition").toInt(), 4);
    QPointer<QObject> old(field);
    replacement.changeType(QStringLiteral("Text"));
    QVERIFY(old.isNull());
    source.list.remove(2);
    QVERIFY(!visualFind(layout, QStringLiteral("mock.a")));
}

static QString flattened(QTextDocument &document)
{
    return document.toPlainText().simplified();
}
void ContractTest::markdownSubset()
{
    struct Case { const char *input; const char *visible; };
    const Case cases[] = {
        {"This is *italic* and **bold** text.", "This is italic and bold text."},
        {"# Header 1\n## Header 2", "Header 1 Header 2"},
        {"- Item 1\n- Item 2\n- Item 3", "Item 1 Item 2 Item 3"},
        {"Use the `a2ui` command to start.", "Use the a2ui command to start."},
        {"Hello <span>world</span>", "Hello <span>world</span>"},
        {"Look at ![photo](https://example.com/pic.png)", "Look at photo"},
        {"Visit [Documentation](https://example.com) for details.", "Visit Documentation for details."}
    };
    for (const auto &c : cases) {
        QTextDocument document;
        const auto safe = SafeMarkdown::prepare(QString::fromUtf8(c.input));
        document.setMarkdown(safe);
        QCOMPARE(flattened(document), QString::fromUtf8(c.visible));
        for (auto block = document.begin(); block.isValid(); block = block.next())
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                const auto format = it.fragment().charFormat();
                QVERIFY(!format.isImageFormat()); QVERIFY(!format.isAnchor());
            }
    }
    QTextDocument document;
    document.setMarkdown(SafeMarkdown::prepare(QStringLiteral("*italic* **bold** `code`")));
    bool italic = false, bold = false, code = false;
    for (auto it = document.begin().begin(); !it.atEnd(); ++it) {
        const auto f = it.fragment().charFormat();
        italic |= f.fontItalic(); bold |= f.fontWeight() >= QFont::Bold; code |= f.fontFixedPitch();
    }
    QVERIFY(italic); QVERIFY(bold); QVERIFY(code);
    document.setMarkdown(SafeMarkdown::prepare(QStringLiteral("# Heading\n\n- One\n- Two")));
    QCOMPARE(document.begin().blockFormat().headingLevel(), 1);
    QVERIFY(document.begin().next().textList());
}

void ContractTest::hostileMarkdown()
{
    QDir().mkpath(QStringLiteral(A2UI_OUTPUT_DIR));
    const auto canaryPath = QStringLiteral(A2UI_OUTPUT_DIR "/local-image-canary.png");
    QImage canary(997, 743, QImage::Format_ARGB32); canary.fill(Qt::magenta); QVERIFY(canary.save(canaryPath));
    const auto local = QUrl::fromLocalFile(canaryPath).toString();
    QStringList corpus{
        QStringLiteral("<img src='%1'>"), QStringLiteral("![alt](%1)"), QStringLiteral("![alt](<%1>)"),
        QStringLiteral("![alt][ref]\n\n[ref]: %1"), QStringLiteral("![ref][]\n\n[ref]: %1"),
        QStringLiteral("![ref]\n\n[ref]: %1"), QStringLiteral("[![nested](%1)](https://example.invalid)"),
        QStringLiteral("[link](%1)"), QStringLiteral("<%1>"), QStringLiteral("<IMG SRC=\"%1\" width=997 height=743>"),
        QStringLiteral("<!-- comment -->\n<img src='%1'>"), QStringLiteral("<div>\n<img src='%1'>\n</div>"),
        QStringLiteral("<style>background:url(%1)</style>"), QStringLiteral("<svg><image href='%1'/></svg>"),
        QStringLiteral("<iframe src='%1'></iframe>"), QStringLiteral("![a [nested] b](%1)"),
        QStringLiteral("![a\\]b](%1)"), QStringLiteral("\\![escaped](%1)"), QStringLiteral("\\\\![image](%1)"),
        QStringLiteral("![a](%1 \"title\")"), QStringLiteral("![a](%1 'title')"), QStringLiteral("![a](%1 (title))"),
        QStringLiteral("[r]: <%1>\n\n![r]"), QStringLiteral("[r]: %1\n\n![r]"),
        QStringLiteral("| a | b |\n|---|---|\n| ![alt](%1) | <img src='%1'> |"),
        QStringLiteral("```html\n<img src='%1'>\n```"), QStringLiteral("~~~\n![alt](%1)\n~~~"),
        QStringLiteral("`![alt](%1)`"), QStringLiteral("`` ` ![alt](%1) ``"),
        QStringLiteral("Title\n=====\n\n![alt](%1)"), QStringLiteral("Title\n-----\n\n![alt](%1)"),
        QStringLiteral("&#33;[alt](%1)"), QStringLiteral("!&#91;alt&#93;(%1)"),
        QStringLiteral("&lt;img src='%1'&gt;"), QStringLiteral("&#x3c;img src='%1'&#x3e;"),
        QStringLiteral("![&lt;img src=x&gt;](%1)"), QStringLiteral("[x](javascript:alert(1))"),
        QStringLiteral("[x](jav&#x61;script:alert(1))"), QStringLiteral("<javascript:alert(1)>"),
        QStringLiteral("![alt](data:image/svg+xml;base64,PHN2Zz4=)"), QStringLiteral("![alt](qrc:/secret.png)"),
        QStringLiteral("[x](mailto:test@example.invalid)"), QStringLiteral("https://example.invalid/image.png"),
        QStringLiteral("<https://example.invalid/image.png>"), QStringLiteral("<test@example.invalid>"),
        QStringLiteral("[x][r]\n\n[r]: javascript:alert(1)"), QStringLiteral("<!--\n![alt](%1)\n-->"),
        QStringLiteral("![alt](%1)\n[r]: file:///etc/passwd"), QStringLiteral("![a](%1)![b](%1)"),
        QStringLiteral("***[x](%1)***"), QStringLiteral("<a href='%1'>x</a>"),
        QStringLiteral("<object data='%1'>fallback</object>"), QStringLiteral("<video poster='%1'></video>"),
        QStringLiteral("![alt](fi\tle:///tmp/x.png)"), QStringLiteral("![alt](ht\ntps://example.invalid/x.png)"),
        QStringLiteral("!\u200b[alt](%1)"), QStringLiteral("![alt](\u200b%1)"),
        QStringLiteral("\u202e![alt](%1)\u202c"), QStringLiteral("![alt](%1)\u2066[x](file:///tmp/x)\u2069"),
        QStringLiteral("![alt](%1)\n\n    <img src='%1'>"), QStringLiteral("![](%1)"),
        QStringLiteral("[![a][i]][l]\n\n[i]: %1\n[l]: javascript:bad"),
        QStringLiteral("<scr\u0000ipt><img src='%1'></script>"),
        QStringLiteral("a\u0000![alt](%1)"), QStringLiteral("[x](file:///etc/passwd)"),
        QStringLiteral("[x](data:text/html,<img src=x>)"), QStringLiteral("[x](ftp://example.invalid/a)")
    };
    QVERIFY(corpus.size() >= 60);
    QStringList expanded;
    for (const auto &pattern : std::as_const(corpus)) {
        auto localCase = pattern; localCase.replace(QStringLiteral("%1"), local); expanded << localCase;
        auto remoteCase = pattern; remoteCase.replace(QStringLiteral("%1"), QStringLiteral("https://example.invalid/canary.png")); expanded << remoteCase;
    }
    expanded << QString(1024*1024, QLatin1Char('['));
    expanded << QString(1024*1024, QLatin1Char('!')) + QStringLiteral("[x](") + local + QLatin1Char(')');
    expanded << QString(65536, QLatin1Char('a'));
    expanded << QString(32768, QLatin1Char('[')) + QString(32768, QLatin1Char(']'));

    RecordingFactory factory;
    QQmlEngine engine;
    engine.addImportPath(QStringLiteral(A2UI_QML_DIR));
    engine.setNetworkAccessManagerFactory(&factory);
    QQuickWindow window; window.resize(500, 200); window.show();
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nText { textFormat: Text.MarkdownText; font.pixelSize: 16 }", QUrl(QStringLiteral("qrc:/markdown-canary.qml")));
    std::unique_ptr<QObject> object(component.create());
    QVERIFY2(object, qPrintable(component.errorString()));
    auto *text = qobject_cast<QQuickItem *>(object.get()); text->setParentItem(window.contentItem());
    QJsonArray report;
    for (int i = 0; i < expanded.size(); ++i) {
        const auto safe = SafeMarkdown::prepare(expanded[i]);
        QVERIFY(safe.size() <= 8 * SafeMarkdown::MaximumInput);
        // Every less-than sign is an escaped literal, including code-fence
        // input. No raw HTML token can reach the second Markdown parser.
        for (qsizetype at = 0; at < safe.size(); ++at) {
            if (safe[at] != QLatin1Char('<')) continue;
            qsizetype escapes = 0;
            for (qsizetype before = at - 1; before >= 0 && safe[before] == QLatin1Char('\\'); --before)
                ++escapes;
            QVERIFY2(escapes % 2 == 1, qPrintable(QStringLiteral("raw HTML at case %1").arg(i)));
        }
        QTextDocument parsed; parsed.setMarkdown(safe);
        for (auto block = parsed.begin(); block.isValid(); block = block.next())
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                const auto format = it.fragment().charFormat();
                QVERIFY2(!format.isImageFormat(), qPrintable(QStringLiteral("image at case %1: %2").arg(i).arg(safe)));
                QVERIFY2(!format.isAnchor(), qPrintable(QStringLiteral("link at case %1: %2").arg(i).arg(safe)));
            }
        text->setProperty("text", safe);
        QCoreApplication::processEvents();
        // Measure the real Qt Quick parser too. No sanitized case may grow
        // to the height of the 997x743 local image positive control.
        const auto width = text->implicitWidth(), height = text->implicitHeight();
        QVERIFY2(height < 743, qPrintable(QStringLiteral("local canary height at %1: %2").arg(i).arg(height)));
        report << QJsonObject{{QStringLiteral("case"), i}, {QStringLiteral("inputSize"), expanded[i].size()},
                              {QStringLiteral("outputSize"), safe.size()}, {QStringLiteral("width"), width},
                              {QStringLiteral("height"), height}};
    }
    // Positive local-file control: proves QNAM cannot detect this load and
    // that dimensions can detect it. It is deliberately not sanitized.
    text->setProperty("text", QStringLiteral("![canary](%1)").arg(local));
    QTRY_VERIFY(text->implicitWidth() >= 997);
    QTRY_VERIFY(text->implicitHeight() >= 743);
    QCOMPARE(factory.requests.size(), 0);
    const auto localWidth = text->implicitWidth(), localHeight = text->implicitHeight();
    text->setProperty("text", QStringLiteral("![remote](https://example.invalid/positive-control.png)"));
    QTRY_COMPARE(factory.requests.size(), 1);
    QCOMPARE(factory.requests.first(), QStringLiteral("https://example.invalid/positive-control.png"));
    QFile evidence(QStringLiteral(A2UI_OUTPUT_DIR "/markdown-corpus.json"));
    QVERIFY(evidence.open(QIODevice::WriteOnly));
    evidence.write(QJsonDocument(QJsonObject{{QStringLiteral("cases"), report}, {QStringLiteral("sanitizedNetworkRequests"), 0},
        {QStringLiteral("positiveRemoteRequests"), QJsonArray::fromStringList(factory.requests)},
        {QStringLiteral("positiveLocalWidth"), localWidth}, {QStringLiteral("positiveLocalHeight"), localHeight}}).toJson());
}

void ContractTest::scaffoldScreenshots()
{
    QDir().mkpath(QStringLiteral(A2UI_OUTPUT_DIR));
    const QStringList names{QStringLiteral("simple-text"), QStringLiteral("row-layout"), QStringLiteral("complex-layout"),
                            QStringLiteral("interactive-button"), QStringLiteral("simple-login-form")};
    for (const auto &name : names) {
        QFile file(QStringLiteral(A2UI_SOURCE_DIR "/third_party/a2ui/catalogs/basic/v1/examples/scaffold-") + name + QStringLiteral(".json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto fixture = QJsonDocument::fromJson(file.readAll()).object();
        QHash<QString, MockSource *> sources;
        QObject owner;
        for (const auto &messageValue : fixture.value(QStringLiteral("messages")).toArray()) {
            const auto message = messageValue.toObject();
            const auto components = message.value(QStringLiteral("updateComponents")).toObject().value(QStringLiteral("components")).toArray();
            for (const auto &value : components) {
                const auto component = value.toObject();
                const auto id = component.value(QStringLiteral("id")).toString();
                auto *source = new MockSource(component.value(QStringLiteral("component")).toString(), id, &owner);
                source->values = component.toVariantMap();
                source->values.remove(QStringLiteral("id"));
                source->values.remove(QStringLiteral("component"));
                // Mock only the already-resolved primitives, children and action tokens.
                // No protocol interpreter or Core substitute is involved.
                if (source->values.value(QStringLiteral("value")).metaType() == QMetaType::fromType<QVariantMap>())
                    source->values[QStringLiteral("value")] = QString{};
                if (source->values.contains(QStringLiteral("action"))) source->values[QStringLiteral("action")] = true;
                sources.insert(id, source);
            }
        }
        for (auto *source : std::as_const(sources)) {
            const auto ids = source->values.value(QStringLiteral("children")).toStringList();
            source->values.remove(QStringLiteral("children"));
            for (const auto &id : ids) source->list.insert(source->list.rowCount(), id, sources.value(id));
            if (source->values.contains(QStringLiteral("child")))
                source->values[QStringLiteral("child")] = QVariant::fromValue<NodeSource *>(sources.value(source->values.value(QStringLiteral("child")).toString()));
        }
        QVERIFY(sources.contains(QStringLiteral("root")));
        Node node(sources.value(QStringLiteral("root")));
        Scene scene(&node);
        for (const auto &mode : {QStringLiteral("light"), QStringLiteral("dark")}) {
            // Explicit host palettes are test setup, never component colors.
            QPalette palette;
            if (mode == QLatin1String("dark")) {
                palette.setColor(QPalette::Window, QColor(QStringLiteral("#20252b")));
                palette.setColor(QPalette::Base, QColor(QStringLiteral("#151a20")));
                palette.setColor(QPalette::Button, QColor(QStringLiteral("#343c46")));
                palette.setColor(QPalette::Text, QColor(QStringLiteral("#f0f2f5")));
                palette.setColor(QPalette::WindowText, QColor(QStringLiteral("#f0f2f5")));
                palette.setColor(QPalette::ButtonText, QColor(QStringLiteral("#f0f2f5")));
                palette.setColor(QPalette::Highlight, QColor(QStringLiteral("#5c9ded")));
                palette.setColor(QPalette::HighlightedText, QColor(QStringLiteral("#10151b")));
                palette.setColor(QPalette::PlaceholderText, QColor(QStringLiteral("#adb5c0")));
            } else {
                palette.setColor(QPalette::Window, Qt::white);
                palette.setColor(QPalette::Base, QColor(QStringLiteral("#f8f9fb")));
                palette.setColor(QPalette::Button, QColor(QStringLiteral("#e8ecf2")));
                palette.setColor(QPalette::Text, QColor(QStringLiteral("#20252b")));
                palette.setColor(QPalette::WindowText, QColor(QStringLiteral("#20252b")));
                palette.setColor(QPalette::ButtonText, QColor(QStringLiteral("#20252b")));
                palette.setColor(QPalette::Highlight, QColor(QStringLiteral("#2464b4")));
                palette.setColor(QPalette::HighlightedText, Qt::white);
            }
            QGuiApplication::setPalette(palette);
            scene.window.setColor(palette.color(QPalette::Window));
            // Root uses the leaf margin too; the host owns its available bounds.
            const qreal margin = scene.root->margin();
            scene.root->setPosition({24 + margin, 24 + margin});
            scene.root->setSize({592 - 2*margin, 432 - 2*margin});
            QVERIFY(QQuickTest::qWaitForPolish(&scene.window, 30000));
            auto image = scene.window.grabWindow();
            QVERIFY(!image.isNull());
            QVERIFY(image.save(QStringLiteral(A2UI_OUTPUT_DIR "/scaffold-") + name + QLatin1Char('-') + mode + QStringLiteral(".png")));
        }
    }
}

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    // The macOS offscreen plugin defaults to an unavailable Sans Serif alias.
    // Supply a real host font so warnings stay failures on every platform.
    const auto families = QFontDatabase::families();
    auto font = QGuiApplication::font();
    if (!families.contains(font.family())) {
        for (const auto &family : {QStringLiteral("Helvetica Neue"), QStringLiteral("DejaVu Sans"), QStringLiteral("Liberation Sans")}) {
            if (families.contains(family)) { font.setFamily(family); break; }
        }
        if (!families.contains(font.family()) && !families.isEmpty()) font.setFamily(families.first());
    }
    QGuiApplication::setFont(font);
    // Optional: keep the window open for inspection.
    if (app.arguments().contains(QStringLiteral("--inspect"))) {
        MockSource root(QStringLiteral("Column"), QStringLiteral("root"));
        MockSource title(QStringLiteral("Text"), QStringLiteral("title"));
        MockSource field(QStringLiteral("TextField"), QStringLiteral("field"));
        MockSource button(QStringLiteral("Button"), QStringLiteral("button"));
        MockSource label(QStringLiteral("Text"), QStringLiteral("label"));
        title.values = {{QStringLiteral("text"), QStringLiteral("## Contract preview")}};
        field.values = {{QStringLiteral("label"), QStringLiteral("Display name")}, {QStringLiteral("value"), QStringLiteral("Example")}};
        label.values = {{QStringLiteral("text"), QStringLiteral("Continue")}};
        button.values = {{QStringLiteral("child"), QVariant::fromValue<NodeSource *>(&label)}, {QStringLiteral("variant"), QStringLiteral("primary")}};
        root.list.insert(0, QStringLiteral("title"), &title); root.list.insert(1, QStringLiteral("field"), &field); root.list.insert(2, QStringLiteral("button"), &button);
        Node node(&root); Scene scene(&node);
        return app.exec();
    }
    ContractTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "tst_contract.moc"
