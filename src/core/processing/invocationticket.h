// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <QString>
#include <memory>

namespace a2ui {
class RpcHandler;
namespace detail {
// A weak borrow of one pending invocation. It does not keep a call alive.
class InvocationTicket {
    friend class a2ui::RpcHandler;
    std::weak_ptr<void> m_state;
    std::weak_ptr<const int> m_identity;
    QString m_id;
    quint64 m_epoch = 0;
};
}
}
