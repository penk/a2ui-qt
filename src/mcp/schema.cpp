// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "schema.h"
#include "codec.h"
#include <QStringDecoder>
#include <QUrl>
#include <algorithm>

namespace a2ui::mcp::detail {
namespace {
    const QString dialect = QStringLiteral("https://json-schema.org/draft/2020-12/schema");
    const QStringList maps { QStringLiteral("definitions"), QStringLiteral("properties"),
        QStringLiteral("patternProperties") };
    const QStringList arrays { QStringLiteral("allOf"), QStringLiteral("anyOf"), QStringLiteral("oneOf") };
    const QStringList singles { QStringLiteral("additionalProperties"), QStringLiteral("propertyNames"),
        QStringLiteral("contains"), QStringLiteral("not"), QStringLiteral("if"), QStringLiteral("then"),
        QStringLiteral("else") };
    const QSet<QString> keywords { QStringLiteral("$schema"), QStringLiteral("$id"), QStringLiteral("$ref"),
        QStringLiteral("$comment"), QStringLiteral("type"), QStringLiteral("enum"), QStringLiteral("const"),
        QStringLiteral("title"), QStringLiteral("description"), QStringLiteral("default"),
        QStringLiteral("examples"), QStringLiteral("readOnly"), QStringLiteral("writeOnly"),
        QStringLiteral("multipleOf"), QStringLiteral("maximum"), QStringLiteral("exclusiveMaximum"),
        QStringLiteral("minimum"), QStringLiteral("exclusiveMinimum"), QStringLiteral("maxLength"),
        QStringLiteral("minLength"), QStringLiteral("pattern"), QStringLiteral("items"),
        QStringLiteral("additionalItems"), QStringLiteral("maxItems"), QStringLiteral("minItems"),
        QStringLiteral("uniqueItems"), QStringLiteral("contains"), QStringLiteral("maxProperties"),
        QStringLiteral("minProperties"), QStringLiteral("required"), QStringLiteral("properties"),
        QStringLiteral("patternProperties"), QStringLiteral("additionalProperties"),
        QStringLiteral("dependencies"), QStringLiteral("propertyNames"), QStringLiteral("if"),
        QStringLiteral("then"), QStringLiteral("else"), QStringLiteral("allOf"), QStringLiteral("anyOf"),
        QStringLiteral("oneOf"), QStringLiteral("not"), QStringLiteral("definitions"),
        QStringLiteral("format"), QStringLiteral("contentEncoding"), QStringLiteral("contentMediaType"),
        QStringLiteral("x-mcp-header") };
    bool schema(const QJsonValue &value) { return value.isObject() || value.isBool(); }
    QString escaped(QString key)
    {
        key.replace(QLatin1String("~"), QLatin1String("~0"));
        key.replace(QLatin1String("/"), QLatin1String("~1"));
        return key;
    }
    class Translator {
    public:
        const Limits &limits;
        QString error;
        QMap<QString, QString> locations;
        qsizetype pathBytes = 0, visits = 0;
        explicit Translator(const Limits &value)
            : limits(value)
        {
        }
        void refuse(const char *message)
        {
            if (error.isEmpty())
                error = QString::fromLatin1(message);
        }
        QString child(const QString &path, const QString &key)
        {
            if (key.size() > 4096
                || path.size() + key.size() + key.count(QLatin1Char('~')) + key.count(QLatin1Char('/')) + 1
                    > 4096) {
                refuse("Draft-07 schema pointer budget exceeded");
                return {};
            }
            return path + QLatin1Char('/') + escaped(key);
        }
        bool budget(int depth)
        {
            if (!error.isEmpty())
                return false;
            if (++visits > std::min<qsizetype>(limits.jsonNodes, 200000) * 2
                || depth > std::min<qsizetype>(50, limits.jsonDepth)) {
                refuse("Draft-07 schema work or depth budget exceeded");
                return false;
            }
            return true;
        }
        QJsonValue translate(
            const QJsonValue &value, const QString &before = {}, const QString &after = {}, int depth = 0)
        {
            if (!budget(depth))
                return {};
            if (!schema(value)) {
                refuse("Invalid draft-07 subschema");
                return {};
            }
            const auto charge = (before.size() + after.size()) * qsizetype(sizeof(QChar));
            const auto maximum = std::min<qsizetype>(limits.frameBytes, 4 * 1024 * 1024) * 4;
            if (charge > maximum - pathBytes) {
                refuse("Draft-07 schema pointer budget exceeded");
                return {};
            }
            pathBytes += charge;
            locations.insert(before, after);
            if (value.isBool())
                return value;
            auto object = value.toObject();
            for (auto it = object.begin(); it != object.end(); ++it)
                if (!keywords.contains(it.key())) {
                    refuse("Unsupported draft-07 schema keyword");
                    return {};
                }
            if (object.contains(QStringLiteral("$ref")) && object.size() != 1) {
                refuse("Draft-07 $ref siblings are unsupported");
                return {};
            }
            if (object.contains(QStringLiteral("$schema"))) {
                if (depth != 0) {
                    refuse("Nested draft-07 dialect declarations are unsupported");
                    return {};
                }
                object.insert(QStringLiteral("$schema"), dialect);
            }
            if (object.contains(QStringLiteral("$id"))) {
                const auto identifier = object.value(QStringLiteral("$id"));
                const QUrl url(identifier.toString(), QUrl::StrictMode);
                if (depth != 0 || !identifier.isString() || !url.isValid() || url.hasFragment()) {
                    refuse("Draft-07 nested or fragment identifiers are unsupported");
                    return {};
                }
            }
            for (const auto &key : maps)
                if (object.contains(key)) {
                    if (!object.value(key).isObject()) {
                        refuse("Invalid draft-07 schema map");
                        return {};
                    }
                    auto entries = object.take(key).toObject();
                    const auto target = key == QLatin1String("definitions") ? QStringLiteral("$defs") : key;
                    for (auto it = entries.begin(); it != entries.end(); ++it)
                        it.value() = translate(it.value(), child(child(before, key), it.key()),
                            child(child(after, target), it.key()), depth + 1);
                    object.insert(target, entries);
                }
            for (const auto &key : arrays)
                if (object.contains(key)) {
                    if (!object.value(key).isArray()) {
                        refuse("Invalid draft-07 schema array");
                        return {};
                    }
                    auto entries = object.value(key).toArray();
                    for (qsizetype i = 0; i < entries.size(); ++i)
                        entries[i] = translate(entries[i], child(child(before, key), QString::number(i)),
                            child(child(after, key), QString::number(i)), depth + 1);
                    object.insert(key, entries);
                }
            for (const auto &key : singles)
                if (object.contains(key))
                    object.insert(
                        key, translate(object.value(key), child(before, key), child(after, key), depth + 1));
            const auto items = object.value(QStringLiteral("items"));
            const auto additional = object.take(QStringLiteral("additionalItems"));
            if (!additional.isUndefined() && !schema(additional)) {
                refuse("Invalid draft-07 additionalItems");
                return {};
            }
            if (items.isArray()) {
                auto tuple = items.toArray();
                for (qsizetype i = 0; i < tuple.size(); ++i)
                    tuple[i] = translate(tuple[i],
                        child(child(before, QStringLiteral("items")), QString::number(i)),
                        child(child(after, QStringLiteral("prefixItems")), QString::number(i)), depth + 1);
                object.insert(QStringLiteral("prefixItems"), tuple);
                object.insert(QStringLiteral("items"),
                    additional.isUndefined()
                        ? QJsonValue(true)
                        : translate(additional, child(before, QStringLiteral("additionalItems")),
                              child(after, QStringLiteral("items")), depth + 1));
            } else if (!items.isUndefined()) {
                object.insert(QStringLiteral("items"),
                    translate(items, child(before, QStringLiteral("items")),
                        child(after, QStringLiteral("items")), depth + 1));
            }
            // additionalItems has no effect without tuple-form items. References to
            // that dropped location are refused by the second pass.
            if (object.contains(QStringLiteral("dependencies"))) {
                const auto dependencies = object.take(QStringLiteral("dependencies"));
                if (!dependencies.isObject()) {
                    refuse("Invalid draft-07 dependencies");
                    return {};
                }
                QJsonObject required, schemas;
                const auto entries = dependencies.toObject();
                for (auto it = entries.begin(); it != entries.end(); ++it) {
                    if (it.value().isArray()) {
                        QSet<QString> seen;
                        for (const auto &name : it.value().toArray()) {
                            if (!name.isString() || seen.contains(name.toString())) {
                                refuse("Invalid draft-07 property dependency");
                                return {};
                            }
                            seen.insert(name.toString());
                        }
                        required.insert(it.key(), it.value());
                    } else {
                        schemas.insert(it.key(),
                            translate(it.value(),
                                child(child(before, QStringLiteral("dependencies")), it.key()),
                                child(child(after, QStringLiteral("dependentSchemas")), it.key()),
                                depth + 1));
                    }
                }
                if (!required.isEmpty())
                    object.insert(QStringLiteral("dependentRequired"), required);
                if (!schemas.isEmpty())
                    object.insert(QStringLiteral("dependentSchemas"), schemas);
            }
            return object;
        }
        QString pointer(const QJsonValue &value)
        {
            if (!value.isString()) {
                refuse("Invalid draft-07 reference");
                return {};
            }
            const auto ref = value.toString();
            const QUrl uri(ref, QUrl::StrictMode);
            if (!ref.startsWith(QLatin1Char('#')) || !uri.isValid()) {
                refuse("Remote draft-07 references are unsupported");
                return {};
            }
            const auto encoded = ref.mid(1).toUtf8();
            QByteArray bytes;
            for (qsizetype i = 0; i < encoded.size(); ++i) {
                if (encoded[i] != '%')
                    bytes.append(encoded[i]);
                else {
                    const auto hex = [](char c) {
                        if (c >= '0' && c <= '9')
                            return c - '0';
                        if (c >= 'a' && c <= 'f')
                            return c - 'a' + 10;
                        if (c >= 'A' && c <= 'F')
                            return c - 'A' + 10;
                        return -1;
                    };
                    if (i + 2 >= encoded.size() || hex(encoded[i + 1]) < 0 || hex(encoded[i + 2]) < 0) {
                        refuse("Invalid draft-07 reference encoding");
                        return {};
                    }
                    bytes.append(char(hex(encoded[i + 1]) * 16 + hex(encoded[i + 2])));
                    i += 2;
                }
            }
            QStringDecoder decoder(QStringDecoder::Utf8, QStringConverter::Flag::Stateless);
            const QString decoded = decoder(bytes);
            if (decoder.hasError()) {
                refuse("Invalid draft-07 reference encoding");
                return {};
            }
            if (!decoded.isEmpty() && !decoded.startsWith(QLatin1Char('/'))) {
                refuse("Draft-07 anchor references are unsupported");
                return {};
            }
            if (decoded.isEmpty())
                return {};
            QString canonical;
            for (auto part : decoded.mid(1).split(QLatin1Char('/'))) {
                for (qsizetype i = 0; i < part.size(); ++i)
                    if (part[i] == QLatin1Char('~')
                        && (i + 1 == part.size()
                            || (part[++i] != QLatin1Char('0') && part[i] != QLatin1Char('1')))) {
                        refuse("Invalid draft-07 schema pointer");
                        return {};
                    }
                part.replace(QLatin1String("~1"), QLatin1String("/"));
                part.replace(QLatin1String("~0"), QLatin1String("~"));
                canonical = child(canonical, part);
            }
            return canonical;
        }
        QJsonValue rewrite(QJsonValue value, int depth = 0)
        {
            if (!budget(depth) || !value.isObject())
                return value;
            auto object = value.toObject();
            if (object.contains(QStringLiteral("$ref"))) {
                const auto path = pointer(object.value(QStringLiteral("$ref")));
                if (!error.isEmpty())
                    return {};
                const auto found = locations.constFind(path);
                if (found == locations.cend()) {
                    refuse("Draft-07 reference target is missing or unsupported");
                    return {};
                }
                object.insert(QStringLiteral("$ref"),
                    QStringLiteral("#") + QString::fromLatin1(QUrl::toPercentEncoding(found.value(), "/~$")));
            }
            for (const auto &key : { QStringLiteral("$defs"), QStringLiteral("properties"),
                     QStringLiteral("patternProperties"), QStringLiteral("dependentSchemas") }) {
                if (!object.value(key).isObject())
                    continue;
                auto entries = object.value(key).toObject();
                for (auto it = entries.begin(); it != entries.end(); ++it)
                    it.value() = rewrite(it.value(), depth + 1);
                object.insert(key, entries);
            }
            QStringList lists = arrays;
            lists.append(QStringLiteral("prefixItems"));
            for (const auto &key : lists)
                if (object.value(key).isArray()) {
                    auto entries = object.value(key).toArray();
                    for (qsizetype i = 0; i < entries.size(); ++i)
                        entries[i] = rewrite(entries[i], depth + 1);
                    object.insert(key, entries);
                }
            QStringList children = singles;
            children.append(QStringLiteral("items"));
            for (const auto &key : children)
                if (object.contains(key))
                    object.insert(key, rewrite(object.value(key), depth + 1));
            return object;
        }
    };
}
QString normalizeToolSchema(const QJsonValue &input, const Limits &limits, QJsonValue &output)
{
    if (!schema(input))
        return QStringLiteral("Expected an object or boolean tool schema");
    if (checkValue(input, limits, limits.frameBytes))
        return QStringLiteral("Tool schema exceeds JSON limits");
    const auto declaration = input.toObject().value(QStringLiteral("$schema"));
    if (declaration.isUndefined() || declaration == QJsonValue(dialect)) {
        output = input;
        return {};
    }
    const auto name = declaration.toString();
    if (name != QLatin1String("http://json-schema.org/draft-07/schema#")
        && name != QLatin1String("https://json-schema.org/draft-07/schema#")
        && name != QLatin1String("http://json-schema.org/draft-07/schema")
        && name != QLatin1String("https://json-schema.org/draft-07/schema"))
        return QStringLiteral("Unsupported tool schema dialect");
    Translator translator(limits);
    auto translated = translator.translate(input);
    if (translator.error.isEmpty())
        translated = translator.rewrite(translated);
    if (!translator.error.isEmpty())
        return translator.error;
    if (checkValue(translated, limits, limits.frameBytes))
        return QStringLiteral("Translated tool schema exceeds JSON limits");
    output = std::move(translated);
    return {};
}
}
