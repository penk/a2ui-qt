// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "activation.h"
#include <utility>
namespace a2ui {
static thread_local bool activated = false;
UserActivationScope::UserActivationScope(bool value) : m_previous(std::exchange(activated, value)) {}
UserActivationScope::~UserActivationScope() { activated = m_previous; }
bool UserActivationScope::active() { return activated; }
}
