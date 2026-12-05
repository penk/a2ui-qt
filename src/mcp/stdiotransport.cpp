// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "stdiotransport.h"
#include "stdioaccess.h"
#include "codec.h"
#include "framing.h"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTimer>
#include <QScopeGuard>
#include <algorithm>

namespace a2ui::mcp {
namespace {
bool environmentName(const QString &name)
{
    return !name.isEmpty() && !name.contains(QLatin1Char('=')) && !name.contains(QChar::Null)
        && name.toUtf8().size() <= 4096;
}
bool text(const QString &value) { return !value.contains(QChar::Null); }
Error optionsError(const StdioOptions &options)
{
    const QFileInfo program(options.program), cwd(options.workingDirectory);
    if (!program.isAbsolute() || !program.isFile() || !program.isExecutable()
        || !cwd.isAbsolute() || !cwd.isDir() || !text(options.program) || !text(options.workingDirectory)
        || options.shutdownGraceMs < 1 || options.shutdownGraceMs > 10000
        || options.limits.frameBytes < 1 || options.limits.outgoingBytes < 1
        || options.limits.queuedBytes < 1 || options.limits.queued < 1 || options.limits.stderrBytes < 1
        || options.limits.openTimeoutMs < 1 || options.limits.idleTimeoutMs < 1)
        return {Error::InvalidOptions, QStringLiteral("Invalid host stdio command or limits")};
    qsizetype bytes = options.program.toUtf8().size() + options.workingDirectory.toUtf8().size();
    if (options.arguments.size() > 1024 || options.environment.size() > 1024 || options.inheritEnvironment.size() > 1024)
        return {Error::LimitExceeded, QStringLiteral("Stdio command budget exceeded")};
    for (const auto &argument : options.arguments) {
        if (!text(argument)) return {Error::InvalidOptions, QStringLiteral("NUL in stdio argument")};
        bytes += argument.toUtf8().size();
    }
    for (auto it = options.environment.begin(); it != options.environment.end(); ++it) {
        if (!environmentName(it.key()) || !text(it.value()))
            return {Error::InvalidOptions, QStringLiteral("Invalid stdio environment entry")};
        bytes += it.key().toUtf8().size() + it.value().toUtf8().size();
    }
    for (const auto &name : options.inheritEnvironment) {
        if (!environmentName(name)) return {Error::InvalidOptions, QStringLiteral("Invalid environment allowlist")};
        bytes += name.toUtf8().size();
    }
    if (bytes > 64 * 1024)
        return {Error::LimitExceeded, QStringLiteral("Stdio command budget exceeded")};
    return {};
}
}
struct StdioTransport::Private : std::enable_shared_from_this<Private> {
    QPointer<StdioTransport> owner;
    StdioOptions options;
    QPointer<QProcess> process;
    QPointer<QTimer> frameTimer;
    detail::JsonLines lines;
    QByteArray stderrTail;
    struct Write { QString id; QByteArray bytes; qsizetype offset = 0; std::function<bool()> admission; bool checked = false; };
    QList<Write> writes;
    qsizetype writeBytes = 0;
    bool active = false;
    bool closing = false;
    bool reported = false;
    bool pumping = false;
    bool ioPending = false;
    quint64 generation = 0;
    Private(StdioTransport *o, StdioOptions opts)
        : owner(o), options(std::move(opts)), lines(options.limits.frameBytes) {}
    void shutdown()
    {
        if (closing) return;
        if (frameTimer) frameTimer->stop();
        closing = true;
        active = false;
        writes.clear();
        writeBytes = 0;
        if (!process) return;
        auto child = process.data();
        child->closeWriteChannel();
        // These timers belong to the child, not the transport. Cleanup continues
        // asynchronously if the host destroys the transport during shutdown.
        QTimer::singleShot(options.shutdownGraceMs, child, [child, grace = options.shutdownGraceMs] {
            if (child->state() == QProcess::NotRunning) return;
            child->terminate();
            QTimer::singleShot(grace, child, [child] {
                if (child->state() != QProcess::NotRunning) child->kill();
            });
        });
    }
    void fail(Error error)
    {
        if (reported || closing) return;
        reported = true;
        shutdown();
        if (owner) emit owner->failed(error);
    }
    void finishChild(QProcess *child)
    {
        if (process != child) return;
        readStdout(true);
        readStderr();
        if (!closing) {
            auto error = lines.finish();
            fail(error ? error : Error{Error::Interrupted,QStringLiteral("Stdio child exited")});
        }
        active = false; ioPending = false;
        process.clear();
        child->deleteLater();
        if (owner) emit owner->closed();
    }
    void awaitExit()
    {
        if (closing || ioPending || !process) return;
        ioPending = true;
        writes.clear(); writeBytes = 0;
        const auto epoch = generation;
        auto self = shared_from_this();
        // A closed pipe can be reported before finished(). Preserve the child's
        // remaining stdout and let exit/EOF own the terminal classification.
        QTimer::singleShot(1000,process,[self,epoch] {
            if (self->generation != epoch || self->closing || !self->ioPending || !self->process) return;
            if (self->process->state() == QProcess::NotRunning) { self->finishChild(self->process); return; }
            self->readStdout(true); self->readStderr();
            if (self->closing) return;
            const auto error = self->lines.finish();
            self->fail(error ? error : Error{Error::Interrupted,QStringLiteral("Stdio pipe interrupted")});
        });
    }
    void drainStderr()
    {
        if (!process) return;
        while (process->bytesAvailable() > 0) {
            const auto chunk = process->read(16 * 1024);
            if (chunk.isEmpty()) break;
            if (chunk.size() >= options.limits.stderrBytes)
                stderrTail = chunk.last(options.limits.stderrBytes);
            else {
                const auto excess = stderrTail.size() + chunk.size() - options.limits.stderrBytes;
                if (excess > 0) stderrTail.remove(0, excess);
                stderrTail.append(chunk);
            }
        }
    }
    void readStderr()
    {
        if (!process) return;
        process->setReadChannel(QProcess::StandardError);
        drainStderr();
        process->setReadChannel(QProcess::StandardOutput);
    }
    void readStdout(bool final = false)
    {
        if (!process) return;
        process->setReadChannel(QProcess::StandardOutput);
        qsizetype handled = 0;
        const auto epoch = generation;
        while (process && process->bytesAvailable() > 0 && (final || handled < 256 * 1024)) {
            const auto chunk = process->read(16 * 1024);
            if (chunk.isEmpty()) break;
            handled += chunk.size();
            if (closing) continue;
            QList<QByteArray> frames;
            if (auto error = lines.append(chunk, frames)) { fail(error); return; }
            if (lines.pending()) frameTimer->start(options.limits.idleTimeoutMs);
            else frameTimer->stop();
            for (const auto &frame : frames) {
                detail::Message message;
                if (auto error = detail::parse(frame, options.limits, message)) { fail(error); return; }
                if (owner) emit owner->received(frame, {});
                if (!owner || closing || generation != epoch) return;
            }
        }
        if (process && process->bytesAvailable() > 0) {
            auto self = shared_from_this();
            QTimer::singleShot(0, process, [self] { self->readStdout(); });
        }
    }
    void pump()
    {
        if (!active || closing || ioPending || !process || pumping) return;
        pumping = true;
        const auto resetPump = qScopeGuard([&] { pumping = false; });
        while (!writes.isEmpty() && process->bytesToWrite() < 64 * 1024) {
            if (!writes.front().checked && writes.front().admission) {
                const auto id = writes.front().id;
                const auto admission = writes.front().admission;
                const auto epoch = generation;
                bool allowed = false;
                try { allowed = admission(); } catch (...) {}
                if (!owner || closing || generation != epoch || !process) return;
                if (writes.isEmpty() || writes.front().id != id) continue;
                if (!allowed) {
                    writeBytes -= writes.front().bytes.size(); writes.removeFirst();
                    emit owner->requestFailed(id,{Error::Cancelled,QStringLiteral("Admission revoked before stdio dispatch")});
                    continue;
                }
            }
            auto &front = writes.front();
            front.checked = true;
            const auto count = std::min(qsizetype(16 * 1024), front.bytes.size() - front.offset);
            const auto written = process->write(front.bytes.constData() + front.offset, count);
            if (written < 0) { awaitExit(); return; }
            if (closing || ioPending || !process || !written) return;
            front.offset += written;
            writeBytes -= written;
            if (front.offset == front.bytes.size()) writes.removeFirst();
        }
    }
};
StdioTransport::StdioTransport(StdioOptions options, QObject *parent)
    : McpTransport(parent), d(std::make_shared<Private>(this, std::move(options)))
{
    d->frameTimer = new QTimer(this);
    d->frameTimer->setSingleShot(true);
    d->frameTimer->setTimerType(Qt::PreciseTimer);
    const auto weak = std::weak_ptr<Private>(d);
    connect(d->frameTimer,&QTimer::timeout,this,[weak] {
        if (auto self = weak.lock(); self && self->active && !self->closing && self->lines.pending())
            self->fail({Error::Timeout,QStringLiteral("MCP stdio frame stalled")});
    });
}
StdioTransport::~StdioTransport()
{
    auto self = d;
    self->owner.clear();
    self->shutdown();
}
void StdioTransport::open()
{
    auto self = d;
    if (self->process) {
        emit failed({Error::NotReady, QStringLiteral("Previous stdio child has not exited")}); return;
    }
    if (auto error = optionsError(self->options)) { emit failed(error); return; }
    self->closing = false;
    self->reported = false;
    self->active = false;
    self->ioPending = false;
    self->stderrTail.clear();
    self->lines = detail::JsonLines(self->options.limits.frameBytes);
    const auto epoch = ++self->generation;
    QProcessEnvironment environment;
    const auto system = QProcessEnvironment::systemEnvironment();
    qsizetype environmentBytes = 0;
    for (const auto &name : self->options.inheritEnvironment) {
        if (!system.contains(name)) continue;
        const auto value = system.value(name);
        environmentBytes += name.toUtf8().size() + value.toUtf8().size();
        if (environmentBytes > 64 * 1024) { emit failed({Error::LimitExceeded, QStringLiteral("Inherited environment budget exceeded")}); return; }
        environment.insert(name, value);
    }
    for (auto it = self->options.environment.begin(); it != self->options.environment.end(); ++it)
        environment.insert(it.key(), it.value());
    // No parent: destroying a QProcess while running waits synchronously.
    // Its finished connection retains only the cleanup state until deleteLater.
    auto child = new QProcess;
    self->process = child;
    child->setProcessChannelMode(QProcess::SeparateChannels);
    child->setProcessEnvironment(environment);
    child->setWorkingDirectory(self->options.workingDirectory);
    child->setProgram(self->options.program);
    child->setArguments(self->options.arguments);
    connect(child, &QProcess::started, child, [self, epoch] {
        if (self->generation != epoch || self->closing) return;
        self->active = true;
        if (self->owner) emit self->owner->opened();
    });
    connect(child, &QProcess::readyReadStandardOutput, child, [self] { self->readStdout(); });
    connect(child, &QProcess::readyReadStandardError, child, [self] { self->readStderr(); });
    connect(child, &QProcess::bytesWritten, child, [self](qint64) { self->pump(); });
    connect(child, &QProcess::errorOccurred, child, [self, child](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            self->fail({Error::ProcessError, QStringLiteral("Stdio child failed to start")});
            self->process.clear();
            child->deleteLater();
            if (self->owner) emit self->owner->closed();
        } else if (error == QProcess::WriteError || error == QProcess::ReadError) {
            self->awaitExit();
        } else if (error != QProcess::Crashed) {
            self->fail({Error::ProcessError, QStringLiteral("Stdio process error")});
        }
    });
    connect(child, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), child,
            [self, child](int, QProcess::ExitStatus) {
        self->finishChild(child);
    });
    if (auto application = QCoreApplication::instance())
        connect(application, &QCoreApplication::aboutToQuit, child, [child] {
            if (child->state() != QProcess::NotRunning) child->kill();
        });
    QTimer::singleShot(self->options.limits.openTimeoutMs, child, [self] {
        if (!self->active && !self->closing)
            self->fail({Error::Timeout, QStringLiteral("Stdio process start timed out")});
    });
    child->start();
}
void StdioTransport::send(const OutboundMessage &message)
{
    auto self = d;
    auto reject = [&](Error error) {
        if (message.id.isEmpty()) self->fail(error);
        else if (self->owner) emit self->owner->requestFailed(message.id, error);
    };
    if (self->ioPending && !self->closing) { reject({Error::Interrupted,QStringLiteral("Stdio pipe interrupted")}); return; }
    if (!self->active || self->closing) { reject({Error::NotReady, QStringLiteral("Stdio is not open")}); return; }
    if (auto error = detail::checkValue(message.object, self->options.limits, self->options.limits.outgoingBytes)) { reject(error); return; }
    auto bytes = QJsonDocument(message.object).toJson(QJsonDocument::Compact) + '\n';
    if (bytes.size() > self->options.limits.outgoingBytes
        || self->writes.size() >= self->options.limits.queued
        || bytes.size() > self->options.limits.queuedBytes - self->writeBytes - self->process->bytesToWrite()) {
        reject({Error::LimitExceeded, QStringLiteral("Stdio write queue exceeded")}); return;
    }
    self->writeBytes += bytes.size();
    self->writes.append({message.id, std::move(bytes), 0, message.beforeDispatch, false});
    self->pump();
}
void StdioTransport::finish(const QString &) {}
void StdioTransport::cancel(const QString &id)
{
    auto self = d;
    // An untouched frame can be withdrawn. A partially written frame must finish
    // to preserve framing; cancellation follows it on the same ordered channel.
    for (qsizetype i = self->writes.size(); i-- > 0;) {
        const auto &write = self->writes[i];
        if (write.id == id && write.offset == 0) {
            self->writeBytes -= write.bytes.size();
            self->writes.removeAt(i);
        }
    }
}
void StdioTransport::close() { auto self = d; self->shutdown(); }
QProcess *detail::StdioAccess::process(const StdioTransport &transport) { return transport.d->process; }
qint64 StdioTransport::processId() const { return d->process ? d->process->processId() : 0; }
QByteArray StdioTransport::stderrTail() const { return d->stderrTail; }
}
