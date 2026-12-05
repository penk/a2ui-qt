// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "messageprocessor.h"
#include "invocationticket.h"
#include <QScopeGuard>

namespace a2ui::detail {
// Transport support only; the application listener keeps its bare-envelope API.
class ProcessorAccess {
public:
    static InvocationTicket invocationTicket(const MessageProcessor &processor, QStringView id) {
        return processor.m_rpc.invocationTicket(id);
    }
    static bool isCurrent(const MessageProcessor &processor, const InvocationTicket &ticket) {
        return processor.m_rpc.isCurrent(ticket);
    }
    static void setOutboundListener(MessageProcessor &processor,
        std::function<void(QJsonObject, std::weak_ptr<SurfaceLifetime>)> listener,
        std::function<bool(std::weak_ptr<SurfaceLifetime>)> admission,
        std::function<bool(QStringView)> actionAdmission = {}) {
        processor.setOutboundListenerWithOrigin(std::move(listener), std::move(admission), std::move(actionAdmission));
    }
    static void setPeerSurfaceAdmission(MessageProcessor &processor,
        std::function<bool(std::weak_ptr<SurfaceLifetime>)> admission) {
        processor.m_peerSurfaceAdmission = std::move(admission);
    }
    // Errors caused by this input are the peer's, whichever surface it names.
    static void processPeerBytes(MessageProcessor &processor, QByteArrayView bytes) {
        const auto flag = processor.m_peerInput;
        *flag = true;
        const auto reset = qScopeGuard([flag] { *flag = false; });
        processor.processBytes(bytes);
    }
};
}
