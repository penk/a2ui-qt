// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uicore_export.h>
namespace a2ui {
// Trusted host entry points assert gesture intent for this synchronous stack only.
class A2UICORE_EXPORT UserActivationScope {
public:
    explicit UserActivationScope(bool activated);
    ~UserActivationScope();
    UserActivationScope(const UserActivationScope &) = delete;
    UserActivationScope &operator=(const UserActivationScope &) = delete;
    static bool active();
private:
    bool m_previous;
};
}
