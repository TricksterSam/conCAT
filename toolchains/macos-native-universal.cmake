# CMake toolchain file for native macOS builds (Intel)
# Usage: cmake -DCMAKE_TOOLCHAIN_FILE=toolchain-macos-native.cmake ..

set(CMAKE_SYSTEM_NAME Darwin)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

# macOS deployment target (minimum supported macOS version)
set(CMAKE_OSX_DEPLOYMENT_TARGET 10.13 CACHE STRING "macOS deployment target")

# Single architecture (native build)
set(CMAKE_OSX_ARCHITECTURES "x86_64" CACHE STRING "macOS architectures")
