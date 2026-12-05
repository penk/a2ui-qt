// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <QDir>
#include <QFile>
#include <QProcess>

// Both TLS suites trust the same CA layout. Only the SAN differs between the
// valid server and hostname-mismatch certificates; both permit server auth.
inline bool createMcpTlsFixture(const QString &directory)
{
    const auto run = [&](const QStringList &arguments) {
        QProcess process;
        process.setWorkingDirectory(directory);
        process.start(QStringLiteral("openssl"),arguments);
        return process.waitForFinished(60000) && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
    };
    if (!run({QStringLiteral("req"),QStringLiteral("-x509"),QStringLiteral("-newkey"),QStringLiteral("rsa:2048"),QStringLiteral("-nodes"),QStringLiteral("-keyout"),QStringLiteral("ca.key"),QStringLiteral("-out"),QStringLiteral("ca.pem"),QStringLiteral("-days"),QStringLiteral("1"),QStringLiteral("-subj"),QStringLiteral("/CN=MCP Test CA")})) return false;
    if (!run({QStringLiteral("req"),QStringLiteral("-newkey"),QStringLiteral("rsa:2048"),QStringLiteral("-nodes"),QStringLiteral("-keyout"),QStringLiteral("server.key"),QStringLiteral("-out"),QStringLiteral("server.csr"),QStringLiteral("-subj"),QStringLiteral("/CN=localhost")})) return false;
    for (bool mismatch : {false,true}) {
        const auto name = mismatch ? QStringLiteral("mismatch") : QStringLiteral("server");
        const auto extensions = name+QStringLiteral(".extensions");
        QFile file(QDir(directory).filePath(extensions));
        const QByteArray bytes = (mismatch ? QByteArray("subjectAltName=DNS:other.test\n") : QByteArray("subjectAltName=DNS:localhost,IP:127.0.0.1\n"))
            + "extendedKeyUsage=serverAuth\n";
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.flush()) return false;
        file.close();
        if (!run({QStringLiteral("x509"),QStringLiteral("-req"),QStringLiteral("-in"),QStringLiteral("server.csr"),QStringLiteral("-CA"),QStringLiteral("ca.pem"),QStringLiteral("-CAkey"),QStringLiteral("ca.key"),QStringLiteral("-CAcreateserial"),QStringLiteral("-out"),name+QStringLiteral(".pem"),QStringLiteral("-days"),QStringLiteral("1"),QStringLiteral("-extfile"),extensions})) return false;
    }
    return run({QStringLiteral("verify"),QStringLiteral("-CAfile"),QStringLiteral("ca.pem"),QStringLiteral("-purpose"),QStringLiteral("sslserver"),QStringLiteral("server.pem"),QStringLiteral("mismatch.pem")});
}
