#!/bin/sh
# Builds and runs the headless Rack module test (no Rack GUI needed). Run `make` in rack/ first.
set -e
cd "$(dirname "$0")/.."
RACK_DIR=${RACK_DIR:-$HOME/src/Rack-SDK}
CORE=$(cd .. && pwd)
mkdir -p build
g++ -std=c++17 -O1 -g -fPIC -DARCH_LIN -fno-gnu-unique \
    -I"$RACK_DIR/include" -I"$RACK_DIR/dep/include" -I"$CORE/core/include" -Isrc \
    test/harness.cpp build-core/libreplacer_core.a build-core/libpffft.a \
    -L"$RACK_DIR" -lRack -Wl,-rpath,"$RACK_DIR" -pthread -o build/harness
./build/harness
