// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "types.h"
#include <utility>

namespace a2ui::mcp {
QString versionString(Version version)
{
    switch (version) {
    case Version::V20260728: return QStringLiteral("2026-07-28");
    case Version::V20251125: return QStringLiteral("2025-11-25");
    case Version::Auto: return {};
    }
    return {};
}
RequestHandle::RequestHandle(std::function<void()> cancel) : m_cancel(std::move(cancel)) {}
RequestHandle::~RequestHandle() { cancel(); }
RequestHandle::RequestHandle(RequestHandle &&other) noexcept
    : m_cancel(std::exchange(other.m_cancel, {})) {}
RequestHandle &RequestHandle::operator=(RequestHandle &&other) noexcept
{
    if (this != &other) {
        auto previous = std::exchange(m_cancel, std::exchange(other.m_cancel, {}));
        if (previous) previous();
    }
    return *this;
}
void RequestHandle::cancel()
{
    if (auto callback = std::exchange(m_cancel, {}))
        callback();
}
}
