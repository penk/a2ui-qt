// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <QJsonDocument>
#include <QtQuickTest/quicktest.h>
#include "quick_handlers.h"
#include "e2e_helpers.h"
#include "../quick/pipeline.h"
#include <core/datamodel/datacontext.h>
#include <QAccessible>
#include <quick/contract/temporalvalue.h>
#include <algorithm>
#include <QTextDocument>
#include <QTextBlock>
#include <QTextFragment>
#include <stdexcept>
using namespace quicktest;

namespace conformance {
namespace {
void require(bool condition, const QString &message) { if (!condition) throw std::runtime_error(message.toStdString()); }
// Expected objects are field assertions, arrays are exhaustive and ordered.
void match(QJsonValue actual, QJsonValue expected, const QString &path = {}) {
    if (expected.isObject()) {
        const auto object = expected.toObject();
        if (object.value(QStringLiteral("$match")) == QLatin1String("any")) {
            require(!actual.isNull() && !actual.isUndefined(), path + QStringLiteral(": absent wildcard value")); return;
        }
        require(actual.isObject(), path + QStringLiteral(": expected object"));
        for (auto it = object.begin(); it != object.end(); ++it) match(actual.toObject().value(it.key()), it.value(), path + QLatin1Char('/') + it.key());
    } else if (expected.isArray()) {
        require(actual.isArray() && actual.toArray().size() == expected.toArray().size(), path + QStringLiteral(": array length differs"));
        for (int i=0; i<expected.toArray().size(); ++i) match(actual.toArray()[i], expected.toArray()[i], path + QStringLiteral("/%1").arg(i));
    } else if (path.endsWith(QLatin1String("/message")) && expected.isString()) {
        require(actual.toString().contains(expected.toString()), path + QStringLiteral(": message differs: ") + actual.toString());
    } else require(actual == expected, path + QStringLiteral(": expected ") + QString::fromUtf8(QJsonDocument(QJsonArray{expected}).toJson(QJsonDocument::Compact))
        + QStringLiteral(", got ") + QString::fromUtf8(QJsonDocument(QJsonArray{actual}).toJson(QJsonDocument::Compact)));
}
QList<NodeView *> children(NodeView *parent) {
    QList<NodeView *> result;
    for (auto *view : views(parent)) {
        if (view == parent) continue;
        for (auto *ancestor = contract::ViewContext::parentItem(view); ancestor;
             ancestor = contract::ViewContext::parentItem(ancestor)) {
            if (auto *logicalParent = qobject_cast<NodeView *>(ancestor)) {
                if (logicalParent == parent) result << view;
                break;
            }
        }
    }
    if (parent->facade() && parent->facade()->type() == QLatin1String("List")) {
        const bool horizontal = parent->facade()->props().value(QStringLiteral("direction")) == QLatin1String("horizontal");
        std::sort(result.begin(), result.end(), [parent, horizontal](NodeView *a, NodeView *b) {
            const auto pa = a->mapToItem(parent, {0,0}), pb = b->mapToItem(parent, {0,0});
            return horizontal ? pa.x() < pb.x() : pa.y() < pb.y();
        });
    }
    return result;
}
QJsonObject probe(NodeView *view, bool transcript = false) {
    require(view, QStringLiteral("Missing rendered node"));
    QJsonObject result{{QStringLiteral("id"), view->facade() ? view->facade()->componentId() : QStringLiteral("root")},
        {QStringLiteral("type"), view->facade() ? view->facade()->type() : QString{}},
        {QStringLiteral("state"), view->stateName()}, {QStringLiteral("occupiesLayout"), view->hasContents()}};
    auto *item = view->implementation();
    if (item) {
        if (view->facade()->type() == QLatin1String("Text")) {
            QTextDocument document; document.setMarkdown(item->property("text").toString());
            result[QStringLiteral("text")] = document.toPlainText();
            // Transcript trees retain Markdown source. Read the actual native
            // Label input, not a Core property or the incoming fixture.
            if (transcript) {
                auto *label = item->property("contentItem").value<QQuickItem *>();
                require(label && label->property("text").isValid(), QStringLiteral("Missing native Text label"));
                require(label->property("textFormat").toInt() == Qt::MarkdownText, QStringLiteral("Text is not drawn as Markdown"));
                result[QStringLiteral("text")] = label->property("text").toString();
            }
        }
        if (view->facade()->type() == QLatin1String("Divider")) result[QStringLiteral("axis")] = item->property("axis").toString();
        if (view->facade()->type() == QLatin1String("StatusBadge")) result[QStringLiteral("badgeText")] = item->property("badgeText").toString();
        if (view->facade()->type() == QLatin1String("TextField")) {
            auto *input = item->property("input").value<QObject *>();
            require(input, QStringLiteral("TextField missing native input"));
            result[QStringLiteral("value")] = input->property("text").toString();
        }
        const auto type = view->facade()->type();
        if (transcript && (type == QLatin1String("TextField") || type == QLatin1String("DateTimeInput"))) {
            auto *content = item->property("contentItem").value<QQuickItem *>();
            require(content && !content->childItems().isEmpty(), QStringLiteral("Missing native field label"));
            auto *label = content->childItems().first();
            require(label->property("text").isValid(), QStringLiteral("Missing native label text"));
            result[QStringLiteral("label")] = label->property("text").toString();
        }
        if (transcript) result[QStringLiteral("disabled")] = !item->isEnabled();
        if (type == QLatin1String("Image") || type == QLatin1String("Video") || type == QLatin1String("AudioPlayer"))
            result[QStringLiteral("url")] = item->property("url").toString();
        if (type == QLatin1String("Icon")) result[QStringLiteral("name")] = item->property("name").toString();
        if (type == QLatin1String("CheckBox") || type == QLatin1String("Slider")) {
            auto *control = item->property("control").value<QObject *>();
            require(control, QStringLiteral("Missing native selection control"));
            result[QStringLiteral("value")] = QJsonValue::fromVariant(control->property(type == QLatin1String("CheckBox") ? "checked" : "value"));
        } else if (type == QLatin1String("ChoicePicker")) {
            QJsonArray selected;
            std::function<void(QQuickItem *)> collect = [&](QQuickItem *i) {
                if (i->property("optionValue").isValid() && i->property("checked").toBool()) selected << i->property("optionValue").toString();
                for (auto *child : i->childItems()) collect(child);
            }; collect(item); result[QStringLiteral("value")] = selected;
        } else if (type == QLatin1String("DateTimeInput")) {
            const bool date = item->property("dateEnabled").toBool(), time = item->property("timeEnabled").toBool();
            auto *d = item->findChild<QQuickItem *>(date ? QStringLiteral("input") : QStringLiteral("dateInput"));
            auto *t = item->findChild<QQuickItem *>(date ? QStringLiteral("timeInput") : QStringLiteral("input"));
            require(d && t, QStringLiteral("Missing native temporal editors"));
            const auto wire = contract::TemporalValue().edit(d->property("text").toString(),t->property("text").toString(),date,time,
                item->property("wire").toString(),{},{});
            require(wire.value(QStringLiteral("valid")).toBool(), QStringLiteral("Invalid rendered temporal value"));
            result[QStringLiteral("value")] = wire.value(QStringLiteral("value")).toString();
        }
        if (auto *messages = item->property("checkMessages").value<QObject *>()) {
            result[QStringLiteral("isValid")] = item->property("isValid").toBool();
            result[QStringLiteral("validationResults")] = QJsonValue::fromVariant(messages->property("results"));
            QJsonArray hints, renderedErrors;
            QList<QQuickItem *> labels;
            std::function<void(QQuickItem *)> collect = [&](QQuickItem *parent) { for (auto *child : parent->childItems()) { labels << child; collect(child); } };
            if (auto *visual = qobject_cast<QQuickItem *>(messages)) collect(visual);
            for (auto *label : labels) {
                if (label->isVisible() && label->property("text").isValid() && !label->property("hint").isValid())
                    renderedErrors << label->property("text").toString();
                if (label->isVisible() && label->property("hint").toBool()) {
                    auto text = label->property("text").toString();
                    text.remove(QRegularExpression(QStringLiteral("^(Warning|Info): ")));
                    hints << text;
                }
            }
            result[QStringLiteral("validationErrors")] = renderedErrors;
            result[QStringLiteral("hints")] = hints;
        }
    }
    QJsonArray nested;
    for (auto *child : children(view)) nested << probe(child, transcript);
    result[QStringLiteral("children")] = nested;
    return result;
}
void accessible(Pipeline &p, QJsonObject expected) {
    for (auto it = expected.begin(); it != expected.end(); ++it) {
        auto *v = p.node(it.key()); require(v && v->accessibilityTarget(), QStringLiteral("Missing accessible target ") + it.key());
        auto *interface = QAccessible::queryAccessibleInterface(v->accessibilityTarget());
        require(interface, QStringLiteral("No native accessible interface ") + it.key());
        auto *bridge = v->accessibilityBridge(); require(bridge, QStringLiteral("Missing accessibility bridge"));
        auto *attached = bridge->property("attached").value<QObject *>(); require(attached, QStringLiteral("Missing Accessible attached properties"));
        QJsonObject actual{{QStringLiteral("label"), interface->text(QAccessible::Name)}, {QStringLiteral("description"), interface->text(QAccessible::Description)},
            {QStringLiteral("hidden"), attached->property("ignored").toBool()},
            {QStringLiteral("live"), bridge->property("live").toString()}};
        if (interface->role() == QAccessible::Button) actual[QStringLiteral("role")] = QStringLiteral("button");
        else if (interface->role() == QAccessible::EditableText) actual[QStringLiteral("role")] = QStringLiteral("textbox");
        else if (interface->role() == QAccessible::CheckBox) {
            actual[QStringLiteral("role")] = QStringLiteral("checkbox");
            actual[QStringLiteral("checked")] = bool(interface->state().checked);
        } else if (interface->role() == QAccessible::Grouping && v->facade()->type() == QLatin1String("ChoicePicker")) {
            // Qt exposes radio groups as Grouping with RadioButton children.
            // Verify both native roles before mapping to the corpus vocabulary.
            bool radio = false;
            std::function<void(QQuickItem *)> check = [&](QQuickItem *i) {
                if (i->property("optionValue").isValid()) {
                    auto *a = QAccessible::queryAccessibleInterface(i);
                    require(a && a->role() == QAccessible::RadioButton, QStringLiteral("Non-radio option in exclusive group: %1, role %2").arg(QString::fromLatin1(i->metaObject()->className())).arg(a ? int(a->role()) : -1)); radio = true;
                }
                for (auto *child : i->childItems()) check(child);
            }; check(v->implementation());
            require(radio, QStringLiteral("No native radio choices"));
            actual[QStringLiteral("role")] = QStringLiteral("radiogroup");
        }
        match(actual, it.value(), it.key());
    }
}
// Adapter harness guide fixture function, registered only in this test process.
Catalog fixtureCatalog() {
    const auto base = Catalog::basic(); auto doc = base.api().document(); auto fs = doc.value(QStringLiteral("functions")).toObject();
    fs[QStringLiteral("incrementCounter")] = json(R"({"type":"object","returnType":"void","properties":{"@call":{"const":"incrementCounter"},"args":{"type":"object","properties":{"path":{"type":"string"},"step":{"$ref":"common_types.json#/$defs/DynamicNumber"}},"required":["path","step"]}},"required":["@call","args"]})");
    doc[QStringLiteral("functions")] = fs;
    auto defs = doc.value(QStringLiteral("$defs")).toObject(); auto any = defs.value(QStringLiteral("anyFunction")).toObject(); auto alternatives = any.value(QStringLiteral("oneOf")).toArray();
    alternatives << QJsonObject{{QStringLiteral("$ref"), QStringLiteral("#/functions/incrementCounter")}};
    any[QStringLiteral("oneOf")] = alternatives; defs[QStringLiteral("anyFunction")] = any; doc[QStringLiteral("$defs")] = defs;
    QMap<QString, FunctionImplementation> functions;
    for (const auto &name : base.api().functions().keys()) functions.insert(name, *base.implementation(name));
    functions.insert(QStringLiteral("incrementCounter"), [](const QJsonObject &args, FunctionInvocationContext &context) -> FunctionResult {
        const auto path = args.value(QStringLiteral("path")).toString(); context.data.set(path, dynamicNumber(context.read(path)) + dynamicNumber(args.value(QStringLiteral("step")))); return QJsonValue(QJsonValue::Null);
    });
    return Catalog(CatalogApi::fromJson(doc), functions);
}
Outcome markdown(const Case &test) {
    Pipeline p;
    p.process(create(QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("root")},
        {QStringLiteral("component"), QStringLiteral("Text")}, {QStringLiteral("text"), test.data.value(QStringLiteral("markdown"))}}}));
    QTest::qWait(25);
    auto *root = p.item(QStringLiteral("root")); require(root, QStringLiteral("No rendered Text"));
    auto *label = root->property("contentItem").value<QQuickItem *>(); require(label, QStringLiteral("No native text item"));
    // Qt Quick Text has no public QTextDocument accessor. Inspect its actual
    // sanitized text with Qt's public Markdown parser and assert native geometry.
    // No private Text APIs, source fixture reparsing, or fabricated format flags.
    QTextDocument parsed;
    parsed.setMarkdown(label->property("text").toString());
    auto *document = &parsed;
    require(document->toPlainText().simplified() == test.data.value(QStringLiteral("expectVisibleText")).toString(), QStringLiteral("Visible Markdown text differs: ") + document->toPlainText());
    QSet<QString> present;
    for (auto block = document->begin(); block.isValid(); block = block.next()) {
        if (block.blockFormat().headingLevel()) present.insert(QStringLiteral("heading"));
        if (block.textList()) present.insert(QStringLiteral("list_item"));
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto format = it.fragment().charFormat();
            if (format.fontItalic()) present.insert(QStringLiteral("emphasis"));
            if (format.fontWeight() >= QFont::Bold) present.insert(QStringLiteral("strong"));
            if (format.fontFixedPitch()) present.insert(QStringLiteral("code"));
            if (format.isImageFormat()) present.insert(QStringLiteral("image"));
            if (format.isAnchor() && !format.anchorHref().isEmpty()) present.insert(QStringLiteral("link"));
        }
    }
    // Raw HTML must survive literally; the native document has no active
    // anchor/image formats. Also reject active HTML in the actual QML text.
    if (label->property("text").toString().contains(QRegularExpression(QStringLiteral("(?<!\\\\)<[A-Za-z/]")))) present.insert(QStringLiteral("html"));
    for (const auto &v : test.data.value(QStringLiteral("expectPresent")).toArray()) require(present.contains(v.toString()), QStringLiteral("Missing Markdown feature: ") + v.toString());
    for (const auto &v : test.data.value(QStringLiteral("expectAbsent")).toArray()) require(!present.contains(v.toString()), QStringLiteral("Forbidden Markdown feature: ") + v.toString());
    require(root->width() > 0 && root->height() > 0 && label->property("contentWidth").toReal() > 0, QStringLiteral("Markdown has no geometry"));
    require(p.warnings.isEmpty(), p.warnings.join(QLatin1Char('\n')));
    return {QStringLiteral("passed"), {}};
}
void editText(Pipeline &p, QQuickItem *field, const QString &text) {
    require(field, QStringLiteral("Missing native editor"));
    field->forceActiveFocus();
    QTest::keyClick(&p.window, Qt::Key_A, Qt::ControlModifier);
    for (auto c : text) QTest::keyClick(&p.window, c.toLatin1());
    QTest::keyClick(&p.window, Qt::Key_Return);
    settle();
}
bool nativeInput(Pipeline &p, const QString &id, const QJsonValue &value) {
    auto *item = p.item(id); if (!item) return false;
    const auto type = p.node(id)->facade()->type();
    if (type == QLatin1String("TextField")) return p.input(id,value.toString());
    if (type == QLatin1String("Tabs")) {
        auto *bar = item->property("bar").value<QQuickItem *>();
        if (!bar || value.toInt(-1) < 0 || value.toInt() >= bar->property("count").toInt()) return false;
        auto *button = qvariant_cast<QQuickItem *>(QVariant{});
        const int index = value.toInt();
        if (!QMetaObject::invokeMethod(bar, "itemAt", Q_RETURN_ARG(QQuickItem *, button), Q_ARG(int, index)) || !button) return false;
        button->forceActiveFocus();
        QTest::keyClick(&p.window, Qt::Key_Space);
        settle();
        return true;
    }
    if (type == QLatin1String("CheckBox")) {
        auto *c = item->property("control").value<QQuickItem *>(); if (!c) return false;
        c->forceActiveFocus();
        if (c->property("checked").toBool() != value.toBool()) QTest::keyClick(&p.window,Qt::Key_Space);
    } else if (type == QLatin1String("ChoicePicker")) {
        QList<QQuickItem *> choices;
        std::function<void(QQuickItem *)> walk = [&](QQuickItem *i) {
            if (i->property("optionValue").isValid()) choices << i;
            for (auto *c : i->childItems()) walk(c);
        }; walk(item);
        for (auto *c : choices) {
            const bool wanted = value.toArray().contains(c->property("optionValue").toString());
            if (wanted != c->property("checked").toBool() && (wanted || item->property("multiple").toBool())) {
                c->forceActiveFocus(); QTest::keyClick(&p.window,Qt::Key_Space); settle();
            }
        }
    } else if (type == QLatin1String("Slider")) {
        auto *c = item->property("control").value<QQuickItem *>(); if (!c) return false;
        c->forceActiveFocus();
        // The native slider uses 0.1 increments when stepSize is zero.
        for (int i=0; i<10000 && qAbs(c->property("value").toDouble()-value.toDouble())>1e-8; ++i) {
            const auto before = c->property("value").toDouble();
            QTest::keyClick(&p.window,before<value.toDouble() ? Qt::Key_Right : Qt::Key_Left);
            if (qFuzzyCompare(before,c->property("value").toDouble())) break;
        }
        require(qAbs(c->property("value").toDouble()-value.toDouble())<1e-8,QStringLiteral("Native slider cannot reach input"));
    } else if (type == QLatin1String("DateTimeInput")) {
        const bool date = item->property("dateEnabled").toBool(), time = item->property("timeEnabled").toBool();
        const auto display = contract::TemporalValue().describe(value.toString(),date,time,{},{});
        require(display.value(QStringLiteral("valid")).toBool(),QStringLiteral("Invalid temporal input fixture"));
        if (date) editText(p,item->findChild<QQuickItem *>(QStringLiteral("input")),display.value(QStringLiteral("dateText")).toString());
        if (time) editText(p,item->findChild<QQuickItem *>(date ? QStringLiteral("timeInput") : QStringLiteral("input")),display.value(QStringLiteral("timeText")).toString());
    } else return false;
    settle(); return true;
}
Outcome run(const Case &test) {
    // Adapter cases exercise resolver fallbacks by default. A present Core
    // validation config intentionally rejects cycles before they can mount.
    // The upstream harness guide requests strict validation only when specified.
    Pipeline p(test.data.value(QStringLiteral("strictMode")) != QJsonValue(true), fixtureCatalog(),
               test.data.value(QStringLiteral("strictMode")) == QJsonValue(true));
    for (const auto &entry : test.data.value(QStringLiteral("catalogs")).toArray()) {
        const auto doc = entry.toObject();
        auto catalog = Catalog(CatalogApi::fromJson(doc));
        for (auto it = catalog.api().components().cbegin(); it != catalog.api().components().cend(); ++it)
            ImplementationRegistry::forEngine(&p.engine).registerComponent(catalog.api().id(), {it.value(),
                QUrl::fromLocalFile(QStringLiteral(A2UI_SOURCE_DIR "/tests/quick/StatusBadge.qml")), {}});
        p.processor->addCatalog(std::move(catalog));
    }
    QString lastCallId;
    const auto resolveRefs = [&](auto &&self, QJsonValue value) -> QJsonValue {
        if (value.isObject()) {
            auto object = value.toObject();
            if (object.size() == 1 && object.value(QStringLiteral("$ref")) == QLatin1String("lastCallId")) {
                require(!lastCallId.isEmpty(), QStringLiteral("lastCallId referenced before a call"));
                return lastCallId;
            }
            for (auto it = object.begin(); it != object.end(); ++it) it.value() = self(self, it.value());
            return object;
        }
        if (value.isArray()) { auto array = value.toArray(); for (qsizetype i = 0; i < array.size(); ++i) array[i] = self(self, array[i]); return array; }
        return value;
    };
    QMap<QString, QPointer<QQuickItem>> identities;
    QMap<QString, QPointer<ComponentNode>> nodes;
    auto steps = test.data.value(QStringLiteral("steps")).toArray();
    if (steps.isEmpty()) steps << QJsonObject{{QStringLiteral("messages"), test.data.value(QStringLiteral("messages"))}, {QStringLiteral("assertions"), test.data.value(QStringLiteral("assertions"))}};
    for (const auto &value : steps) {
        const auto step = value.toObject(); p.clearEvents();
        const auto op = step.value(QStringLiteral("op")).toString();
        if (op == QLatin1String("process_messages") || (op.isEmpty() && step.contains(QStringLiteral("messages")))) p.process(resolveRefs(resolveRefs, step.value(QStringLiteral("messages"))));
        else if (op == QLatin1String("user_input")) require(nativeInput(p, step.value(QStringLiteral("targetNode")).toString(), step.value(QStringLiteral("inputValue"))), QStringLiteral("Native input failed"));
        else if (op == QLatin1String("user_gesture")) require(p.click(step.value(QStringLiteral("targetNode")).toString()), QStringLiteral("Native gesture failed"));
        else if (op == QLatin1String("programmatic_invoke")) {
            auto *v = p.node(step.value(QStringLiteral("targetNode")).toString()); require(v && v->coreNode(), QStringLiteral("No action node")); v->coreNode()->invokeAction(QStringLiteral("action")); settle();
        } else if (op == QLatin1String("unmount_surface")) p.surface->setSurface(nullptr);
        else require(false, QStringLiteral("Unsupported Quick operation ") + op);
        for (const auto &sent : std::as_const(p.outbound)) {
            const auto id = sent.toObject().value(QStringLiteral("callAgentFunction")).toObject().value(QStringLiteral("functionCallId")).toString();
            if (!id.isEmpty()) lastCallId = id;
        }
        require(QQuickTest::qWaitForPolish(&p.window, 30000), QStringLiteral("Native layout did not finish"));
        if (step.contains(QStringLiteral("expectViewTree"))) {
            QString failure;
            const bool matched = QTest::qWaitFor([&] {
                try {
                    require(p.surface && SurfaceContext::get(p.surface), QStringLiteral("No mounted view"));
                    match(probe(SurfaceContext::get(p.surface)->rootView), step.value(QStringLiteral("expectViewTree")), QStringLiteral("expectViewTree"));
                    return true;
                } catch (const std::exception &error) {
                    failure = QString::fromUtf8(error.what());
                    return false;
                }
            }, 30000);
            require(matched, failure);
        }
        for (auto it = step.begin(); it != step.end(); ++it) {
            const auto key = it.key();
            if (key == QLatin1String("expectViewTree")) {
                require(p.surface && SurfaceContext::get(p.surface), QStringLiteral("No mounted view"));
                match(probe(SurfaceContext::get(p.surface)->rootView), it.value(), key);
            } else if (key == QLatin1String("expectThemeAbsent")) {
                require(it.value() == true && p.model() && !p.model()->property("theme").isValid() && !p.surface->property("theme").isValid(), QStringLiteral("Surface exposes theme"));
            } else if (key == QLatin1String("expectDataModel")) {
                require(p.model() && p.model()->dataModel().jsonSnapshot() == it.value(), QStringLiteral("Whole data model differs after ") + step.value(QStringLiteral("targetNode")).toString() + QStringLiteral(": actual=") + QString::fromUtf8(QJsonDocument(p.model()->dataModel().jsonSnapshot().toObject()).toJson(QJsonDocument::Compact)) + QStringLiteral(" expected=") + QString::fromUtf8(QJsonDocument(it.value().toObject()).toJson(QJsonDocument::Compact)));
            } else if (key == QLatin1String("expectActions")) match(p.actions, it.value(), key);
            else if (key == QLatin1String("expectErrors")) match(p.errors, it.value(), key);
            else if (key == QLatin1String("expectOutbound")) match(p.outbound, it.value(), key);
            else if (key == QLatin1String("expectAccessibilityTree")) accessible(p, it.value().toObject());
            else if (key == QLatin1String("expectActiveSubscriptions")) require((p.model() ? p.model()->subscriptionStats().total() : 0) == it.value().toInt(), QStringLiteral("Subscription ledger differs"));
            else if (key == QLatin1String("expectSurfaceRemoved")) require(!p.model() && !p.surface->ready(), QStringLiteral("Surface still mounted"));
            else if (key == QLatin1String("expectSameViewIdentity") || key == QLatin1String("expectNewViewIdentity")) {
                for (const auto &address : it.value().toArray()) {
                    auto *current = p.node(address.toString());
                    if (!current && address.toString().startsWith(QLatin1String("root/children/"))) {
                        const int i = address.toString().section(QLatin1Char('/'), 2, 2).toInt();
                        const auto list = children(SurfaceContext::get(p.surface)->rootView); if (i < list.size()) current = list[i];
                    }
                    require(current && identities.contains(address.toString()), QStringLiteral("Unknown identity address ") + address.toString());
                    const bool same = identities.value(address.toString()) == current->implementation();
                    require(same == (key == QLatin1String("expectSameViewIdentity")), QStringLiteral("View identity differs"));
                }
            } else if (key == QLatin1String("expectDisposedNodes")) {
                for (const auto &id : it.value().toArray()) require(nodes.contains(id.toString()) && (!nodes.value(id.toString()) || nodes.value(id.toString())->disposed()), QStringLiteral("Node not disposed"));
            } else if (key == QLatin1String("assertions")) {
                auto assertions = it.value().toObject();
                for (auto a = assertions.begin(); a != assertions.end(); ++a) {
                    if (a.key() == QLatin1String("accessibilityTree")) accessible(p, a.value().toObject());
                    // axe-core runs only in web adapters. Native equivalents
                    // below assert name/hidden/attribute behavior on Qt targets.
                    else if (a.key() == QLatin1String("axeCore")) {
                        const QSet<QString> rules{QStringLiteral("button-name"), QStringLiteral("aria-valid-attr-value"), QStringLiteral("aria-allowed-attr"), QStringLiteral("aria-hidden-focus")};
                        for (const auto &rule : a.value().toArray()) require(rules.contains(rule.toString()), QStringLiteral("Unknown native accessibility rule ") + rule.toString());
                        for (auto *v : views(p.surface)) {
                            if (v->facade()->type() == QLatin1String("Button")) {
                                auto *iface = QAccessible::queryAccessibleInterface(v->accessibilityTarget());
                                require(iface && !iface->text(QAccessible::Name).isEmpty(), QStringLiteral("Native button has no accessible name"));
                            }
                            if (v->accessibilityHidden() && v->accessibilityTarget())
                                require(!v->accessibilityTarget()->activeFocusOnTab() && !v->accessibilityTarget()->hasActiveFocus(), QStringLiteral("Hidden accessible target can focus"));
                        }
                    } else require(false, QStringLiteral("Unknown accessibility assertion"));
                }
            } else require(QStringList{QStringLiteral("op"), QStringLiteral("messages"), QStringLiteral("targetNode"), QStringLiteral("inputValue"), QStringLiteral("userActivation")}.contains(key), QStringLiteral("Unsupported Quick assertion ") + key);
        }
        require(p.warnings.isEmpty(), p.warnings.join(QLatin1Char('\n')));
        for (auto *v : views(p.surface)) if (v->facade()) {
            identities[v->facade()->componentId()] = v->implementation(); nodes[v->facade()->componentId()] = v->coreNode();
            if (v == SurfaceContext::get(p.surface)->rootView) {
                const auto list = children(v);
                for (int i = 0; i < list.size(); ++i) identities[QStringLiteral("root/children/%1").arg(i)] = list[i]->implementation();
            }
        }
    }
    auto *model = p.model(); if (p.surface) p.surface->setSurface(nullptr);
    require(!model || model->subscriptionStats().total() == 0, QStringLiteral("Unmount leaked subscriptions"));
    return {QStringLiteral("passed"), test.data.value(QStringLiteral("action")) == QLatin1String("accessibility_check")
        ? QStringLiteral("Native Qt accessibility assertions passed; axe-core is web-only and is not executed") : QString{}};
}
}
namespace e2e {
namespace {
void known(const QJsonObject &object, const QStringList &keys, const QString &where)
{
    for (auto it = object.begin(); it != object.end(); ++it)
        require(keys.contains(it.key()), where + QStringLiteral(": unknown key ") + it.key());
}
void knownTree(const QJsonObject &tree)
{
    known(tree, {QStringLiteral("id"), QStringLiteral("type"), QStringLiteral("text"),
        QStringLiteral("label"), QStringLiteral("value"), QStringLiteral("disabled"),
        QStringLiteral("children")}, QStringLiteral("expectViewTree"));
    require(tree.value(QStringLiteral("id")).isString() && tree.value(QStringLiteral("type")).isString(),
            QStringLiteral("View node needs id and type"));
    for (const auto &child : tree.value(QStringLiteral("children")).toArray()) {
        require(child.isObject(), QStringLiteral("Non-object view child"));
        knownTree(child.toObject());
    }
}
void checkUiOp(const QJsonObject &op)
{
    known(op, {QStringLiteral("op"), QStringLiteral("surfaceId"), QStringLiteral("targetNode"),
        QStringLiteral("inputValue"), QStringLiteral("userActivation")}, QStringLiteral("uiOp"));
    const auto operation = op.value(QStringLiteral("op")).toString();
    require(QStringList{QStringLiteral("user_input"), QStringLiteral("user_gesture"), QStringLiteral("programmatic_invoke")}
        .contains(operation), QStringLiteral("Unknown uiOp"));
    const auto activation = op.value(QStringLiteral("userActivation"));
    if (!activation.isUndefined()) {
        require(activation.isBool(), QStringLiteral("userActivation must be boolean"));
        require(activation.toBool() == (operation != QLatin1String("programmatic_invoke")),
                QStringLiteral("userActivation contradicts uiOp ") + operation);
    }
}
void matchTree(const QJsonObject &actual, const QJsonObject &expected)
{
    auto fields = expected;
    fields.remove(QStringLiteral("children"));
    if (expected.value(QStringLiteral("type")) == QLatin1String("Text") && fields.contains(QStringLiteral("text"))) {
        assertMarkdownText(actual.value(QStringLiteral("text")).toString(), fields.take(QStringLiteral("text")).toString());
    }
    match(actual, fields, QStringLiteral("expectViewTree/") + expected.value(QStringLiteral("id")).toString());
    const auto expectedChildren = expected.value(QStringLiteral("children")).toArray();
    const auto actualChildren = actual.value(QStringLiteral("children")).toArray();
    require(actualChildren.size() == expectedChildren.size(), QStringLiteral("View children differ"));
    for (qsizetype i = 0; i < expectedChildren.size(); ++i)
        matchTree(actualChildren[i].toObject(), expectedChildren[i].toObject());
}
void exact(QJsonValue actual, QJsonValue expected, const QString &path)
{
    if (expected.isObject()) {
        const auto object = expected.toObject();
        if (object.size() == 1 && object.value(QStringLiteral("$match")) == QLatin1String("any")) {
            require(!actual.isNull() && !actual.isUndefined(), path + QStringLiteral(": absent wildcard"));
            return;
        }
        require(actual.isObject() && actual.toObject().keys() == object.keys(), path + QStringLiteral(": object keys differ"));
        for (auto it = object.begin(); it != object.end(); ++it)
            exact(actual.toObject().value(it.key()), it.value(), path + QLatin1Char('/') + it.key());
    } else if (expected.isArray()) {
        require(actual.isArray() && actual.toArray().size() == expected.toArray().size(), path + QStringLiteral(": array length differs"));
        for (qsizetype i = 0; i < expected.toArray().size(); ++i)
            exact(actual.toArray()[i], expected.toArray()[i], path + QStringLiteral("/%1").arg(i));
    } else {
        require(actual == expected, path + QStringLiteral(": value differs; actual=")
                + QString::fromUtf8(QJsonDocument(QJsonArray{actual}).toJson(QJsonDocument::Compact)));
    }
}
}
QJsonObject markdownText(const QString &source)
{
    QTextDocument document;
    document.setMarkdown(source);
    QJsonArray blocks;
    for (auto block = document.begin(); block.isValid(); block = block.next()) {
        QJsonArray spans;
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto fragment = it.fragment();
            const auto format = fragment.charFormat();
            const bool emphasis = format.fontItalic(), strong = format.fontWeight() >= QFont::Bold;
            if (!emphasis && !strong) continue;
            const int start = fragment.position() - block.position(), length = fragment.length();
            // Fragment boundaries can differ after escaping without changing
            // visible formatting. Canonicalize adjacent equal spans.
            if (!spans.isEmpty()) {
                auto previous = spans.last().toObject();
                if (previous.value(QStringLiteral("start")).toInt() + previous.value(QStringLiteral("length")).toInt() == start
                    && previous.value(QStringLiteral("emphasis")).toBool() == emphasis
                    && previous.value(QStringLiteral("strong")).toBool() == strong) {
                    previous[QStringLiteral("length")] = previous.value(QStringLiteral("length")).toInt() + length;
                    spans[spans.size() - 1] = previous;
                    continue;
                }
            }
            spans << QJsonObject{{QStringLiteral("start"), start}, {QStringLiteral("length"), length},
                {QStringLiteral("emphasis"), emphasis}, {QStringLiteral("strong"), strong}};
        }
        blocks << QJsonObject{{QStringLiteral("text"), block.text()},
            {QStringLiteral("headingLevel"), block.blockFormat().headingLevel()}, {QStringLiteral("spans"), spans}};
    }
    return {{QStringLiteral("text"), document.toPlainText()}, {QStringLiteral("blocks"), blocks}};
}
QJsonObject renderedText(Pipeline &p, const QString &id)
{
    auto *item = p.item(id);
    auto *label = item ? item->property("contentItem").value<QQuickItem *>() : nullptr;
    require(label && label->property("text").isValid(), QStringLiteral("Missing native Text label: ") + id);
    require(label->property("textFormat").toInt() == Qt::MarkdownText, QStringLiteral("Text is not drawn as Markdown: ") + id);
    return markdownText(label->property("text").toString());
}
void assertMarkdownText(const QString &actual, const QString &expected)
{
    require(markdownText(actual) == markdownText(expected), QStringLiteral("Rendered Markdown differs: actual=") + actual
            + QStringLiteral(" expected=") + expected);
}
void assertScenario(const QJsonObject &scenario)
{
    known(scenario, {QStringLiteral("name"), QStringLiteral("description"), QStringLiteral("action"),
        QStringLiteral("protocolVersion"), QStringLiteral("catalogPaths"), QStringLiteral("formats"),
        QStringLiteral("source"), QStringLiteral("turns")}, QStringLiteral("scenario"));
    require(scenario.value(QStringLiteral("action")) == QLatin1String("e2e_scenario"), QStringLiteral("Unknown scenario action"));
    known(scenario.value(QStringLiteral("source")).toObject(), {QStringLiteral("kind"), QStringLiteral("from"),
        QStringLiteral("model"), QStringLiteral("recordedAt")}, QStringLiteral("source"));
    require(!scenario.value(QStringLiteral("turns")).toArray().isEmpty(), QStringLiteral("Empty scenario"));
    require(!scenario.value(QStringLiteral("catalogPaths")).toArray().isEmpty(), QStringLiteral("Missing catalogs"));
    for (const auto &raw : scenario.value(QStringLiteral("turns")).toArray()) {
        require(raw.isObject(), QStringLiteral("Non-object turn"));
        const auto turn = raw.toObject();
        known(turn, {QStringLiteral("userText"), QStringLiteral("modelChunks"), QStringLiteral("expectWire"),
            QStringLiteral("expectViewTree"), QStringLiteral("expectErrors"), QStringLiteral("uiOps"),
            QStringLiteral("expectDataModel"), QStringLiteral("expectOutbound")}, QStringLiteral("turn"));
        for (const auto &part : turn.value(QStringLiteral("expectWire")).toArray()) {
            require(part.isObject(), QStringLiteral("Non-object wire part"));
            known(part.toObject(), {QStringLiteral("text"), QStringLiteral("a2ui")}, QStringLiteral("wire part"));
        }
        const auto trees = turn.value(QStringLiteral("expectViewTree")).toObject();
        for (const auto &tree : trees) {
            require(tree.isNull() || tree.isObject(), QStringLiteral("Invalid view expectation"));
            if (tree.isObject()) knownTree(tree.toObject());
        }
        for (const auto &op : turn.value(QStringLiteral("uiOps")).toArray()) {
            require(op.isObject(), QStringLiteral("Non-object uiOp"));
            checkUiOp(op.toObject());
        }
        for (const auto &error : turn.value(QStringLiteral("expectErrors")).toArray())
            known(error.toObject(), {QStringLiteral("code"), QStringLiteral("surfaceId"), QStringLiteral("message"),
                QStringLiteral("functionCallId"), QStringLiteral("path")}, QStringLiteral("expectErrors"));
    }
}
void assertViewTrees(Pipeline &p, const QJsonObject &trees)
{
    for (auto it = trees.begin(); it != trees.end(); ++it) {
        auto *model = p.processor->model().surface(it.key());
        if (it.value().isNull()) {
            require(!model, QStringLiteral("Expected absent surface ") + it.key());
            require(!p.surface || !p.surface->surface() || p.surface->surface()->id() != it.key(), QStringLiteral("Absent surface still mounted"));
            continue;
        }
        require(model, QStringLiteral("Missing surface ") + it.key());
        if (!p.surface || p.surface->surface() != model) p.mount(model);
        // A rendered tree can have its text before native positioners polish.
        // Observe an event-loop frame before using real click coordinates.
        QSignalSpy frame(&p.window, &QQuickWindow::afterAnimating);
        p.window.requestUpdate();
        require(QTest::qWaitFor([&] { return !frame.isEmpty(); }, 2000), QStringLiteral("No native layout frame"));
        QString failure;
        const bool matched = QTest::qWaitFor([&] {
            try {
                require(SurfaceContext::get(p.surface), QStringLiteral("No native view context"));
                matchTree(probe(SurfaceContext::get(p.surface)->rootView, true), it.value().toObject());
                return true;
            } catch (const std::exception &error) { failure = QString::fromUtf8(error.what()); return false; }
        }, 2000);
        require(matched, failure);
    }
}
void applyUiOp(Pipeline &p, const QJsonObject &op)
{
    checkUiOp(op);
    auto *model = p.processor->model().surface(op.value(QStringLiteral("surfaceId")).toString());
    require(model, QStringLiteral("uiOp surface missing"));
    if (!p.surface || p.surface->surface() != model) p.mount(model);
    const auto id = op.value(QStringLiteral("targetNode")).toString();
    const auto operation = op.value(QStringLiteral("op")).toString();
    if (operation == QLatin1String("user_input"))
        require(nativeInput(p, id, op.value(QStringLiteral("inputValue"))), QStringLiteral("Native input failed: ") + id);
    else if (operation == QLatin1String("user_gesture"))
        require(p.click(id), QStringLiteral("Native click failed: ") + id);
    else if (operation == QLatin1String("programmatic_invoke")) {
        auto *v = p.node(id);
        require(v && v->coreNode(), QStringLiteral("Missing action target"));
        v->coreNode()->invokeAction(QStringLiteral("action"));
        settle();
    } else require(false, QStringLiteral("Unknown uiOp: ") + operation);
}
void assertOutbound(const QJsonArray &actual, const QJsonArray &expected)
{
    for (const auto &envelope : actual) validateOutbound(envelope.toObject());
    exact(actual, expected, QStringLiteral("expectOutbound"));
}
bool processTurnWire(Pipeline &p, const QJsonObject &turn)
{
    const auto outbound = turn.value(QStringLiteral("expectOutbound")).toArray();
    const bool expectsError = std::any_of(outbound.cbegin(), outbound.cend(), [](const QJsonValue &envelope) {
        return envelope.toObject().value(QStringLiteral("error")).isObject();
    });
    bool threw = false;
    for (const auto &part : turn.value(QStringLiteral("expectWire")).toArray()) {
        const auto messages = part.toObject().value(QStringLiteral("a2ui"));
        if (messages.isUndefined()) continue;
        try { p.process(messages); }
        catch (const A2uiError &error) {
            if (!expectsError) throw std::runtime_error(error.what());
            threw = true;
            settle();
        }
    }
    return threw;
}
void assertTurnEvents(Pipeline &p, const QJsonObject &turn)
{
    if (turn.contains(QStringLiteral("expectErrors"))) {
        auto errors = p.errors;
        for (const auto &envelope : std::as_const(p.outbound)) {
            const auto error = envelope.toObject().value(QStringLiteral("error"));
            if (error.isObject() && !p.processor->model().surface(error.toObject().value(QStringLiteral("surfaceId")).toString())) errors << error;
        }
        match(errors, turn.value(QStringLiteral("expectErrors")), QStringLiteral("expectErrors"));
    }
    for (const auto &envelope : std::as_const(p.outbound)) validateOutbound(envelope.toObject());
    if (turn.contains(QStringLiteral("expectOutbound"))) assertOutbound(p.outbound, turn.value(QStringLiteral("expectOutbound")).toArray());
}
Outcome run(const Case &test)
{
    assertScenario(test.data);
    Pipeline p;
    for (const auto &path : test.data.value(QStringLiteral("catalogPaths")).toArray()) {
        const auto document = readJson(QStringLiteral(A2UI_UPSTREAM_ROOT "/") + path.toString()).toObject();
        const auto api = CatalogApi::fromJson(document);
        // Builtin QML registration carries the published Basic API and its
        // actual function implementations. Other catalogs remain schema-only.
        if (api.id() != Catalog::basic().api().id()) p.processor->addCatalog(Catalog(api));
        else require(document == Catalog::basic().api().document(), QStringLiteral("Published Basic catalog differs"));
    }
    int turnIndex = 0;
    for (const auto &raw : test.data.value(QStringLiteral("turns")).toArray()) {
        const auto turn = raw.toObject();
        p.clearEvents();
        try {
            processTurnWire(p, turn);
            assertViewTrees(p, turn.value(QStringLiteral("expectViewTree")).toObject());
            for (const auto &op : turn.value(QStringLiteral("uiOps")).toArray()) applyUiOp(p, op.toObject());
            assertTurnEvents(p, turn);
            const auto models = turn.value(QStringLiteral("expectDataModel")).toObject();
            for (auto it = models.begin(); it != models.end(); ++it) {
                auto *model = p.processor->model().surface(it.key());
                require(model && model->dataModel().jsonSnapshot() == it.value(), QStringLiteral("Whole data model differs: ") + it.key());
            }
            require(p.warnings.isEmpty(), p.warnings.join(QLatin1Char('\n')));
        } catch (const std::exception &error) {
            throw std::runtime_error(QStringLiteral("turn %1: %2").arg(turnIndex).arg(QString::fromUtf8(error.what())).toStdString());
        }
        ++turnIndex;
    }
    return {QStringLiteral("passed"), {}};
}
}

void registerQuickHandlers(Registry &registry) {
    for (const auto &name : {QStringLiteral("login_form_action"), QStringLiteral("missing_surface_error"),
             QStringLiteral("newsletter_signup"), QStringLiteral("restaurant_list_booking")})
        registry.registerHandler(QStringLiteral("e2e/") + name + QStringLiteral(".yaml"), QStringLiteral("e2e_scenario"), e2e::run);
    registry.registerHandler(QStringLiteral("adapter/markdown_subset.yaml"), QStringLiteral("render_markdown"), markdown);
    registry.registerHandler(QStringLiteral("core/adapter_conformance.yaml"), QStringLiteral("render_surface"), run);
    registry.registerHandler(QStringLiteral("core/accessibility.yaml"), QStringLiteral("accessibility_check"), run);
}
}
