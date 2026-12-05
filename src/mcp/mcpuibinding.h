// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <mcp/mcpclient.h>
#include <core/catalog/catalog.h>
#include <core/datamodel/datacontext.h>
#include <core/processing/messageprocessor.h>

namespace a2ui::mcp {
namespace detail { struct BindingAccess; }
struct ToolGrant {
    enum Mode { ActivatedAction, ReadOnlyBackground };
    QString clientId;
    QString toolName;
    // Host-selected object, not an ID supplied by the peer. Internally weak.
    SurfaceModel *surface = nullptr;
    Mode mode = ActivatedAction;
    // Required host predicate, called at admission and again before dispatch.
    // Must not consume a one-use approval; callbacks may revoke/close owners.
    std::function<bool(const QJsonObject &)> arguments;
    bool allowTargetWrite = false;
    bool allowHydration = false;
    QStringList resourceUris; // Exact a2ui:// identifiers, including inline data.
    QStringList resourcePrefixes; // Explicit namespaces ending in '/'.
};
struct BindingOptions {
    qsizetype maxOperations = 64;
    qsizetype maxSurfaceOperations = 8;
    qsizetype maxResources = 16;
    qsizetype maxMessages = 1000;
    qsizetype maxExchangeBytes = 16 * 1024 * 1024;
    qsizetype maxResultBytes = 1024 * 1024;
    // Cache budgets divide equally between registered clients (integer shares).
    qsizetype maxTemplateEntries = 100;
    qsizetype maxTemplateBytes = 16 * 1024 * 1024;
    int legacyTemplateTtlMs = 60000;
    int callTimeoutMs = 120000; // Includes queueing, the tool and dependent reads.
    QString noticeCatalogId = QStringLiteral("https://a2ui.org/specification/v1_0/catalogs/basic/catalog.json");
    // Text function limits; maxima: 16384 items, 1048576 code points, 1000 ms.
    qsizetype maxTextItems = 256;
    qsizetype maxTextSubjectPoints = 4096; // Aggregate across input array elements.
    qsizetype maxTransformSteps = 1000000; // Hard maximum 4000000; other JMESPath caps are fixed.
    int textTimeoutMs = 50; // Checked between and after regex matches.
};

// One host-owned MCP presentation trust domain. Borrows a processor on this
// thread; a sidecar uses a separate processor from its outer channel. No outbound
// listener is installed. Register createCatalog() before creating caller surfaces.
class A2UIMCP_EXPORT McpUiBinding final : public QObject {
    Q_OBJECT
public:
    explicit McpUiBinding(MessageProcessor &, BindingOptions = {}, QObject *parent = nullptr);
    ~McpUiBinding() override;
    static QString catalogId(); // Native profile; never the upstream MCP ID.
    // Own-ID profile: callMcpTool, transformData, updateDataModel, split, regexCapture.
    // updateDataModel is action-only; transformData/split/regexCapture are pure.
    // JMESPath: 16384 expression units, 256 parser/evaluation depth, 4096 AST
    // nodes, 256 units per numeric token, host-configured fuel (default 1000000);
    // 1 MiB/65536 nodes/depth 128 per value, 16384 items,
    // 8 MiB/262144 cumulative construction units. Exhaustion is an error.
    // Text functions: 1 MiB JSON input/output, host-configured item/subject
    // and elapsed-work limits in BindingOptions. Regex: 256 pattern
    // code points, portable dialect, 16384 compile-expansion units; engine
    // limits 10000 match steps, depth
    // 10000, heap 4096 KiB, JIT disabled. Budget exhaustion is an error.
    Catalog createCatalog() const;
    // Explicit published-ID compatibility profile, with the same five
    // functions and McpApp's wire schema. Hosts register a fixed notice view;
    // no HTML runtime or bridge is supplied. Register before creating surfaces.
    Catalog createPublishedCatalog() const;
    void addClient(QString hostId, McpClient &);
    void removeClient(QStringView hostId);
    void setGrants(QList<ToolGrant>); // Retains matching leases; cancels removed/changed grants.
    void revokeSurface(const InvocationOrigin &);
    void invalidateTemplates(); // Cache only; leaves live surface objects intact.
    void close(); // Permanent detach; cancels work and removes still-owned UI.
    qsizetype pendingOperations() const;
signals:
    void surfaceAvailable(QString surfaceId);
    void textReceived(QString text); // Untrusted plain text, never markup.
    void unsupportedUi(QString notice); // Fixed native notice, no HTML source.
private:
    friend struct detail::BindingAccess;
    struct Private;
    std::shared_ptr<Private> d;
};
}
