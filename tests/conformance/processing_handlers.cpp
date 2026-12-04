// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "processing_handlers.h"
#include <core/processing/messageprocessor.h>
#include <core/datamodel/datacontext.h>
#include <core/common/activation.h>
#include <core/catalog/functions/value_functions.h>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QDateTime>
#include <QElapsedTimer>
#include <QDebug>
#include <QRegularExpression>
#include <algorithm>
#include "../unit/rpc_clock.h"
#include <core/resolution/node.h>

namespace conformance {
namespace {
using namespace a2ui;
[[noreturn]] void fail(QString s) { throw std::runtime_error(s.toStdString()); }
void require(bool b, QString s) { if (!b) fail(std::move(s)); }
QString json(QJsonValue v) { return QString::fromUtf8(QJsonDocument(QJsonArray{v}).toJson(QJsonDocument::Compact)); }
void keys(const QJsonObject &o, const QStringList &allowed) { for (auto it = o.begin(); it != o.end(); ++it) require(allowed.contains(it.key()), QStringLiteral("Unknown key: ") + it.key()); }
void equal(QJsonValue a, QJsonValue e, QString at) { require(a == e, at + QStringLiteral(": actual ") + json(a) + QStringLiteral(" expected ") + json(e)); }
void subset(QJsonValue a, QJsonValue e, QString at = {})
{
    if (e.isObject() && e.toObject().value(QStringLiteral("$match")) == QLatin1String("any")) { require(!a.isUndefined() && !a.isNull(), at + QStringLiteral(" must be defined")); return; }
    if (e.isObject()) { require(a.isObject(), at + QStringLiteral(" must be object, got ") + json(a)); const auto o = e.toObject(); for (auto it = o.begin(); it != o.end(); ++it) subset(a.toObject().value(it.key()), it.value(), at + QLatin1Char('/') + it.key()); }
    else equal(a, e, at);
}
QString upstream()
{
    return QStringLiteral(A2UI_UPSTREAM_ROOT);
}
QJsonObject file(QString path) { return readJson(QDir(upstream()).filePath(path)).toObject(); }
QJsonValue expectedError(const QJsonObject &o) { return o.contains(QStringLiteral("expectError")) ? o.value(QStringLiteral("expectError")) : o.value(QStringLiteral("expect_error")); }
bool messageMatches(QString actual, QString expected) { return actual.contains(expected) || QRegularExpression(expected).match(actual).hasMatch(); }
void matchError(const A2uiErrorInfo &actual, QJsonValue expectation, const QJsonArray &outbound)
{
    if (expectation.isString()) { require(messageMatches(actual.message, expectation.toString()), QStringLiteral("Wrong error message: ") + actual.message); return; }
    require(expectation.isObject(), QStringLiteral("Expected error must be object/string")); const auto expected = expectation.toObject();
    keys(expected, {QStringLiteral("category"), QStringLiteral("message"), QStringLiteral("code"), QStringLiteral("surfaceId"), QStringLiteral("functionCallId"), QStringLiteral("path"), QStringLiteral("details"), QStringLiteral("rendererError")});
    if (expected.contains(QStringLiteral("category"))) {
        const auto c = expected.value(QStringLiteral("category")).toString();
        // Reference category relation: Python tests/test_conformance.py:81-85
        // lists RecursionError in the IntegrityError category. Wire/type remain
        // RecursionError / RECURSION_LIMIT_EXCEEDED, also checked by the cases.
        require(c == actual.category || (c == QLatin1String("IntegrityError") && actual.category == QLatin1String("RecursionError"))
            || (c == QLatin1String("ValidationError") && (actual.category == QLatin1String("IntegrityError") || actual.category == QLatin1String("RecursionError"))), QStringLiteral("Wrong error category %1, expected %2: %3").arg(actual.category, c, actual.message));
    }
    if (expected.contains(QStringLiteral("message"))) require(messageMatches(actual.message, expected.value(QStringLiteral("message")).toString()), QStringLiteral("Wrong error message: ") + actual.message);
    if (expected.contains(QStringLiteral("code"))) equal(actual.code, expected.value(QStringLiteral("code")), QStringLiteral("Error code"));
    if (expected.contains(QStringLiteral("surfaceId"))) equal(actual.surfaceId ? QJsonValue(*actual.surfaceId) : QJsonValue(QJsonValue::Undefined), expected.value(QStringLiteral("surfaceId")), QStringLiteral("Error surface"));
    if (expected.contains(QStringLiteral("functionCallId"))) equal(actual.functionCallId ? QJsonValue(*actual.functionCallId) : QJsonValue(QJsonValue::Undefined), expected.value(QStringLiteral("functionCallId")), QStringLiteral("Error call"));
    if (expected.contains(QStringLiteral("path"))) equal(actual.path ? QJsonValue(*actual.path) : QJsonValue(QJsonValue::Undefined), expected.value(QStringLiteral("path")), QStringLiteral("Error path"));
    if (expected.contains(QStringLiteral("details"))) {
        const auto details = expected.value(QStringLiteral("details")).toArray();
        require(actual.details.size() == details.size(), QStringLiteral("Error detail count differs"));
        for (qsizetype i = 0; i < details.size(); ++i) {
            const auto e = details[i].toObject(); keys(e, {QStringLiteral("path"), QStringLiteral("code"), QStringLiteral("surfaceId"), QStringLiteral("message")});
            const auto &a = actual.details[i];
            if (e.contains(QStringLiteral("path"))) equal(a.instancePath, e.value(QStringLiteral("path")), QStringLiteral("Detail path"));
            if (e.contains(QStringLiteral("code"))) equal(a.keyword, e.value(QStringLiteral("code")), QStringLiteral("Detail code"));
            if (e.contains(QStringLiteral("surfaceId"))) equal(actual.surfaceId.value_or(QString{}), e.value(QStringLiteral("surfaceId")), QStringLiteral("Detail surface"));
            if (e.contains(QStringLiteral("message"))) require(messageMatches(a.message, e.value(QStringLiteral("message")).toString()), QStringLiteral("Detail message differs"));
        }
    }
    if (expected.contains(QStringLiteral("rendererError"))) {
        require(!outbound.isEmpty(), QStringLiteral("Missing outbound error"));
        const auto e = expected.value(QStringLiteral("rendererError")).toObject(); keys(e, {QStringLiteral("version"), QStringLiteral("error")});
        const auto actualWire = outbound.last().toObject(); validateOutbound(actualWire);
        equal(actualWire.value(QStringLiteral("version")), e.value(QStringLiteral("version")), QStringLiteral("Outbound version"));
        const auto error = e.value(QStringLiteral("error")).toObject(); keys(error, {QStringLiteral("code"), QStringLiteral("surfaceId"), QStringLiteral("functionCallId"), QStringLiteral("path"), QStringLiteral("message")});
        auto withoutMessage = error; withoutMessage.remove(QStringLiteral("message")); subset(actualWire.value(QStringLiteral("error")), withoutMessage, QStringLiteral("Outbound error"));
        if (error.contains(QStringLiteral("message"))) require(messageMatches(actualWire.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString(), error.value(QStringLiteral("message")).toString()), QStringLiteral("Outbound error message differs: ") + json(actualWire));
    }
}
ValidationConfig config(QJsonObject o)
{
    keys(o, {QStringLiteral("allowOrphanComponents"), QStringLiteral("allowDanglingReferences"), QStringLiteral("allowMissingRoot"), QStringLiteral("allowUnknownElements"), QStringLiteral("allowedMessages")});
    ValidationConfig c;
    c.allowOrphanComponents = o.value(QStringLiteral("allowOrphanComponents")).toBool(); c.allowDanglingReferences = o.value(QStringLiteral("allowDanglingReferences")).toBool(); c.allowMissingRoot = o.value(QStringLiteral("allowMissingRoot")).toBool(); c.allowUnknownElements = o.value(QStringLiteral("allowUnknownElements")).toBool();
    if (o.contains(QStringLiteral("allowedMessages"))) { c.allowedMessages = QStringList{}; for (const auto &v : o.value(QStringLiteral("allowedMessages")).toArray()) c.allowedMessages->append(v.toString()); }
    return c;
}
Catalog load(QJsonObject doc, std::optional<QString> version = std::nullopt, bool processorStub = false)
{
    // Fixture construction, not a wire-schema exemption: Swift's helper
    // ConformanceTestHelper.swift:299-380,464-525 merges common definitions
    // and unwraps catalogSchema. Authored local definitions always win.
    if (!version && doc.value(QStringLiteral("protocolVersion")).isString()) version = doc.value(QStringLiteral("protocolVersion")).toString();
    if (doc.contains(QStringLiteral("catalogSchema"))) doc = doc.value(QStringLiteral("catalogSchema")).toObject();
    if (!doc.contains(QStringLiteral("catalogId"))) doc.insert(QStringLiteral("catalogId"), QStringLiteral("test_catalog"));
    const auto common = QJsonDocument::fromJson(SchemaRegistry::bundledBytes(u"common_types.json")).object().value(QStringLiteral("$defs")).toObject();
    auto defs = doc.value(QStringLiteral("$defs")).toObject();
    std::function<void(QJsonValue)> aliases = [&](QJsonValue v) {
        if (v.isArray()) for (const auto &child : v.toArray()) aliases(child);
        if (!v.isObject()) return;
        const auto o = v.toObject(); const auto ref = o.value(QStringLiteral("$ref")).toString();
        if (ref.startsWith(QLatin1String("#/$defs/"))) {
            const auto name = ref.mid(8);
            if (!defs.contains(name) && common.contains(name)) defs.insert(name, QJsonObject{{QStringLiteral("$ref"), QStringLiteral("common_types.json#/$defs/") + name}});
        }
        for (auto it = o.begin(); it != o.end(); ++it) if (it.key() != QLatin1String("default") && it.key() != QLatin1String("const") && it.key() != QLatin1String("examples")) aliases(it.value());
    };
    aliases(doc);
    if (!defs.isEmpty()) doc.insert(QStringLiteral("$defs"), defs);
    if (processorStub && !doc.contains(QStringLiteral("components")) && !doc.contains(QStringLiteral("functions"))) {
        // Swift MessageProcessorConformanceTests.swift:335-375 constructs these
        // declared test APIs for catalog-list stubs; it does not send stubs as
        // wire catalog documents. Keep the fallback confined to this helper.
        const auto basic = Catalog::basic().api().document();
        auto entries = basic.value(QStringLiteral("components")).toObject();
        auto leaves = basic.value(QStringLiteral("$defs")).toObject(); leaves.remove(QStringLiteral("anyComponent")); leaves.remove(QStringLiteral("anyFunction"));
        doc.insert(QStringLiteral("$defs"), leaves);
        QJsonObject components;
        for (const auto &name : {QStringLiteral("Column"), QStringLiteral("Button"), QStringLiteral("Text")}) components.insert(name, entries.value(name));
        components.insert(QStringLiteral("PieChart"), QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}, {QStringLiteral("additionalProperties"), true}});
        doc.insert(QStringLiteral("components"), components);
    }
    if (!version && !doc.contains(QStringLiteral("protocolVersion"))) version = QStringLiteral("1.0");
    return Catalog(CatalogApi::fromJson(doc, version));
}
QList<Catalog> catalogs(const QJsonObject &test)
{
    QList<Catalog> result; bool basic = false;
    auto addFile = [&](QString path) {
        // A legacy file cannot contribute an executable catalog to a v1.0 surface.
        if (path.contains(QStringLiteral("/v0_"))) return;
        if (path == QLatin1String("catalogs/basic/v1/catalog.json")) { basic = true; result.append(Catalog::basic()); }
        else result.append(load(file(path)));
    };
    for (const auto &p : test.value(QStringLiteral("catalogPaths")).toArray()) addFile(p.toString());
    if (test.contains(QStringLiteral("catalogPath"))) addFile(test.value(QStringLiteral("catalogPath")).toString());
    if (test.contains(QStringLiteral("catalog"))) {
        const auto doc = test.value(QStringLiteral("catalog")).toObject();
        if (doc.size() == 1 && doc.contains(QStringLiteral("protocolVersion"))) basic = true;
        else result.append(load(doc, test.contains(QStringLiteral("protocolVersion")) ? std::optional<QString>(test.value(QStringLiteral("protocolVersion")).toString()) : std::nullopt));
    }
    for (const auto &v : test.value(QStringLiteral("catalogs")).toArray()) {
        const auto doc = v.toObject();
        if (doc.value(QStringLiteral("protocolVersion")).toString().startsWith(QLatin1String("v0."))) continue;
        result.append(load(doc, test.contains(QStringLiteral("protocolVersion")) ? std::optional<QString>(test.value(QStringLiteral("protocolVersion")).toString()) : std::nullopt, test.value(QStringLiteral("action")) != QLatin1String("get_renderer_capabilities")));
    }
    if (result.isEmpty() && !test.contains(QStringLiteral("catalogs")) && !test.contains(QStringLiteral("catalogPaths"))) basic = true;
    // The reference processor harness explicitly registers referenced basic
    // aliases (Swift MessageProcessorConformanceTests.swift:440 onward).
    std::function<void(QJsonValue)> basicReference = [&](QJsonValue v) {
        if (v.isArray()) for (const auto &child : v.toArray()) basicReference(child);
        if (v.isObject()) { const auto o = v.toObject(); if (o.value(QStringLiteral("catalogId")) == QLatin1String("basic")) basic = true; for (const auto &child : o) basicReference(child); }
    };
    if (test.value(QStringLiteral("action")) != QLatin1String("get_renderer_capabilities")) { basicReference(test.value(QStringLiteral("messages"))); basicReference(test.value(QStringLiteral("steps"))); }
    if (basic) {
        bool canonical = false; for (const auto &c : result) if (c.api().id() == QStringLiteral("https://a2ui.org/specification/v1_0/catalogs/basic/catalog.json")) canonical = true;
        if (!canonical) result.append(Catalog::basic());
        // Documented fixture aliases of the real, unchanged basic declarations.
        for (const auto &id : {QStringLiteral("basic"), QStringLiteral("test-catalog-v10"), QStringLiteral("https://a2ui.org/catalogs/basic/v1/catalog.json")}) result.append(Catalog::basic(id));
    }
    return result;
}
void surfaces(MessageProcessor &processor, QJsonObject expected, bool coerceProperties = true)
{
    keys(expected, {QStringLiteral("surfaces")});
    const auto ss = expected.value(QStringLiteral("surfaces")).toObject();
    for (auto it = ss.begin(); it != ss.end(); ++it) {
        const auto e = it.value().toObject();
        keys(e, {QStringLiteral("exists"), QStringLiteral("sendDataModel"), QStringLiteral("theme"), QStringLiteral("components"), QStringLiteral("dataModel"), QStringLiteral("metadata"), QStringLiteral("isValid"), QStringLiteral("validationErrors"), QStringLiteral("validationResults"), QStringLiteral("validationResult")});
        auto *surface = processor.model().surface(it.key());
        if (e.contains(QStringLiteral("exists"))) equal(bool(surface), e.value(QStringLiteral("exists")), QStringLiteral("Surface existence"));
        if (!surface && e.value(QStringLiteral("exists")) == QJsonValue(false)) { require(e.size() == 1, QStringLiteral("Assertions on absent surface")); continue; }
        require(surface != nullptr, QStringLiteral("Missing surface: ") + it.key());
        if (e.contains(QStringLiteral("sendDataModel"))) equal(surface->sendDataModel(), e.value(QStringLiteral("sendDataModel")), QStringLiteral("sendDataModel"));
        if (e.contains(QStringLiteral("dataModel"))) equal(surface->dataModel().jsonSnapshot(), e.value(QStringLiteral("dataModel")), QStringLiteral("Whole dataModel"));
        if (e.contains(QStringLiteral("metadata"))) equal(QJsonValue::fromVariant(surface->metadata()), e.value(QStringLiteral("metadata")), QStringLiteral("Surface metadata"));
        if (e.contains(QStringLiteral("theme"))) equal(QJsonValue(QJsonValue::Null), e.value(QStringLiteral("theme")), QStringLiteral("No v1 theme"));
        if (!e.contains(QStringLiteral("components")) && !e.contains(QStringLiteral("isValid")) && !e.contains(QStringLiteral("validationErrors")) && !e.contains(QStringLiteral("validationResults")) && !e.contains(QStringLiteral("validationResult"))) continue;
        const auto resolved = surface->resolvedComponents(coerceProperties); const auto models = surface->componentsModel().snapshot();
        auto check = [&](QString id, QJsonObject component) {
            require(resolved.contains(id), QStringLiteral("Missing component: ") + id);
            auto actual = resolved.value(id);
            // Optional absent metadata is compared as null by the upstream probe.
            if (component.value(QStringLiteral("@metadata")).isNull() && !actual.contains(QStringLiteral("@metadata"))) actual.insert(QStringLiteral("@metadata"), QJsonValue(QJsonValue::Null));
            if (component.contains(QStringLiteral("@metadata"))) equal(actual.value(QStringLiteral("@metadata")), component.take(QStringLiteral("@metadata")), QStringLiteral("Whole component metadata"));
            subset(actual, component, QStringLiteral("Component ") + id);
        };
        if (e.value(QStringLiteral("components")).isArray()) {
            const auto list = e.value(QStringLiteral("components")).toArray(); require(list.size() == models.size(), QStringLiteral("Exhaustive component count differs"));
            QSet<QString> seen;
            for (const auto &entry : list) { const auto c = entry.toObject(); const auto id = c.value(QStringLiteral("id")).toString(); require(!seen.contains(id), QStringLiteral("Duplicate expected component")); seen.insert(id); check(id, c); }
        } else if (e.contains(QStringLiteral("components"))) {
            require(e.value(QStringLiteral("components")).isObject(), QStringLiteral("components must be list/map"));
            const auto list = e.value(QStringLiteral("components")).toObject(); for (auto c = list.begin(); c != list.end(); ++c) check(c.key(), c.value().toObject());
        }
        for (const auto &key : {QStringLiteral("isValid"), QStringLiteral("validationErrors"), QStringLiteral("validationResults"), QStringLiteral("validationResult")}) if (e.contains(key)) {
            const auto map = e.value(key).toObject(); for (auto p = map.begin(); p != map.end(); ++p) equal(resolved.value(p.key()).value(key), p.value(), key + QLatin1Char('/') + p.key());
        }
    }
}
void caseKeys(const QJsonObject &test, QStringList specific)
{
    specific.append({QStringLiteral("name"), QStringLiteral("description"), QStringLiteral("features"), QStringLiteral("action"), QStringLiteral("protocolVersion"), QStringLiteral("catalog"), QStringLiteral("catalogs"), QStringLiteral("catalogPaths"), QStringLiteral("catalogPath"), QStringLiteral("expectError"), QStringLiteral("expect_error")}); keys(test, specific);
}
// Keep catalog loading, template expansion and JSON parsing outside the timer.
Outcome measureGrowth(const Case &test)
{
    caseKeys(test.data, {QStringLiteral("args"), QStringLiteral("operation"), QStringLiteral("payload"), QStringLiteral("sizes"), QStringLiteral("max_ratio")});
    require(test.data.value(QStringLiteral("operation")) == QLatin1String("process_messages"), QStringLiteral("Unknown timing operation"));
    const auto args = test.data.value(QStringLiteral("args")).toObject();
    keys(args, {QStringLiteral("validation_config")});
    const auto mode = args.value(QStringLiteral("validation_config")).toString();
    ProcessorOptions options;
    if (mode == QLatin1String("none")) options.validationConfig.reset();
    else if (mode == QLatin1String("relaxed")) options.validationConfig = ValidationConfig{true, true, true, true, {}};
    else fail(QStringLiteral("Unknown timing validation_config"));
    const auto loaded = catalogs(test.data);
    const auto sizes = test.data.value(QStringLiteral("sizes")).toArray();
    require(sizes.size() == 2 && sizes[0].toInt() > 0 && sizes[1].toInt() == 4 * sizes[0].toInt(), QStringLiteral("Expected sizes n and 4n"));
    // The composition fixture deliberately streams more than the default
    // host admission limit of 1,000 messages in one call.
    options.limits.maxMessages = qMax(options.limits.maxMessages, qsizetype(sizes[1].toInt() + 2));
    QJsonValue payloads[2];
    for (int size = 0; size < 2; ++size) {
        QString expanded;
        for (const auto &part : test.data.value(QStringLiteral("payload")).toArray()) {
            if (part.isString()) expanded += part.toString();
            else {
                const auto segment = part.toObject();
                keys(segment, {QStringLiteral("repeat"), QStringLiteral("separator")});
                require(segment.value(QStringLiteral("repeat")).isString(), QStringLiteral("Missing repeat template"));
                for (int i = 0; i < sizes[size].toInt(); ++i) {
                    if (i) expanded += segment.value(QStringLiteral("separator")).toString();
                    expanded += QString(segment.value(QStringLiteral("repeat")).toString()).replace(QStringLiteral("{i}"), QString::number(i));
                }
            }
        }
        QJsonParseError error;
        const auto document = QJsonDocument::fromJson(expanded.toUtf8(), &error);
        require(error.error == QJsonParseError::NoError && document.isArray(), QStringLiteral("Invalid expanded payload"));
        payloads[size] = document.array();
    }
    auto run = [&](int size) {
        QElapsedTimer timer;
        timer.start();
        MessageProcessor processor(loaded, options);
        processor.processMessages(payloads[size]);
        return timer.nsecsElapsed() / 1.0e6;
    };
    run(0); run(1);
    QList<double> times[2];
    for (int repetition = 0; repetition < 5; ++repetition)
        for (int size = 0; size < 2; ++size) times[size].append(run(size));
    for (auto &sample : times) std::sort(sample.begin(), sample.end());
    const auto ratio = times[1][2] / times[0][2];
    const auto measurement = QStringLiteral("%1 n=%2 median_ms=%3 4n=%4 median_ms=%5 ratio=%6 limit=%7 samples_ms=%8;%9")
        .arg(test.id).arg(sizes[0].toInt()).arg(times[0][2], 0, 'f', 6)
        .arg(sizes[1].toInt()).arg(times[1][2], 0, 'f', 6).arg(ratio, 0, 'f', 4)
        .arg(test.data.value(QStringLiteral("max_ratio")).toDouble())
        .arg([&] { QStringList v; for (auto t : times[0]) v.append(QString::number(t, 'f', 6)); return v.join(','); }())
        .arg([&] { QStringList v; for (auto t : times[1]) v.append(QString::number(t, 'f', 6)); return v.join(','); }());
    qInfo().noquote() << measurement;
    require(ratio <= test.data.value(QStringLiteral("max_ratio")).toDouble(), measurement);
    return {QStringLiteral("passed"), measurement};
}
Outcome processing(const Case &test)
{
    const auto action = test.data.value(QStringLiteral("action")).toString();
    QStringList allowed{QStringLiteral("messages"), QStringLiteral("payload"), QStringLiteral("steps"), QStringLiteral("expect"), QStringLiteral("strictMode"), QStringLiteral("validationConfig")};
    if (action == QLatin1String("get_renderer_capabilities") || action == QLatin1String("get_renderer_data_model")) allowed.append(QStringLiteral("args"));
    caseKeys(test.data, allowed);
    QJsonArray outbound; bool caught = false;
    try {
        ProcessorOptions options;
        if (test.data.contains(QStringLiteral("strictMode")) && !test.data.value(QStringLiteral("strictMode")).toBool()) options.validationConfig.reset();
        if (test.data.contains(QStringLiteral("validationConfig"))) options.validationConfig = config(test.data.value(QStringLiteral("validationConfig")).toObject());
        MessageProcessor processor(catalogs(test.data), options);
        processor.setOutboundListener([&](QJsonObject message) { validateOutbound(message); outbound.append(message); });
        auto step = [&](const QJsonObject &s) {
            keys(s, {QStringLiteral("messages"), QStringLiteral("payload"), QStringLiteral("addCatalogPaths"), QStringLiteral("validationConfig"), QStringLiteral("expect"), QStringLiteral("expectError"), QStringLiteral("expect_error")});
            outbound = {}; bool stepCaught = false;
            try {
                for (const auto &path : s.value(QStringLiteral("addCatalogPaths")).toArray()) processor.addCatalog(load(file(path.toString())));
                ExecutionContext execution; if (s.contains(QStringLiteral("validationConfig"))) execution.validationConfig = config(s.value(QStringLiteral("validationConfig")).toObject());
                if (s.contains(QStringLiteral("messages")) || s.contains(QStringLiteral("payload"))) processor.processMessages(s.contains(QStringLiteral("messages")) ? s.value(QStringLiteral("messages")) : s.value(QStringLiteral("payload")), execution);
            } catch (const A2uiError &error) {
                if (expectedError(s).isUndefined()) throw;
                matchError(error.info(), expectedError(s), outbound); stepCaught = true;
            }
            if (!expectedError(s).isUndefined()) require(stepCaught, QStringLiteral("Expected step error"));
            if (s.contains(QStringLiteral("expect"))) surfaces(processor, s.value(QStringLiteral("expect")).toObject(), test.suite != QLatin1String("core/functions.yaml"));
        };
        for (const auto &s : test.data.value(QStringLiteral("steps")).toArray()) { require(s.isObject(), QStringLiteral("Step must be object")); step(s.toObject()); }
        if (test.data.contains(QStringLiteral("messages")) || test.data.contains(QStringLiteral("payload"))) {
            QJsonObject s;
            if (test.data.contains(QStringLiteral("messages"))) s.insert(QStringLiteral("messages"), test.data.value(QStringLiteral("messages")));
            else s.insert(QStringLiteral("payload"), test.data.value(QStringLiteral("payload")));
            step(s);
        }
        if (action == QLatin1String("get_renderer_capabilities")) {
            const auto args = test.data.value(QStringLiteral("args")).toObject(); keys(args, {QStringLiteral("version"), QStringLiteral("includeInlineCatalogs")});
            require(args.value(QStringLiteral("version")) == QLatin1String("1.0"), QStringLiteral("Unsupported capability version"));
            equal(processor.getRendererCapabilities(args.value(QStringLiteral("includeInlineCatalogs")).toBool()), test.data.value(QStringLiteral("expect")), QStringLiteral("Capabilities"));
        } else if (action == QLatin1String("get_renderer_data_model")) {
            const auto args = test.data.value(QStringLiteral("args")).toObject(); keys(args, {QStringLiteral("version")});
            const auto data = processor.getRendererDataModel(args.value(QStringLiteral("version")).toString(QStringLiteral("1.0")));
            equal(data ? QJsonValue(*data) : QJsonValue(QJsonValue::Null), test.data.value(QStringLiteral("expect")), QStringLiteral("Renderer data model"));
        } else if (test.data.contains(QStringLiteral("expect"))) surfaces(processor, test.data.value(QStringLiteral("expect")).toObject(), test.suite != QLatin1String("core/functions.yaml"));
    } catch (const A2uiError &error) {
        if (expectedError(test.data).isUndefined()) throw;
        matchError(error.info(), expectedError(test.data), outbound); caught = true;
    }
    if (!expectedError(test.data).isUndefined()) require(caught, QStringLiteral("Expected case error"));
    return {QStringLiteral("passed"), {}};
}
Outcome function(const Case &test)
{
    caseKeys(test.data, {QStringLiteral("surface"), QStringLiteral("function"), QStringLiteral("catalogId"), QStringLiteral("args"), QStringLiteral("dataModel"), QStringLiteral("expect")});
    bool caught = false; QJsonValue actual;
    try {
        const auto name = test.data.value(QStringLiteral("function")).toString();
        keys(test.data.value(QStringLiteral("args")).toObject(), Catalog::basic().api().functions().value(name).arguments.properties.keys());
        if (!test.data.contains(QStringLiteral("surface")) && name != QLatin1String("formatString") && name != QLatin1String("openUrl")) actual = evaluateValueFunction(name, test.data.value(QStringLiteral("args")).toObject());
        else {
            auto cs = catalogs(test.data); QMap<QString, std::shared_ptr<const Catalog>> map; for (auto &c : cs) map.insert(c.api().id(), std::make_shared<const Catalog>(c));
            const auto s = test.data.value(QStringLiteral("surface")).toObject(); keys(s, {QStringLiteral("catalogId")});
            std::optional<QString> defaultId;
            if (s.contains(QStringLiteral("catalogId"))) defaultId = s.value(QStringLiteral("catalogId")).toString();
            if (!test.data.contains(QStringLiteral("surface"))) defaultId = QStringLiteral("basic");
            SurfaceModel surface(QStringLiteral("main"), map, defaultId);
            surface.hostFunctions().openUrl = [](const QUrl &) {};
            if (test.data.contains(QStringLiteral("dataModel"))) surface.dataModel().set({}, test.data.value(QStringLiteral("dataModel")));
            DataContext context(surface.dataModel(), {}, surface);
            QJsonObject call{{QStringLiteral("@call"), name}, {QStringLiteral("args"), test.data.value(QStringLiteral("args"))}};
            if (test.data.contains(QStringLiteral("catalogId"))) call.insert(QStringLiteral("catalogId"), test.data.value(QStringLiteral("catalogId")));
            UserActivationScope gesture(name == QLatin1String("openUrl"));
            auto result = context.resolveDynamicValue(call, {name == QLatin1String("openUrl") ? EvaluationUse::Action : EvaluationUse::OneShot, Caller::Renderer, name == QLatin1String("openUrl")});
            if (result.failure) { matchError(*result.failure, expectedError(test.data), {}); caught = true; } else actual = result.value;
        }
    } catch (const A2uiError &e) { if (expectedError(test.data).isUndefined()) throw; matchError(e.info(), expectedError(test.data), {}); caught = true; }
    if (!expectedError(test.data).isUndefined()) require(caught, QStringLiteral("Expected function error")); else equal(actual, test.data.value(QStringLiteral("expect")), QStringLiteral("Function result"));
    return {QStringLiteral("passed"), {}};
}
Outcome schema(const Case &test)
{
    caseKeys(test.data, {QStringLiteral("expectFile"), QStringLiteral("definition"), QStringLiteral("steps")});
    const auto action = test.data.value(QStringLiteral("action")).toString();
    if (action != QLatin1String("validate_common_type")) {
        const auto name = action == QLatin1String("common_types_schema") ? QStringLiteral("common_types.json") : QStringLiteral("agent_to_renderer.json");
        equal(QJsonDocument::fromJson(SchemaRegistry::bundledBytes(name)).object(), file(test.data.value(QStringLiteral("expectFile")).toString()), QStringLiteral("Embedded protocol schema"));
    } else {
        for (const auto &v : test.data.value(QStringLiteral("steps")).toArray()) {
            const auto s = v.toObject(); keys(s, {QStringLiteral("value"), QStringLiteral("expectError"), QStringLiteral("expect_error")});
            bool caught = false;
            try { validateCommonType(test.data.value(QStringLiteral("definition")).toString(), s.value(QStringLiteral("value"))); }
            catch (const A2uiError &error) { if (expectedError(s).isUndefined()) throw; matchError(error.info(), expectedError(s), {}); caught = true; }
            if (!expectedError(s).isUndefined()) require(caught, QStringLiteral("Expected common type validation error"));
        }
    }
    return {QStringLiteral("passed"), {}};
}
Outcome catalogCase(const Case &test)
{
    caseKeys(test.data, {QStringLiteral("catalogId"), QStringLiteral("expect")});
    bool caught = false;
    try {
        auto doc = test.data.contains(QStringLiteral("catalogPath")) ? file(test.data.value(QStringLiteral("catalogPath")).toString()) : test.data.value(QStringLiteral("catalog")).toObject();
        if (test.data.contains(QStringLiteral("catalogId"))) doc.insert(QStringLiteral("catalogId"), test.data.value(QStringLiteral("catalogId")));
        const Catalog catalog(CatalogApi::fromJson(doc, test.data.contains(QStringLiteral("protocolVersion")) ? std::optional<QString>(test.data.value(QStringLiteral("protocolVersion")).toString()) : std::nullopt)); const auto &api = catalog.api(); const auto e = test.data.value(QStringLiteral("expect")).toObject();
        keys(e, {QStringLiteral("catalogId"), QStringLiteral("protocolVersion"), QStringLiteral("components"), QStringLiteral("functions"), QStringLiteral("selfContained"), QStringLiteral("matchesBuiltinCatalog"), QStringLiteral("componentMetadata"), QStringLiteral("validComponents"), QStringLiteral("invalidComponents")});
        if (e.contains(QStringLiteral("catalogId"))) equal(api.id(), e.value(QStringLiteral("catalogId")), QStringLiteral("Catalog ID"));
        if (e.contains(QStringLiteral("protocolVersion"))) equal(api.protocolVersion(), e.value(QStringLiteral("protocolVersion")), QStringLiteral("Catalog version"));
        for (const auto &section : {QStringLiteral("components"), QStringLiteral("functions")}) if (e.contains(section)) {
            const auto actual = section == QLatin1String("components") ? api.components().keys() : api.functions().keys();
            const auto expected = e.value(section); QStringList names;
            if (expected.isArray()) for (const auto &v : expected.toArray()) names.append(v.toString()); else names = expected.toObject().keys();
            names.sort(); equal(QJsonArray::fromStringList(actual), QJsonArray::fromStringList(names), QStringLiteral("Exact catalog entries"));
            if (expected.isObject()) { const auto entries = expected.toObject(); for (auto it = entries.begin(); it != entries.end(); ++it) subset(api.document().value(section).toObject().value(it.key()), it.value(), QStringLiteral("Declaration")); }
        }
        if (e.value(QStringLiteral("matchesBuiltinCatalog")).toBool()) equal(api.document(), Catalog::basic().api().document(), QStringLiteral("Builtin catalog"));
        if (e.value(QStringLiteral("selfContained")).toBool()) {
            const auto localized = api.resolvedDocument(); SchemaRegistry local; local.add(QUrl(QStringLiteral("catalog.json")), localized);
            SchemaValidator validator(SchemaLimits{100}); validator.compile(localized, local);
        }
        if (e.contains(QStringLiteral("componentMetadata"))) {
            const auto metadata = e.value(QStringLiteral("componentMetadata")).toObject();
            for (auto it = metadata.begin(); it != metadata.end(); ++it) { require(api.components().contains(it.key()), QStringLiteral("Metadata component missing")); equal(QJsonValue::fromVariant(api.components().value(it.key()).metadata), it.value(), QStringLiteral("Component definition metadata")); }
        }
        for (const auto &c : e.value(QStringLiteral("validComponents")).toArray()) PayloadValidator(catalog).validateComponent(c.toObject());
        for (const auto &c : e.value(QStringLiteral("invalidComponents")).toArray()) { bool invalid = false; try { PayloadValidator(catalog).validateComponent(c.toObject()); } catch (const A2uiValidationError &) { invalid = true; } require(invalid, QStringLiteral("Invalid component accepted")); }
    } catch (const A2uiError &e) { if (expectedError(test.data).isUndefined()) throw; matchError(e.info(), expectedError(test.data), {}); caught = true; }
    if (!expectedError(test.data).isUndefined()) require(caught, QStringLiteral("Expected catalog error"));
    return {QStringLiteral("passed"), {}};
}
Outcome selectCatalog(const Case &test)
{
    caseKeys(test.data, {QStringLiteral("args"), QStringLiteral("expectSelected")});
    const auto args = test.data.value(QStringLiteral("args")).toObject(); keys(args, {QStringLiteral("surface"), QStringLiteral("components"), QStringLiteral("catalogs"), QStringLiteral("functionCall")});
    const auto s = args.value(QStringLiteral("surface")).toObject(); keys(s, {QStringLiteral("id"), QStringLiteral("defaultCatalogId"), QStringLiteral("supportedCatalogIds")});
    bool caught = false;
    try {
        QMap<QString, std::shared_ptr<const Catalog>> map;
        const auto declared = args.value(QStringLiteral("catalogs")).toObject();
        for (const auto &v : declared) keys(v.toObject(), {QStringLiteral("protocolVersion")});
        for (const auto &v : s.value(QStringLiteral("supportedCatalogIds")).toArray()) {
            const auto id = v.toString();
            if (declared.contains(id) && declared.value(id).toObject().value(QStringLiteral("protocolVersion")) != QLatin1String("1.0")) throw A2uiCatalogError(QStringLiteral("Protocol version mismatch: cannot mix catalog '%1' (%2) with surface version 1.0.").arg(id, declared.value(id).toObject().value(QStringLiteral("protocolVersion")).toString()));
            map.insert(id, std::make_shared<const Catalog>(load({{QStringLiteral("catalogId"), id}, {QStringLiteral("protocolVersion"), QStringLiteral("1.0")}})));
        }
        SurfaceModel surface(s.value(QStringLiteral("id")).toString(), map, s.contains(QStringLiteral("defaultCatalogId")) ? std::optional<QString>(s.value(QStringLiteral("defaultCatalogId")).toString()) : std::nullopt);
        QString selected;
        const auto components = args.value(QStringLiteral("components")).toObject();
        // select_catalog describes catalog selection, rather than a wire envelope.
        for (auto it = components.begin(); it != components.end(); ++it) {
            const auto c = it.value().toObject(); selected = surface.resolveCatalog(c.contains(QStringLiteral("catalogId")) ? std::optional<QString>(c.value(QStringLiteral("catalogId")).toString()) : std::nullopt)->api().id();
        }
        if (args.contains(QStringLiteral("functionCall"))) { const auto c = args.value(QStringLiteral("functionCall")).toObject(); keys(c, {QStringLiteral("call"), QStringLiteral("catalogId"), QStringLiteral("args")}); selected = surface.resolveCatalog(c.contains(QStringLiteral("catalogId")) ? std::optional<QString>(c.value(QStringLiteral("catalogId")).toString()) : std::nullopt)->api().id(); }
        if (test.data.contains(QStringLiteral("expectSelected"))) equal(selected, test.data.value(QStringLiteral("expectSelected")), QStringLiteral("Selected catalog"));
    } catch (const A2uiError &e) { if (expectedError(test.data).isUndefined()) throw; matchError(e.info(), expectedError(test.data), {}); caught = true; }
    if (!expectedError(test.data).isUndefined()) require(caught, QStringLiteral("Expected catalog selection error"));
    return {QStringLiteral("passed"), {}};
}
Catalog actionCatalog()
{
    auto doc = Catalog::basic(QStringLiteral("basic")).api().document(); auto functions = doc.value(QStringLiteral("functions")).toObject();
    for (const auto &name : {QStringLiteral("incrementCounter"), QStringLiteral("failingAction")}) functions.insert(name, QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}, {QStringLiteral("returnType"), QStringLiteral("void")}, {QStringLiteral("properties"), QJsonObject{{QStringLiteral("@call"), QJsonObject{{QStringLiteral("const"), name}}}, {QStringLiteral("args"), QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}}}}}, {QStringLiteral("required"), QJsonArray{QStringLiteral("@call"), QStringLiteral("args")}}});
    doc.insert(QStringLiteral("functions"), functions); auto defs = doc.value(QStringLiteral("$defs")).toObject(); auto any = defs.value(QStringLiteral("anyFunction")).toObject(); auto unionList = any.value(QStringLiteral("oneOf")).toArray();
    unionList.append(QJsonObject{{QStringLiteral("$ref"), QStringLiteral("#/functions/incrementCounter")}}); unionList.append(QJsonObject{{QStringLiteral("$ref"), QStringLiteral("#/functions/failingAction")}}); any.insert(QStringLiteral("oneOf"), unionList); defs.insert(QStringLiteral("anyFunction"), any); doc.insert(QStringLiteral("$defs"), defs);
    const auto api = CatalogApi::fromJson(doc); const auto base = Catalog::basic(QStringLiteral("basic")); QMap<QString, FunctionImplementation> implementations;
    for (auto it = base.api().functions().begin(); it != base.api().functions().end(); ++it) implementations.insert(it.key(), *base.implementation(it.key()));
    implementations.insert(QStringLiteral("incrementCounter"), [](const QJsonObject &args, FunctionInvocationContext &c) -> FunctionResult { const auto path = args.value(QStringLiteral("path")).toString(); c.data.set(path, dynamicNumber(c.read(path)) + dynamicNumber(args.value(QStringLiteral("step")))); return QJsonValue(QJsonValue::Null); });
    implementations.insert(QStringLiteral("failingAction"), [](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { throw A2uiExpressionError(QStringLiteral("failingAction failed")); });
    return Catalog(api, implementations);
}
Outcome actionCase(const Case &test)
{
    caseKeys(test.data, {QStringLiteral("actionPayload"), QStringLiteral("scope"), QStringLiteral("surfaceId"), QStringLiteral("sourceComponentId"), QStringLiteral("userActivation"), QStringLiteral("metadata"), QStringLiteral("dataModel"), QStringLiteral("expectDataModel"), QStringLiteral("expectDispatched")});
    QJsonArray events, outbound; QList<A2uiErrorInfo> errors; bool caught = false;
    try {
        const auto c = std::make_shared<const Catalog>(actionCatalog());
        SurfaceModel surface(test.data.value(QStringLiteral("surfaceId")).toString(QStringLiteral("main_surface")), {{c->api().id(), c}}, c->api().id());
        surface.hostFunctions().openUrl = [](const QUrl &) {};
        auto actionHandle = surface.actions().subscribe([&](const QJsonObject &event) { validateOutbound({{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("action"), event}}); events.append(event); });
        auto errorHandle = surface.errors().subscribe([&](const A2uiErrorInfo &e) { errors.append(e); const auto wire = serializeError(e); validateOutbound(wire); outbound.append(wire); });
        if (test.data.contains(QStringLiteral("dataModel"))) surface.dataModel().set({}, test.data.value(QStringLiteral("dataModel")));
        const auto scope = test.data.value(QStringLiteral("scope")).toString(QStringLiteral("/"));
        std::optional<qsizetype> index;
        const auto segments = JsonPointer::parse(scope).segments();
        if (!segments.isEmpty()) { bool ok = false; const auto i = segments.last().toLongLong(&ok); if (ok) index = i; }
        ActionDispatchOptions options; const auto intent = test.data.value(QStringLiteral("userActivation")).toBool() ? ActivationIntent::UserGesture : ActivationIntent::Passive; if (test.data.contains(QStringLiteral("metadata"))) options.metadata = test.data.value(QStringLiteral("metadata")).toVariant();
        surface.dispatchAction(test.data.value(QStringLiteral("actionPayload")).toObject(), test.data.value(QStringLiteral("sourceComponentId")).toString(QStringLiteral("source")), options, scope, index, intent);
        if (!errors.isEmpty()) { if (expectedError(test.data).isUndefined()) fail(QStringLiteral("Unexpected action error: ") + errors.first().message); matchError(errors.first(), expectedError(test.data), outbound); caught = true; }
        if (test.data.contains(QStringLiteral("expectDataModel"))) equal(surface.dataModel().jsonSnapshot(), test.data.value(QStringLiteral("expectDataModel")), QStringLiteral("Action whole data model"));
        if (test.data.contains(QStringLiteral("expectDispatched"))) {
            const auto e = test.data.value(QStringLiteral("expectDispatched"));
            if (e.isNull()) require(events.isEmpty(), QStringLiteral("Expected no dispatched action"));
            else {
                require(events.size() == 1, QStringLiteral("Expected exactly one dispatched action")); auto expected = e.toObject();
                keys(expected, {QStringLiteral("name"), QStringLiteral("context"), QStringLiteral("userMessage"), QStringLiteral("surfaceId"), QStringLiteral("sourceComponentId"), QStringLiteral("timestampIso8601"), QStringLiteral("metadata")});
                if (expected.take(QStringLiteral("timestampIso8601")).toBool()) require(QDateTime::fromString(events.first().toObject().value(QStringLiteral("timestamp")).toString(), Qt::ISODateWithMs).isValid(), QStringLiteral("Invalid timestamp"));
                if (expected.value(QStringLiteral("metadata")).isNull()) { require(!events.first().toObject().contains(QStringLiteral("metadata")), QStringLiteral("Unexpected action metadata")); expected.remove(QStringLiteral("metadata")); }
                subset(events.first(), expected, QStringLiteral("Dispatched action"));
            }
        }
    } catch (const A2uiError &e) { if (expectedError(test.data).isUndefined()) throw; matchError(e.info(), expectedError(test.data), outbound); caught = true; }
    if (!expectedError(test.data).isUndefined()) require(caught, QStringLiteral("Expected action error"));
    return {QStringLiteral("passed"), {}};
}
#include "rpc_handlers.h"
}
void registerProcessingHandlers(Registry &registry)
{
    registry.registerHandler(QStringLiteral("core/message_processor_scaling.yaml"), QStringLiteral("measure_growth"), measureGrowth);
    registry.registerHandler(QStringLiteral("core/rpc_functions.yaml"), QStringLiteral("handle_rpc"), rpcCase);
    registry.registerHandler(QStringLiteral("core/agent_function_routing.yaml"), QStringLiteral("route_agent_function"), routeAgentCase);
    for (const auto &suite : {QStringLiteral("validator_v1_0"), QStringLiteral("message_processor_v1_0"), QStringLiteral("functions"), QStringLiteral("index_function"), QStringLiteral("composition_constraints"), QStringLiteral("reserved_keys"), QStringLiteral("validation_result"), QStringLiteral("error_responses"), QStringLiteral("multi_catalog"), QStringLiteral("add_catalog"), QStringLiteral("data_model_pointers"), QStringLiteral("data_deletion"), QStringLiteral("expressions")})
        for (const auto &action : {QStringLiteral("validate"), QStringLiteral("process_messages"), QStringLiteral("get_renderer_capabilities"), QStringLiteral("get_renderer_data_model")}) registry.registerHandler(QStringLiteral("core/") + suite + QStringLiteral(".yaml"), action, processing);
    registry.registerHandler(QStringLiteral("core/functions.yaml"), QStringLiteral("evaluate_function"), function);
    registry.registerHandler(QStringLiteral("core/actions.yaml"), QStringLiteral("dispatch_action"), actionCase);
    registry.registerHandler(QStringLiteral("core/multi_catalog.yaml"), QStringLiteral("select_catalog"), selectCatalog);
    registry.registerHandler(QStringLiteral("core/catalog.yaml"), QStringLiteral("from_json"), catalogCase);
    for (const auto &action : {QStringLiteral("common_types_schema"), QStringLiteral("validate_common_type")}) registry.registerHandler(QStringLiteral("core/common_types.yaml"), action, schema);
    registry.registerHandler(QStringLiteral("core/agent_to_renderer.yaml"), QStringLiteral("agent_to_renderer_schema"), schema);
}
}
