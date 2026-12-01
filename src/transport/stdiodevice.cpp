// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "stdiodevice.h"
#include <QSocketNotifier>
#include <cstring>
#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <cerrno>
#include <pthread.h>
#include <signal.h>
#endif
namespace a2ui::transport {
struct StdioDevice::State {
    int input = -1, output = -1, inputFlags = -1, outputFlags = -1;
    int inputSource = 0, outputSource = 1;
    int outputNoSigPipe = -1;
    QSocketNotifier *reader = nullptr, *writer = nullptr;
};
StdioDevice::StdioDevice(QObject *parent) : QIODevice(parent), d(std::make_unique<State>()) {}
StdioDevice::StdioDevice(int inputFd, int outputFd, QObject *parent) : StdioDevice(parent)
{
    d->inputSource = inputFd; d->outputSource = outputFd;
}
StdioDevice::~StdioDevice() { close(); }
bool StdioDevice::start()
{
#ifdef Q_OS_UNIX
    if (isOpen()) return true;
    d->input = ::dup(d->inputSource); d->output = ::dup(d->outputSource);
    if (d->input < 0 || d->output < 0) { close(); return false; }
    d->inputFlags = ::fcntl(d->input, F_GETFL); d->outputFlags = ::fcntl(d->output, F_GETFL);
#ifdef F_SETNOSIGPIPE
    d->outputNoSigPipe = ::fcntl(d->output, F_GETNOSIGPIPE);
    if (d->outputNoSigPipe < 0 || ::fcntl(d->output, F_SETNOSIGPIPE, 1) < 0) { close(); return false; }
#endif
    if (d->inputFlags < 0 || d->outputFlags < 0
        || ::fcntl(d->input, F_SETFL, d->inputFlags | O_NONBLOCK) < 0
        || ::fcntl(d->output, F_SETFL, d->outputFlags | O_NONBLOCK) < 0) { close(); return false; }
    open(QIODevice::ReadWrite | QIODevice::Unbuffered);
    d->reader = new QSocketNotifier(d->input, QSocketNotifier::Read, this);
    d->writer = new QSocketNotifier(d->output, QSocketNotifier::Write, this);
    d->writer->setEnabled(false);
    connect(d->reader, &QSocketNotifier::activated, this, [this] {
        char byte;
        int available = 0;
        ::ioctl(d->input, FIONREAD, &available);
        if (available > 0) emit readyRead();
        else {
            // A zero-byte read cannot distinguish EAGAIN and EOF. Probe one byte.
            const auto n = ::read(d->input, &byte, 1);
            if (n > 0) { ungetChar(byte); emit readyRead(); }
            else if (n == 0 || (errno != EAGAIN && errno != EINTR)) {
                d->reader->setEnabled(false); emit readChannelFinished();
            }
        }
    });
    connect(d->writer, &QSocketNotifier::activated, this, [this] {
        d->writer->setEnabled(false); emit bytesWritten(0);
    });
    return true;
#else
    setErrorString(QStringLiteral("Stdio transport requires Unix")); return false;
#endif
}
qint64 StdioDevice::bytesAvailable() const
{
    int available = 0;
#ifdef Q_OS_UNIX
    if (d->input >= 0) ::ioctl(d->input, FIONREAD, &available);
#endif
    return qMax(0, available) + QIODevice::bytesAvailable();
}
qint64 StdioDevice::readData(char *buffer, qint64 count)
{
#ifdef Q_OS_UNIX
    const auto n = ::read(d->input, buffer, size_t(count));
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
    return n;
#else
    Q_UNUSED(buffer); Q_UNUSED(count); return -1;
#endif
}
qint64 StdioDevice::writeData(const char *buffer, qint64 count)
{
#ifdef Q_OS_UNIX
    // A closed consumer is an I/O error, not a process-wide SIGPIPE crash.
    // Block on this thread only, consume a newly generated pending signal,
    // then restore the host's mask and disposition unchanged.
    sigset_t blocked, previous, pending;
    (void)sigemptyset(&blocked); (void)sigaddset(&blocked, SIGPIPE);
    const bool masked = ::pthread_sigmask(SIG_BLOCK, &blocked, &previous) == 0;
    ::sigpending(&pending);
    const bool alreadyPending = sigismember(&pending, SIGPIPE);
    const auto n = ::write(d->output, buffer, size_t(count));
    const int writeError = errno;
    if (masked) {
        ::sigpending(&pending);
        if (n < 0 && writeError == EPIPE && !alreadyPending && sigismember(&pending, SIGPIPE)) {
            int signal = 0; ::sigwait(&blocked, &signal);
        }
        ::pthread_sigmask(SIG_SETMASK, &previous, nullptr);
    }
    errno = writeError;
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) { d->writer->setEnabled(true); return 0; }
    return n;
#else
    Q_UNUSED(buffer); Q_UNUSED(count); return -1;
#endif
}
void StdioDevice::close()
{
    delete d->reader; d->reader = nullptr;
    delete d->writer; d->writer = nullptr;
#ifdef Q_OS_UNIX
    if (d->input >= 0) { if (d->inputFlags >= 0) ::fcntl(d->input, F_SETFL, d->inputFlags); ::close(d->input); }
    if (d->output >= 0) {
        if (d->outputFlags >= 0) ::fcntl(d->output, F_SETFL, d->outputFlags);
#ifdef F_SETNOSIGPIPE
        if (d->outputNoSigPipe >= 0) ::fcntl(d->output, F_SETNOSIGPIPE, d->outputNoSigPipe);
#endif
        ::close(d->output);
    }
#endif
    d->input = d->output = -1;
    if (isOpen()) QIODevice::close();
}
}
