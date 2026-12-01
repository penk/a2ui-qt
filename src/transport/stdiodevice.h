// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uitransport_export.h>
#include <QIODevice>
#include <memory>

namespace a2ui::transport {
// Unix asynchronous stdin/stdout adapter. Diagnostics must go to stderr.
class A2UITRANSPORT_EXPORT StdioDevice : public QIODevice {
    Q_OBJECT
public:
    explicit StdioDevice(QObject *parent = nullptr);
    StdioDevice(int inputFd, int outputFd, QObject *parent = nullptr);
    ~StdioDevice() override;
    bool start();
    void close() override;
    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override;
protected:
    qint64 readData(char *, qint64) override;
    qint64 writeData(const char *, qint64) override;
private:
    struct State;
    std::unique_ptr<State> d;
};
}
