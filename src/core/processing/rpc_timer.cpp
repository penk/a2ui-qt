// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "rpchandler.h"
#include <QTimer>
#include <QPointer>
#include <QCoreApplication>
#include <QAbstractEventDispatcher>
#include <QElapsedTimer>
#include <QThread>
#include <limits>

namespace a2ui {
RpcScheduler defaultRpcScheduler()
{
    return [](std::chrono::milliseconds delay, std::function<void()> callback) {
        auto *dispatcher = QAbstractEventDispatcher::instance(QThread::currentThread());
        if (!QCoreApplication::instance() || !dispatcher)
            throw A2uiStateError(QStringLiteral("RPC timers require an event dispatcher or an injected scheduler"));
        auto *timer = new QTimer(dispatcher);
        timer->setSingleShot(true);
        const QPointer<QTimer> guard(timer);
        QElapsedTimer elapsed;
        elapsed.start();
        const auto interval = [](qint64 remaining) {
            return int(qBound<qint64>(0, remaining, qint64(std::numeric_limits<int>::max())));
        };
        QObject::connect(timer, &QTimer::timeout, timer,
            [guard, elapsed, delay, interval, callback = std::move(callback)] {
                if (!guard) return;
                const auto spent = elapsed.elapsed();
                if (spent < delay.count()) {
                    guard->start(interval(delay.count() - spent));
                    return;
                }
                // Cancellation from the callback cannot destroy this QObject
                // while Qt is still delivering its timeout signal.
                guard->stop();
                guard->deleteLater();
                callback();
            });
        timer->start(interval(delay.count()));
        return RpcHandle([guard] {
            if (!guard) return;
            guard->stop();
            guard->disconnect();
            guard->deleteLater();
        });
    };
}
}
