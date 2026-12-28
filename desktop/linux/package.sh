#!/bin/sh
# Builds build/phonepen and build/phonepen_<version>_<amd64 or arm64>.deb
set -e
cd "$(dirname "$0")/../.."
cmake -S desktop -B build
cmake --build build --parallel
build/phonepen --selfcheck
(cd build && cpack)
