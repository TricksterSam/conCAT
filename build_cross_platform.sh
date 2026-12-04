#!/bin/bash
# Cross-platform build script for Replacer
# Builds core, CLI tools, and plugins for Windows and macOS from Linux

set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_ROOT="${SCRIPT_DIR}/build_cross"
JUCE_DIR="${JUCE_DIR:-$HOME/src/JUCE}"
CLAP_EXT_DIR="${CLAP_EXT_DIR:-$HOME/src/clap-juce-extensions}"

# Colors for output
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
NC='\033[0m' # No Color

echo -e "${YELLOW}=== Replacer Cross-Platform Build ===${NC}"
echo "JUCE_DIR: $JUCE_DIR"
echo "CLAP_EXT_DIR: $CLAP_EXT_DIR"
echo "BUILD_ROOT: $BUILD_ROOT"
echo ""

# Check dependencies
echo -e "${YELLOW}Checking dependencies...${NC}"
command -v cmake &> /dev/null || { echo -e "${RED}ERROR: cmake not found${NC}"; exit 1; }
command -v make &> /dev/null || { echo -e "${RED}ERROR: make not found${NC}"; exit 1; }

if [ ! -d "$JUCE_DIR" ]; then
    echo -e "${RED}ERROR: JUCE not found at $JUCE_DIR${NC}"
    exit 1
fi

if [ ! -d "$CLAP_EXT_DIR" ]; then
    echo -e "${RED}ERROR: clap-juce-extensions not found at $CLAP_EXT_DIR${NC}"
    exit 1
fi

echo -e "${GREEN}✓ Dependencies OK${NC}"
echo ""

# =============================================================================
# PART 1: Build core + CLI for Linux (baseline for testing)
# =============================================================================
build_linux_native() {
    echo -e "${YELLOW}=== Building for Linux (native) ===${NC}"
    mkdir -p "$BUILD_ROOT/linux"
    cd "$BUILD_ROOT/linux"
    
    cmake -S "$SCRIPT_DIR" -B . \
        -DCMAKE_BUILD_TYPE=Release \
        -DREPLACER_BUILD_TOOLS=ON
    
    cmake --build . -j$(nproc)
    
    echo -e "${GREEN}✓ Linux build complete${NC}"
    echo "   CLI: $BUILD_ROOT/linux/replacer_cli"
    echo "   Tests: $BUILD_ROOT/linux/replacer_tests"
    echo ""
}

# =============================================================================
# PART 2: Cross-compile for Windows (MinGW-w64)
# =============================================================================
build_windows_cross() {
    echo -e "${YELLOW}=== Cross-compiling for Windows (MinGW-w64) ===${NC}"
    
    # Check for MinGW-w64
    if ! command -v x86_64-w64-mingw32-gcc &> /dev/null; then
        echo -e "${YELLOW}Installing MinGW-w64 cross-compiler...${NC}"
        sudo apt-get update && sudo apt-get install -y mingw-w64 || {
            echo -e "${RED}ERROR: Failed to install MinGW-w64${NC}"
            echo "Try: sudo apt-get install mingw-w64"
            return 1
        }
    fi
    
    mkdir -p "$BUILD_ROOT/windows"
    cd "$BUILD_ROOT/windows"
    
    # Create CMake toolchain for MinGW
    cat > toolchain-windows.cmake << 'EOF'
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER x86_64-w64-mingw32-gcc)
set(CMAKE_CXX_COMPILER x86_64-w64-mingw32-g++)
set(CMAKE_RC_COMPILER x86_64-w64-mingw32-windres)
set(CMAKE_FIND_ROOT_PATH /usr/x86_64-w64-mingw32)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -static-libgcc -static-libstdc++")
EOF

    cmake -S "$SCRIPT_DIR" -B . \
        -DCMAKE_TOOLCHAIN_FILE=./toolchain-windows.cmake \
        -DCMAKE_BUILD_TYPE=Release \
        -DREPLACER_BUILD_TOOLS=ON
    
    cmake --build . -j$(nproc)
    
    echo -e "${GREEN}✓ Windows build complete${NC}"
    echo "   CLI: $BUILD_ROOT/windows/replacer_cli.exe"
    echo "   Note: Plugin cross-compilation for Windows requires JUCE/MSVC support"
    echo ""
}

# =============================================================================
# PART 3: Cross-compile for macOS (Clang + macOS SDK)
# =============================================================================
build_macos_cross() {
    echo -e "${YELLOW}=== Cross-compiling for macOS ===${NC}"
    
    # Check for osxcross or Apple clang
    if ! command -v clang &> /dev/null; then
        echo -e "${RED}ERROR: clang not found. macOS cross-compilation requires osxcross setup.${NC}"
        echo ""
        echo -e "${YELLOW}To set up osxcross for macOS cross-compilation from Linux:${NC}"
        echo "  1. Download macOS SDK: https://github.com/phracker/MacOSX-SDKs"
        echo "  2. Install osxcross: https://github.com/tpoechtrager/osxcross"
        echo "  3. Set OSXCROSS_ROOT environment variable"
        echo ""
        return 1
    fi
    
    for arch in "x86_64" "arm64"; do
        echo -e "${YELLOW}Building for macOS $arch...${NC}"
        
        MACOS_BUILD="$BUILD_ROOT/macos-$arch"
        mkdir -p "$MACOS_BUILD"
        cd "$MACOS_BUILD"
        
        # Create CMake toolchain for macOS
        cat > toolchain-macos-${arch}.cmake << EOF
set(CMAKE_SYSTEM_NAME Darwin)
set(CMAKE_SYSTEM_PROCESSOR $arch)
set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)
set(CMAKE_OSX_ARCHITECTURES $arch)
set(CMAKE_OSX_DEPLOYMENT_TARGET 10.13)
EOF

        cmake -S "$SCRIPT_DIR" -B . \
            -DCMAKE_TOOLCHAIN_FILE=./toolchain-macos-${arch}.cmake \
            -DCMAKE_BUILD_TYPE=Release \
            -DREPLACER_BUILD_TOOLS=ON
        
        cmake --build . -j$(nproc)
        
        echo -e "${GREEN}✓ macOS $arch build complete${NC}"
        echo "   CLI: $MACOS_BUILD/replacer_cli"
    done
    echo ""
}

# =============================================================================
# PART 4: Plugin builds (more complex, may require native compilation)
# =============================================================================
build_plugins_info() {
    echo -e "${YELLOW}=== Plugin Build Information ===${NC}"
    echo ""
    echo -e "${YELLOW}VST3/CLAP Plugins (require JUCE):${NC}"
    echo "  Cross-compilation for plugins is complex and not recommended."
    echo "  For best results, build natively on target platforms:"
    echo ""
    echo -e "${GREEN}On macOS (for universal binary):${NC}"
    echo "  cmake -S plugin -B plugin/build -DJUCE_DIR=$JUCE_DIR -DCLAP_EXT_DIR=$CLAP_EXT_DIR"
    echo "  cmake --build plugin/build -j8 -DCMAKE_OSX_ARCHITECTURES='arm64;x86_64'"
    echo ""
    echo -e "${GREEN}On Windows with Visual Studio 2022:${NC}"
    echo "  cmake -S plugin -B plugin/build -DJUCE_DIR=$JUCE_DIR -DCLAP_EXT_DIR=$CLAP_EXT_DIR -G 'Visual Studio 17 2022'"
    echo "  cmake --build plugin/build --config Release -j8"
    echo ""
    echo -e "${YELLOW}VCV Rack Module:${NC}"
    echo "  Requires native Rack SDK for each platform:"
    echo "  cd rack && make RACK_DIR=/path/to/Rack-SDK-platform install"
    echo ""
}

# =============================================================================
# Main execution
# =============================================================================

# Parse arguments
BUILD_LINUX=${1:-"yes"}
BUILD_WINDOWS=${2:-"yes"}
BUILD_MACOS=${3:-"yes"}

if [ "$BUILD_LINUX" != "skip" ]; then
    build_linux_native || echo -e "${RED}✗ Linux build failed${NC}"
fi

if [ "$BUILD_WINDOWS" != "skip" ]; then
    build_windows_cross || echo -e "${YELLOW}! Windows cross-compilation skipped (MinGW not available)${NC}"
fi

if [ "$BUILD_MACOS" != "skip" ]; then
    build_macos_cross || echo -e "${YELLOW}! macOS cross-compilation skipped (osxcross not available)${NC}"
fi

build_plugins_info

echo ""
echo -e "${GREEN}=== Build Summary ===${NC}"
echo "Output directory: $BUILD_ROOT"
ls -la "$BUILD_ROOT" 2>/dev/null || echo "No builds completed"
