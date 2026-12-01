// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "surface.h"

namespace a2ui::detail {
// Engine and test support only; this header is outside the application include set.
class SurfaceAccess {
public:
    static std::weak_ptr<SurfaceLifetime> lifetime(const SurfaceModel &surface) { return surface.m_lifetime; }
    static ReactiveScheduler scheduler(const SurfaceModel &surface) { return surface.m_scheduler; }
    static EventSource<QJsonObject> &actions(SurfaceModel &surface) { return surface.m_actions; }
    static EventSource<A2uiErrorInfo> &warnings(SurfaceModel &surface) { return surface.m_warnings; }
    static void setAgentFunctionCaller(SurfaceModel &surface, AgentFunctionCaller caller,
                                       std::function<RpcHandle()> defer = {}) {
        surface.setAgentFunctionCaller(std::move(caller), std::move(defer));
    }
};
}
