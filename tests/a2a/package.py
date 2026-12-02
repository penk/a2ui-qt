# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

"""Check optional A2A discovery and its headless dependency closure."""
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


with tempfile.TemporaryDirectory(prefix='a2ui-a2a-package-') as directory:
    work = Path(directory)
    prefix = work / 'sdk'
    common = ['-G', 'Ninja', f'-DQt6_DIR={args.qt_dir}', f'-DCMAKE_PREFIX_PATH={prefix}']
    run('cmake', '--install', args.build, '--prefix', prefix)
    headers = list(prefix.rglob('*.h'))
    for private in ('peerlifetime.h', 'invocationticket.h', 'processoraccess.h', 'codec.h'):
        if any(header.name == private for header in headers):
            raise RuntimeError(f'Internal header installed: {private}')
    (work / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.24)
project(A2aConsumer LANGUAGES CXX)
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
project(A2aOptional LANGUAGES CXX)
find_package(A2ui REQUIRED COMPONENTS Core OPTIONAL_COMPONENTS A2a)
if(NOT A2ui_A2a_FOUND STREQUAL EXPECT_A2A)
    message(FATAL_ERROR "Incorrect optional A2a availability")
endif()
if(TARGET Qt6::Gui OR TARGET Qt6::Quick)
    message(FATAL_ERROR "A2a discovery loaded a GUI module")
endif()
''')
    run('cmake', '-S', work, '-B', work / 'optional', *common,
        f'-DEXPECT_A2A={"TRUE" if enabled else "FALSE"}')
    if enabled:
        (work / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.24)
project(A2aConsumer LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
find_package(A2ui REQUIRED COMPONENTS A2a)
add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE A2ui::A2a)
''')
        (work / 'main.cpp').write_text('''#include <QCoreApplication>
#include <a2a/a2asession.h>
#include <core/processing/messageprocessor.h>
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    a2ui::MessageProcessor processor;
    a2ui::a2a::Options options;
    options.cardUrl = QUrl(QStringLiteral("https://example.test/.well-known/agent-card.json"));
    a2ui::a2a::A2aSession session(processor, options);
    session.close();
    return session.state() == a2ui::a2a::A2aSession::Closed ? 0 : 1;
}
''')
        run('cmake', '-S', work, '-B', work / 'a2a-consumer', *common)
        run('cmake', '--build', work / 'a2a-consumer', '-j4')
        run(work / 'a2a-consumer' / 'consumer')
    (work / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.24)
project(A2aRequired LANGUAGES CXX)
find_package(A2ui REQUIRED COMPONENTS A2a)
''')
    run('cmake', '-S', work, '-B', work / 'required', *common, success=enabled)
print('PASS: A2a availability, internal headers and Qt Core dependency closure')
