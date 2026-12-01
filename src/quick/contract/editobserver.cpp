// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "editobserver.h"
#include <QCoreApplication>
#include <QEvent>
#include <QMetaMethod>
#include <QInputMethodEvent>
#include <QVariant>

namespace a2ui::quick::contract {
namespace {
bool editEvent(QEvent::Type type)
{
    return type == QEvent::KeyPress || type == QEvent::InputMethod
        || type == QEvent::Drop || type == QEvent::MouseButtonPress
        || type == QEvent::MouseButtonRelease;
}
bool commitsText(QEvent *event)
{
    if (event->type() != QEvent::InputMethod) return true;
    const auto *input = static_cast<QInputMethodEvent *>(event);
    return !input->commitString().isEmpty() || input->replacementLength() != 0;
}
}

EditObserver::~EditObserver()
{
    if (m_target) m_target->removeEventFilter(this);
}
void EditObserver::setTarget(QObject *target)
{
    if (m_target == target) return;
    if (m_target) m_target->removeEventFilter(this);
    disconnect(m_connection);
    m_target = target;
    m_editDepth = 0;
    m_nativeSignal = false;
    if (target) {
        const auto signal = target->metaObject()->indexOfSignal("textEdited()");
        m_nativeSignal = signal >= 0;
        if (m_nativeSignal) {
            m_connection = connect(target, target->metaObject()->method(signal), this,
                metaObject()->method(metaObject()->indexOfSlot("nativeEdited()")));
        }
        // Always observe edit events: native textEdited omits IME commits, and
        // Qt 6.8 has no textEdited signal at all.
        target->installEventFilter(this);
    }
    emit targetChanged();
}
void EditObserver::beginEdit(bool accept)
{
    if (m_editDepth++ == 0) {
        m_before = m_target ? m_target->property("text").toString() : QString{};
        m_acceptTransaction = accept;
    }
}
void EditObserver::finishEdit()
{
    if (m_editDepth <= 0 || --m_editDepth != 0 || !m_target) return;
    if (!m_acceptTransaction) return;
    if (m_before == m_target->property("text").toString()) return;
    publishEdit();
}
void EditObserver::publishEdit()
{
    if (m_publishing) return;
    QPointer<EditObserver> alive(this);
    m_publishing = true;
    emit edited();
    if (alive) m_publishing = false;
}
void EditObserver::nativeEdited()
{
    if (m_editDepth == 0) publishEdit();
}
bool EditObserver::eventFilter(QObject *watched, QEvent *event)
{
    if (watched != m_target || m_editDepth || !editEvent(event->type())) return false;
    QPointer<EditObserver> alive(this);
    beginEdit(commitsText(event));
    QCoreApplication::sendEvent(watched, event);
    if (alive) finishEdit();
    return true;
}
}
