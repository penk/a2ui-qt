// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "harness.h"
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QSaveFile>
#include <stdexcept>

namespace conformance {
namespace {
[[noreturn]] void error(const QString &message)
{
    throw std::runtime_error(message.toStdString());
}
QJsonValue declaredVersion(const Case &test)
{
    const auto version = test.data.value(QStringLiteral("protocolVersion"));
    return version.isUndefined()
        ? test.data.value(QStringLiteral("catalog")).toObject().value(QStringLiteral("protocolVersion"))
        : version;
}
QString markdown(QString text)
{
    return text.replace(QLatin1Char('|'), QStringLiteral("\\|")).replace(QLatin1Char('\n'), QLatin1Char(' '));
}
}
QString versionSkip(const Case &test)
{
    const auto version = declaredVersion(test);
    if (version.isUndefined())
        return {};
    static const QSet<QString> legacy{QStringLiteral("v0.8"), QStringLiteral("v0.9"), QStringLiteral("v0.9.1")};
    if (!version.isString() || (!SUPPORTED_PROTOCOL_VERSIONS.contains(version.toString()) && !legacy.contains(version.toString())))
        error(QStringLiteral("Unknown protocolVersion in %1#%2: %3").arg(test.suite, test.id, version.toVariant().toString()));

    // Changes to this exact (suite, action) set require a wire-independence
    // explanation next to the entry. A suite-wide or action-wide exemption
    // would hide version-specific cases in mixed suites.
    static const QSet<QPair<QString, QString>> versionNeutral{
        // Direct DataModel operations use paths, values and observers only;
        // no message envelope or catalog is constructed by this action.
        {QStringLiteral("core/data_model.yaml"), QStringLiteral("data_model")},
        // Resolving a path against a context path is a pure pointer operation;
        // it consumes neither a wire message nor a catalog.
        {QStringLiteral("core/data_context.yaml"), QStringLiteral("resolve_path")}
    };
    if (versionNeutral.contains({test.suite, test.data.value(QStringLiteral("action")).toString()})
        || SUPPORTED_PROTOCOL_VERSIONS.contains(version.toString()))
        return {};
    auto reason = QStringLiteral("Out of scope: protocol %1; only 1.0 is supported").arg(version.toString());
    if (test.suite == QLatin1String("core/functions.yaml")) reason += QStringLiteral("; pre-1.0 syntax is out of scope");
    return reason;
}
QString pendingScopeNote(const Case &test)
{
    if (!test.scopeNote.isEmpty())
        return test.scopeNote;
    static const QSet<QString> validators{QStringLiteral("required"), QStringLiteral("regex"), QStringLiteral("length"), QStringLiteral("numeric"), QStringLiteral("email")};
    if (test.suite == QLatin1String("core/functions.yaml")
        && test.data.value(QStringLiteral("action")).toString() == QLatin1String("evaluate_function")
        && declaredVersion(test).isUndefined()
        && validators.contains(test.data.value(QStringLiteral("function")).toString())
        && test.data.value(QStringLiteral("expect")).isBool())
        return QStringLiteral("expects pre-1.0 boolean result; pre-1.0 syntax is out of scope");
    return {};
}
ScopeDecision scopeDecision(const Case &test, const QString &harness)
{
    const auto versionReason = versionSkip(test);
    if (!versionReason.isEmpty())
        return {QStringLiteral("out-of-scope.version"), versionReason, true};
    const auto pending = pendingScopeNote(test);
    if (test.suite == QLatin1String("core/node_resolution.yaml") && !pending.isEmpty())
        return {QStringLiteral("out-of-scope.legacy-syntax"), QStringLiteral("pre-1.0 syntax is out of scope; ") + pending, true};
    if (!pending.isEmpty() && test.suite == QLatin1String("core/functions.yaml"))
        return {QStringLiteral("out-of-scope.legacy-syntax"), QStringLiteral("pre-1.0 syntax is out of scope; ") + pending, true};
    static const QSet<QString> legacySyntax{
        QStringLiteral("test_action_event_with_data_binding"),
        QStringLiteral("test_action_event_with_relative_scope"),
        QStringLiteral("test_action_direct_name_shorthand"),
        QStringLiteral("test_v10_get_renderer_data_model_filters_by_surface_protocol_version"),
        QStringLiteral("test_catalog_from_json_override_catalog_id")};
    if (legacySyntax.contains(test.id))
        return {QStringLiteral("out-of-scope.legacy-syntax"), QStringLiteral("pre-1.0 syntax is out of scope; case requires successful pre-1.0 syntax or catalog"), true};
    const auto base = QFileInfo(test.suite).completeBaseName();
    if (test.suite.startsWith(QLatin1String("e2e/"))) {
        if (harness == QLatin1String("qt-core"))
            return {QStringLiteral("out-of-scope.adapter"), QStringLiteral("Renderer-half scenarios require a mounted Quick view"), true};
        return {QStringLiteral("not-implemented.e2e"), QStringLiteral("Renderer-half scenario handler not registered")};
    }
    if (base.contains(QStringLiteral("v0_")))
        return {QStringLiteral("out-of-scope.legacy"), QStringLiteral("Out of scope: legacy protocol suite; only 1.0 is supported"), true};
    if (base == QLatin1String("rpc_functions") || base == QLatin1String("agent_function_routing"))
        return {QStringLiteral("not-implemented.rpc"), QStringLiteral("Core RPC handler not registered")};
    if (base == QLatin1String("adapter_conformance") || base == QLatin1String("accessibility") || base == QLatin1String("markdown_subset")) {
        if (harness == QLatin1String("qt-core"))
            return {QStringLiteral("out-of-scope.adapter"), QStringLiteral("Out of scope for qt-core: adapter suite requires a mounted Quick view"), true};
        if (base != QLatin1String("markdown_subset")) {
            const QSet<QString> implemented{QStringLiteral("Text"), QStringLiteral("Row"), QStringLiteral("Column"), QStringLiteral("Button"), QStringLiteral("TextField"),
                QStringLiteral("Card"), QStringLiteral("Icon"), QStringLiteral("Divider"), QStringLiteral("Image"), QStringLiteral("List"), QStringLiteral("CheckBox"),
                QStringLiteral("ChoicePicker"), QStringLiteral("DateTimeInput"), QStringLiteral("Slider"), QStringLiteral("Tabs"), QStringLiteral("Modal"), QStringLiteral("Video"), QStringLiteral("AudioPlayer"),
                // These are deliberate fixture registrations / unknown-type probes.
                QStringLiteral("StatusBadge"), QStringLiteral("UnregisteredFutureWidget")};
            QSet<QString> missing;
            std::function<void(QJsonValue)> collect = [&](QJsonValue value) {
                if (value.isArray()) { for (const auto &v : value.toArray()) collect(v); }
                if (value.isObject()) {
                    const auto object = value.toObject();
                    const auto component = object.value(QStringLiteral("component"));
                    if (component.isString() && !implemented.contains(component.toString())) missing.insert(component.toString());
                    for (const auto &v : object) collect(v);
                }
            };
            collect(test.data);
            if (!missing.isEmpty()) {
                auto names = missing.values(); names.sort();
                return {QStringLiteral("out-of-scope.components"), QStringLiteral("Missing component(s): ") + names.join(QStringLiteral(", ")), true};
            }
        }
        return {QStringLiteral("not-implemented.adapter"), QStringLiteral("Adapter rendering/accessibility/Markdown handler not implemented")};
    }
    const auto action = test.data.value(QStringLiteral("action")).toString();
    if (test.id == QLatin1String("test_v10_mcp_catalog_round_trip"))
        return {QStringLiteral("out-of-scope.catalog-export"),
            QStringLiteral("Published v1.0 MCP catalog round-trip needs Catalog export/toJson, which is not implemented; schema import runs separately at pin 53a931343"),true};
    if (action == QLatin1String("to_json") || action == QLatin1String("derive") || action == QLatin1String("round_trip") || action == QLatin1String("validation_schema"))
        return {QStringLiteral("out-of-scope.catalog-export"), QStringLiteral("Out of scope: catalog export"), true};
    static const QSet<QString> dataSuites{QStringLiteral("data_model"), QStringLiteral("data_model_pointers"), QStringLiteral("data_deletion"), QStringLiteral("data_context"), QStringLiteral("expressions")};
    if (dataSuites.contains(base) && (action == QLatin1String("validate") || action == QLatin1String("process_messages")))
        return {QStringLiteral("not-implemented.processing"), QStringLiteral("Needs MessageProcessor")};
    if (dataSuites.contains(base))
        return {QStringLiteral("not-implemented.data"), QStringLiteral("Data layer/expression suite handler not implemented")};
    ScopeDecision result;
    if (base == QLatin1String("node_resolution")) {
        result = {QStringLiteral("not-implemented.nodes"), QStringLiteral("Node API suite handler not implemented")};
    } else {
        static const QSet<QString> processingSuites{QStringLiteral("catalog"), QStringLiteral("common_types"), QStringLiteral("agent_to_renderer"), QStringLiteral("add_catalog"), QStringLiteral("validator_v1_0"), QStringLiteral("message_processor_v1_0"), QStringLiteral("message_processor_scaling"), QStringLiteral("functions"), QStringLiteral("index_function"), QStringLiteral("actions"), QStringLiteral("composition_constraints"), QStringLiteral("reserved_keys"), QStringLiteral("validation_result"), QStringLiteral("error_responses"), QStringLiteral("multi_catalog")};
        if (!processingSuites.contains(base))
            error(QStringLiteral("No scope decision for suite %1").arg(test.suite));
        result = {QStringLiteral("not-implemented.processing"), QStringLiteral("Catalog/processing/functions suite handler not implemented")};
    }
    const auto note = pendingScopeNote(test);
    if (!note.isEmpty())
        result.reason += QStringLiteral("; ") + note;
    return result;
}
QString scopeReason(const Case &test, const QString &harness)
{
    return scopeDecision(test, harness).reason;
}
QJsonObject scopeCounts(const QList<Case> &cases, const QString &harness)
{
    QJsonObject result;
    for (const auto &test : cases) {
        const auto decision = scopeDecision(test, harness);
        auto suite = result.value(test.suite).toObject();
        if (decision.outOfScope)
            suite[decision.category] = suite.value(decision.category).toInt() + 1;
        result[test.suite] = suite; // Include suites with zero exclusions, too.
    }
    return result;
}
void checkScopeExpectations(const QList<Case> &cases, const QString &harness, const QJsonObject &expectations)
{
    if (expectations.size() != 2 || !expectations.contains(QStringLiteral("qt-core")) || !expectations.contains(QStringLiteral("qt-quick")))
        error(QStringLiteral("Scope expectations must name exactly qt-core and qt-quick"));
    const auto actual = scopeCounts(cases, harness);
    const auto expected = expectations.value(harness);
    if (!expected.isObject() || expected.toObject() != actual)
        error(QStringLiteral("Scope expectations differ for %1; review tests/conformance/scope_expectations.json.\nExpected: %2\nActual: %3")
                  .arg(harness, QString::fromUtf8(QJsonDocument(expected.toObject()).toJson(QJsonDocument::Compact)),
                       QString::fromUtf8(QJsonDocument(actual).toJson(QJsonDocument::Compact))));
}
void writeScopeReport(const QList<Case> &cases, const QMap<QString, Outcome> &outcomes,
                      const QString &harness, const QString &path)
{
    QMap<QString, QMap<QString, int>> counts;
    QMap<QString, int> totals;
    QMap<QString, QMap<QString, int>> pending;
    for (const auto &test : cases) {
        const auto outcome = outcomes.value(key(test), {QStringLiteral("not-run"), {}});
        const auto category = outcome.status == QLatin1String("skipped") ? outcome.category : outcome.status;
        ++counts[test.suite][category];
        ++totals[category];
        const auto note = pendingScopeNote(test);
        if (!note.isEmpty())
            ++pending[test.suite][note];
    }
    QString report = QStringLiteral("# %1 scope report\n\nActual run outcomes. `not-implemented.*` is distinct from `out-of-scope.*`.\n"
                                    "Out-of-scope policy counts are checked strictly against the checked-in expectations, independently of handler availability.\n\n"
                                    "| Suite | Reason category / outcome | Cases |\n|---|---|---:|\n").arg(harness);
    for (auto suite = counts.cbegin(); suite != counts.cend(); ++suite) {
        for (auto count = suite.value().cbegin(); count != suite.value().cend(); ++count)
            report += QStringLiteral("| `%1` | %2 | %3 |\n").arg(markdown(suite.key()), count.key()).arg(count.value());
    }
    report += QStringLiteral("\n| Category / outcome | Total |\n|---|---:|\n");
    for (auto count = totals.cbegin(); count != totals.cend(); ++count)
        report += QStringLiteral("| %1 | %2 |\n").arg(count.key()).arg(count.value());
    report += QStringLiteral("\nFixture notes:\n\n| Suite | Note | Cases |\n|---|---|---:|\n");
    for (auto suite = pending.cbegin(); suite != pending.cend(); ++suite) {
        for (auto count = suite.value().cbegin(); count != suite.value().cend(); ++count)
            report += QStringLiteral("| `%1` | %2 | %3 |\n").arg(markdown(suite.key()), markdown(count.key())).arg(count.value());
    }
    QSaveFile file(path);
    const auto bytes = report.toUtf8();
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        error(QStringLiteral("Cannot write scope report %1").arg(path));
}
}
