# CMake toolchain file for cross-compiling for macOS with osxcross
# Usage: cmake -DCMAKE_TOOLCHAIN_FILE=toolchain-macos-osxcross.cmake ..
# Requires: OSXCROSS_ROOT environment variable set

set(CMAKE_SYSTEM_NAME Darwin)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

# osxcross clang compilers
# Note: osxcross provides o64-clang and o64-clang++
# If not in PATH, set absolute paths here
set(CMAKE_C_COMPILER o64-clang)
set(CMAKE_CXX_COMPILER o64-clang++)
set(CMAKE_AR o64-llvm-ar)
set(CMAKE_RANLIB o64-llvm-ranlib)

# macOS deployment target (minimum supported macOS version)
set(CMAKE_OSX_DEPLOYMENT_TARGET 10.13 CACHE STRING "macOS deployment target")

# Architecture(s) - set to 'arm64;x86_64' for universal binary
set(CMAKE_OSX_ARCHITECTURES "x86_64" CACHE STRING "macOS architectures")

# Skip CMake's compiler test to speed up configuration
set(CMAKE_CXX_COMPILER_WORKS TRUE)
set(CMAKE_C_COMPILER_WORKS TRUE)

# Find root path for osxcross
if(DEFINED ENV{OSXCROSS_ROOT})
    set(CMAKE_FIND_ROOT_PATH $ENV{OSXCROSS_ROOT})
else()
    message(WARNING "OSXCROSS_ROOT not set. Set it with: export OSXCROSS_ROOT=/path/to/osxcross")
endif()

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
