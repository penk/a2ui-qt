// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uiquick_export.h>
#include <core/processing/surface.h>
#include <QQmlEngine>
#include <QQmlNetworkAccessManagerFactory>

namespace a2ui::quick {
// Install before instantiating any QML. Media remains disabled until a guarded
// backend is available; QML's manager does not govern multimedia/local decoding.
class A2UIQUICK_EXPORT A2uiHost : public QObject {
    Q_OBJECT
public:
    using UrlAllowlist = std::function<bool(const QUrl &)>;
    explicit A2uiHost(QObject *parent = nullptr);
    ~A2uiHost() override;
    // The allowlist may run on the GUI thread (ImageResources) or a QML
    // resource-loader thread (QQmlNetworkAccessManagerFactory). Calls and
    // replacements are serialized by the host's recursive mutex. Callbacks
    // must be thread-safe and must not block waiting for the GUI thread:
    // a GUI-thread configuration change may be waiting for that same mutex.
    void setNetworkAllowlist(UrlAllowlist);
    void setOpenUrlHandler(std::function<void(const QUrl &)>);
    void setBaseUrl(QUrl);
    void configure(QQmlEngine *engine);
    HostFunctions hostFunctions() const;
    bool mediaEnabled() const { return false; }
    bool allowsMedia(const QUrl &) const { return false; }
private:
    struct State;
    std::shared_ptr<State> m_state;
};
}
