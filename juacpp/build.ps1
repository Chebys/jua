# Build script for the Jua C++ implementation.
# Produces ../build/jua.exe - a single host:
#   jua <module>   run one module (exit code 0/1/2)
#   jua            REPL
# Usage:
#   pwsh ./build.ps1            development build: -g, debugger-friendly, ~16 MB
#   pwsh ./build.ps1 -Release   release build: -O2 -s, stripped, ~0.8 MB
# NOTE: keep this file ASCII-only; Windows PowerShell 5.1 reads BOM-less files as ANSI.
param([switch]$Release)

$ErrorActionPreference = 'Stop'

$sources = @(
    'debug.cpp', 'value.cpp', 'gc.cpp', 'parser.cpp',
    'program.cpp', 'vm.cpp', 'm-math.cpp', 'm-json.cpp', 'm-date.cpp', 'm-regex.cpp', 'm-fs.cpp', 'main.cpp'
)
$target = '../build/jua.exe'

New-Item -ItemType Directory -Force -Path '../build' | Out-Null
# g++ writes warnings to stderr; PowerShell turns them into error records and
# $ErrorActionPreference='Stop' would abort the script. Relax it, keep the exit code.
# -Wall -Wextra stay on: the default warning level once hid an uninitialized pointer.
$flags = @('-std=c++20', '-Wall', '-Wextra', '-I./include')
# Debug info is the bulk of the artifact: -g keeps ~11 MB of DWARF on top of ~1.3 MB of code.
if ($Release) { $flags += @('-O2', '-s') } else { $flags += @('-g') }
$old = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& g++ @flags @sources -o $target
$code = $LASTEXITCODE
$ErrorActionPreference = $old
if ($code -ne 0) { throw 'build failed' }
if ($Release) { "built $target (release)" } else { "built $target (debug)" }
