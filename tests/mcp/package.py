# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

"""Check optional MCP discovery and its headless dependency closure."""
import argparse
from pathlib import Path
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument('--build', required=True)
parser.add_argument('--enabled', required=True)
parser.add_argument('--qt-dir', required=True)
args = parser.parse_args()
enabled = args.enabled == 'ON'


def run(*command, success=True):
    print('+', *map(str, command), flush=True)
    result = subprocess.run(list(map(str, command)), stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True)
    print(result.stdout, end='', flush=True)
    if (result.returncode == 0) != success:
        raise RuntimeError(f'Unexpected exit {result.returncode}')


with tempfile.TemporaryDirectory(prefix='a2ui-mcp-package-') as directory:
    work = Path(directory)
    prefix = work / 'sdk'
    common = ['-G', 'Ninja', f'-DQt6_DIR={args.qt_dir}', f'-DCMAKE_PREFIX_PATH={prefix}']
    run('cmake', '--install', args.build, '--prefix', prefix)
    headers = list(prefix.rglob('*.h'))
    for private in ('peerlifetime.h', 'invocationticket.h', 'processoraccess.h', 'codec.h', 'ledger.h', 'framing.h', 'stdioaccess.h', 'sse.h', 'nativefunctions.h', 'bindingaccess.h', 'jmespath.h'):
        if any(header.name == private for header in headers):
            raise RuntimeError(f'Internal header installed: {private}')
    (work / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.24)
project(McpConsumer LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
find_package(A2ui REQUIRED COMPONENTS Core)
if(TARGET Qt6::Network OR TARGET Qt6::Gui OR TARGET Qt6::Quick)
    message(FATAL_ERROR "Headless discovery loaded another Qt module")
endif()

''')
    (work / 'main.cpp').write_text('#include <QCoreApplication>\nint main(int argc, char **argv) { QCoreApplication app(argc, argv); return 0; }\n')
    build = work / 'consumer'
    run('cmake', '-S', work, '-B', build, *common,
        '-DCMAKE_DISABLE_FIND_PACKAGE_Qt6Network=ON')
    (work / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.24)
project(McpOptional LANGUAGES CXX)
find_package(A2ui REQUIRED COMPONENTS Core OPTIONAL_COMPONENTS Mcp)
if(NOT A2ui_Mcp_FOUND STREQUAL EXPECT_MCP)
    message(FATAL_ERROR "Incorrect optional Mcp availability")
endif()
if(TARGET Qt6::Gui OR TARGET Qt6::Quick)
    message(FATAL_ERROR "Mcp discovery loaded a GUI module")
endif()
''')
    run('cmake', '-S', work, '-B', work / 'optional', *common,
        f'-DEXPECT_MCP={"TRUE" if enabled else "FALSE"}')
    if enabled:
        (work / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.24)
project(McpConsumer LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
find_package(A2ui REQUIRED COMPONENTS Core Mcp)
if(TARGET Qt6::Gui OR TARGET Qt6::Quick)
    message(FATAL_ERROR "Mcp consumer loaded a GUI module")
endif()
add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE A2ui::Core A2ui::Mcp)
''')
        (work / 'main.cpp').write_text('''#include <QCoreApplication>
#include <mcp/mcpclient.h>
#include <mcp/mcpuibinding.h>
#include <mcp/stdiotransport.h>
#include <mcp/httptransport.h>
#include <QJsonDocument>
class Transport : public a2ui::mcp::McpTransport {
public:
    Kind kind() const override { return Custom; }
    void open() override { emit opened(); }
    void send(const a2ui::mcp::OutboundMessage &message) override {
        QJsonObject result{{QStringLiteral("supportedVersions"),QJsonArray{QStringLiteral("2026-07-28")}},
            {QStringLiteral("capabilities"),QJsonObject{}},{QStringLiteral("ttlMs"),0},
            {QStringLiteral("cacheScope"),QStringLiteral("private")},{QStringLiteral("resultType"),QStringLiteral("complete")}};
        emit received(QJsonDocument(QJsonObject{{QStringLiteral("jsonrpc"),QStringLiteral("2.0")},
            {QStringLiteral("id"),message.id},{QStringLiteral("result"),result}}).toJson(),{});
    }
    void finish(const QString &) override {}
    void cancel(const QString &) override {}
    void close() override {}
};
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    a2ui::mcp::McpClient client(std::make_unique<Transport>());
    client.open();
    if (client.state() != a2ui::mcp::McpClient::Ready) return 2;
    a2ui::mcp::StdioTransport process(a2ui::mcp::StdioOptions{});
    a2ui::mcp::HttpTransport http(a2ui::mcp::HttpOptions{});
    a2ui::mcp::HttpOptions legacyOptions;
    legacyOptions.mode = a2ui::mcp::HttpOptions::LegacySse;
    a2ui::mcp::HttpTransport legacy(legacyOptions);
    if (legacy.kind() != a2ui::mcp::McpTransport::LegacySse) return 3;
    a2ui::MessageProcessor processor;
    a2ui::mcp::McpUiBinding binding(processor);
    processor.addCatalog(binding.createCatalog());
    const auto published = binding.createPublishedCatalog();
    if (published.api().functions().size() != 5 || !published.api().components().contains(QStringLiteral("McpApp"))) return 4;
    processor.addCatalog(published);
    binding.addClient(QStringLiteral("peer"),client);
    binding.close();
    client.close();
    return client.state() == a2ui::mcp::McpClient::Closed ? 0 : 1;
}
''')
        run('cmake', '-S', work, '-B', work / 'mcp-consumer', *common)
        run('cmake', '--build', work / 'mcp-consumer', '-j3')
        run(work / 'mcp-consumer' / 'consumer')
    (work / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.24)
project(McpRequired LANGUAGES CXX)
find_package(A2ui REQUIRED COMPONENTS Mcp)
''')
    run('cmake', '-S', work, '-B', work / 'required', *common, success=enabled)
print('PASS: Mcp availability, internal headers and Qt Core dependency closure')
