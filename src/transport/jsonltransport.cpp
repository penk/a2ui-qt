// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "jsonltransport.h"
#include <QJsonDocument>
#include <QThread>
#include <QTimer>

namespace a2ui::transport {
JsonlTransport::JsonlTransport(QIODevice *input, QIODevice *output, Limits limits, QObject *parent)
    : Transport(parent), m_input(input), m_output(output), m_limits(limits) {}
JsonlTransport::~JsonlTransport() { close(); }
bool JsonlTransport::start()
{
    Q_ASSERT(thread() == QThread::currentThread());
    if (m_open) return true;
    if (!m_input || !m_output || !m_input->isReadable() || !m_output->isWritable()
        || m_limits.maxFrameBytes <= 0 || m_limits.maxPendingBytes <= 0) {
        emit diagnostic(QStringLiteral("Invalid JSONL endpoints or limits"));
        return false;
    }
    Q_ASSERT(m_input->thread() == thread() && m_output->thread() == thread());
    m_open = true;
    connect(m_input, &QIODevice::readyRead, this, &JsonlTransport::read);
    connect(m_input, &QIODevice::readChannelFinished, this, &JsonlTransport::finishInput);
    connect(m_input, &QIODevice::aboutToClose, this, &JsonlTransport::finishInput);
    connect(m_input, &QObject::destroyed, this, &JsonlTransport::close);
    if (m_input != m_output) connect(m_output, &QObject::destroyed, this, &JsonlTransport::close);
    connect(m_output, &QIODevice::bytesWritten, this, &JsonlTransport::flush);
    QPointer<JsonlTransport> guard(this);
    emit connected();
    if (guard && m_open) QTimer::singleShot(0, this, &JsonlTransport::read);
    return guard && m_open;
}
qint64 JsonlTransport::pendingBytes() const { return m_out.size() + (m_output ? m_output->bytesToWrite() : 0); }
bool JsonlTransport::send(const QJsonObject &object)
{
    Q_ASSERT(thread() == QThread::currentThread());
    if (!m_open || !m_output) return false;
    auto bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (bytes.size() > m_limits.maxFrameBytes || pendingBytes() + bytes.size() + 1 > m_limits.maxPendingBytes) {
        emit diagnostic(QStringLiteral("JSONL output limit exceeded")); return false;
    }
    m_out += bytes; m_out += '\n';
    QPointer<JsonlTransport> guard(this);
    flush();
    return guard && m_open;
}
void JsonlTransport::flush()
{
    if (!m_open || m_flushing || !m_output) return;
    m_flushing = true;
    QPointer<JsonlTransport> guard(this);
    while (m_open && m_output && !m_out.isEmpty()) {
        const auto count = m_output->write(m_out.constData(), m_out.size());
        if (!guard) return;
        if (count < 0) {
            m_flushing = false;
            emit diagnostic(QStringLiteral("JSONL write failed"));
            if (guard) close();
            return;
        }
        if (count == 0) break;
        m_out.remove(0, count);
    }
    m_flushing = false;
    if (m_open && pendingBytes() == 0) emit drained();
}
void JsonlTransport::read()
{
    if (!m_open || m_reading || !m_input) return;
    m_reading = true;
    QPointer<JsonlTransport> guard(this);
    constexpr int framesPerTurn = 64;
    constexpr qsizetype bytesPerTurn = 64 * 1024;
    int frames = 0;
    qsizetype consumed = 0;
    while (m_open && m_input && frames < framesPerTurn && consumed < bytesPerTurn) {
        if (m_chunkOffset == m_chunk.size()) {
            m_chunk = m_input->read(qMin<qint64>(16 * 1024, m_input->bytesAvailable()));
            m_chunkOffset = 0;
            if (m_chunk.isEmpty()) break;
        }
        const char byte = m_chunk[m_chunkOffset++];
        ++consumed;
        if (byte == '\n') {
            ++frames;
            auto line = std::exchange(m_in, {});
            if (!line.trimmed().isEmpty()) decode(line);
            if (!guard) return;
        } else {
            m_in += byte;
            if (m_in.size() > m_limits.maxFrameBytes) {
                m_reading = false;
                emit diagnostic(QStringLiteral("JSONL input frame limit exceeded"));
                if (guard) close();
                return;
            }
        }
    }
    m_reading = false;
    if (!m_open) return;
    const bool pending = m_chunkOffset < m_chunk.size() || (m_input && m_input->bytesAvailable() > 0);
    if (pending && !m_resumeScheduled) {
        m_resumeScheduled = true;
        QTimer::singleShot(0, this, [this] {
            m_resumeScheduled = false;
            read();
        });
    } else if (!pending && m_eof) {
        if (!m_in.isEmpty()) emit diagnostic(QStringLiteral("Unterminated JSONL frame at EOF"));
        if (guard) close();
    }
}
void JsonlTransport::finishInput()
{
    if (!m_open) return;
    m_eof = true;
    read();
}
void JsonlTransport::close()
{
    if (!m_open) return;
    m_open = false;
    if (m_input) disconnect(m_input, nullptr, this, nullptr);
    if (m_output) disconnect(m_output, nullptr, this, nullptr);
    m_in.clear();
    m_out.clear();
    m_chunk.clear();
    m_chunkOffset = 0;
    m_eof = false;
    emit disconnected();
}
}
