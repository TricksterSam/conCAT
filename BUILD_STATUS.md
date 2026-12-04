# Replacer Build Status & Next Steps

## ✅ What's Completed

### Linux Build (Working)
- **Status:** ✅ **Successfully built**
- **Location:** `build_test/`
- **Binaries:**
  - `replacer_cli` - Command-line tool for analysis, rendering, and benchmarking
  - `replacer_tests` - Unit tests
  - `libreplacer_core.a` - Core library

**Test it:**
```bash
cd build_test
./replacer_cli                              # Show usage
./replacer_tests                            # Run tests
./replacer_cli scan ~/Music/Samples         # Check a folder
```

---

## 🎯 Next Steps for Windows & macOS

### Quick Answer: Yes, You Can Build for Windows and macOS

**However:** Native compilation on the target platform is **strongly recommended** because:
- ✅ Cleaner build experience
- ✅ No cross-compiler issues
- ✅ Better plugin support (VST3/CLAP)
- ✅ Proper threading support

### Recommended Approach

#### 1. **For macOS** (If you have or can access a Mac)

```bash
# On a Mac with Xcode installed:
mkdir -p build_macos && cd build_macos

cmake -S .. -B . \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES='arm64;x86_64' \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=10.13 \
  -DREPLACER_BUILD_TOOLS=ON

cmake --build . -j$(sysctl -n hw.ncpu)

# Results: Universal binary for Intel + Apple Silicon Macs
```

#### 2. **For Windows** (If you have or can access Windows)

```bash
# On Windows with Visual Studio 2022 installed:
mkdir build_windows && cd build_windows

cmake -S .. -B . `
  -DCMAKE_BUILD_TYPE=Release `
  -DREPLACER_BUILD_TOOLS=ON `
  -G "Visual Studio 17 2022"

cmake --build . --config Release -j8

# Results: Windows x64 executable
```

#### 3. **For VST3/CLAP Plugins**

Same commands as above, but build the `plugin/` subdirectory with JUCE paths:

**macOS:**
```bash
mkdir -p plugin/build && cd plugin/build

cmake -S ../.. -B . \
  -DJUCE_DIR=$HOME/src/JUCE \
  -DCLAP_EXT_DIR=$HOME/src/clap-juce-extensions \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES='arm64;x86_64'

cmake --build . -j8

# Output: 
#   Replacer.vst3  (Universal VST3 plugin)
#   Replacer.clap  (Universal CLAP plugin)
#   Replacer.app   (Standalone app)
```

**Windows:**
```bash
mkdir plugin\build && cd plugin\build

cmake -S ../.. -B . `
  -DJUCE_DIR=C:\path\to\JUCE `
  -DCLAP_EXT_DIR=C:\path\to\clap-juce-extensions `
  -DCMAKE_BUILD_TYPE=Release `
  -G "Visual Studio 17 2022"

cmake --build . --config Release -j8

# Output: Windows VST3/CLAP plugins and standalone
```

---

## ⚠️ Why Not Cross-Compile from Linux?

**Problem:** Replacer uses C++17 threading (`std::mutex`, `std::condition_variable`)

**MinGW-w64 (Linux → Windows):**
- ❌ Problematic std::mutex support
- ❌ No GUI framework support (for plugins)
- ✅ Works for simple C code, but not C++17 threading

**osxcross (Linux → macOS):**
- ⚠️ Complex 1-2 hour setup required
- ⚠️ Requires 5-10 GB macOS SDK download
- ✅ Theoretically possible but not recommended

**Better option:** Native builds on target platform

---

## Project Layout

```
Replacer/
├── core/              # C++17 audio synthesis core library
├── cli/               # Command-line tool (scan, analyze, render, bench)
├── plugin/            # JUCE VST3/CLAP plugin
├── rack/              # VCV Rack module
├── tests/             # Unit tests
├── build_test/        # ✅ Linux native build (working)
├── build_cross_platform.sh  # Script for building on multiple platforms
├── CROSS_PLATFORM_BUILD.md  # Detailed build guide
└── build-reference.sh       # Quick reference for build commands
```

---

## Files Created for You

1. **[CROSS_PLATFORM_BUILD.md](CROSS_PLATFORM_BUILD.md)** - Comprehensive build guide with:
   - macOS universal binary instructions
   - Windows Visual Studio 2022 commands
   - Detailed plugin build steps
   - Troubleshooting tips

2. **[build-reference.sh](build-reference.sh)** - Quick reference script showing build commands for all platforms

3. **[toolchains/](toolchains/)** - CMake toolchain files:
   - `windows-mingw.cmake` - Windows cross-compilation (Linux → Windows)
   - `macos-osxcross.cmake` - macOS cross-compilation (Linux → macOS)

4. **[build_cross_platform.sh](build_cross_platform.sh)** - Automated cross-compilation script (use if you have osxcross or MinGW set up)

---

## Summary

| Platform | Status | Recommendation | Effort |
|----------|--------|-----------------|--------|
| **Linux** | ✅ Working | Use `build_test/replacer_cli` | Done ✓ |
| **macOS** | 📋 Ready | Build natively on a Mac | Easy (2-5 min) |
| **Windows** | 📋 Ready | Build natively on Windows | Easy (2-5 min) |
| **VST3/CLAP** | 📋 Ready | Build natively on target platform | Medium (10-20 min) |
| **VCV Rack** | 📋 Ready | Build natively with Rack SDK | Hard (1-2 hours) |

---

## Questions?

- **For macOS:** See [CROSS_PLATFORM_BUILD.md](CROSS_PLATFORM_BUILD.md) → "macOS (Recommended: Build Natively on a Mac)"
- **For Windows:** See [CROSS_PLATFORM_BUILD.md](CROSS_PLATFORM_BUILD.md) → "Windows (Recommended: Build Natively on Windows)"
- **For cross-compilation:** See [CROSS_PLATFORM_BUILD.md](CROSS_PLATFORM_BUILD.md) → "⚠️ Cross-Compilation from Linux (Not Recommended)"

The Linux build is complete and working. For Windows and macOS, follow the commands in [CROSS_PLATFORM_BUILD.md](CROSS_PLATFORM_BUILD.md) or run:

```bash
./build-reference.sh
```
