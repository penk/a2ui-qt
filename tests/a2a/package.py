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
    run('cmake', '--install', args.build, '--prefix', prefix)
    headers = list(prefix.rglob('*.h'))
    for private in ('peerlifetime.h', 'invocationticket.h', 'processoraccess.h', 'codec.h'):
        if any(header.name == private for header in headers):
            raise RuntimeError(f'Internal header installed: {private}')
    (work / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.24)
project(A2aConsumer LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
find_package(A2ui REQUIRED COMPONENTS Core OPTIONAL_COMPONENTS A2a)
if(NOT A2ui_A2a_FOUND STREQUAL EXPECT_A2A)
    message(FATAL_ERROR "Incorrect A2a availability")
endif()
if(TARGET Qt6::Network OR TARGET Qt6::Gui OR TARGET Qt6::Quick)
    message(FATAL_ERROR "Headless discovery loaded another Qt module")
endif()
if(A2ui_A2a_FOUND)
    add_executable(consumer main.cpp)
    target_link_libraries(consumer PRIVATE A2ui::A2a)
endif()
''')
    (work / 'main.cpp').write_text('#include <QCoreApplication>\nint main(int argc, char **argv) { QCoreApplication app(argc, argv); return 0; }\n')
    build = work / 'consumer'
    run('cmake', '-S', work, '-B', build, '-G', 'Ninja',
        f'-DCMAKE_PREFIX_PATH={prefix}', f'-DEXPECT_A2A={"TRUE" if enabled else "FALSE"}',
        '-DCMAKE_DISABLE_FIND_PACKAGE_Qt6Network=ON')
    if enabled:
        run('cmake', '--build', build, '-j4')
        run(build / 'consumer')
    (work / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.24)
project(A2aRequired LANGUAGES CXX)
find_package(A2ui REQUIRED COMPONENTS A2a)
''')
    run('cmake', '-S', work, '-B', work / 'required', '-G', 'Ninja',
        f'-DCMAKE_PREFIX_PATH={prefix}', success=enabled)
print('PASS: A2a availability, internal headers and Qt Core dependency closure')
