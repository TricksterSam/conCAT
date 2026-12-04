# Building Replacer for Windows & macOS

This guide explains how to compile Replacer for Windows and macOS. Since Replacer uses C++17 threading (`std::mutex`, `std::condition_variable`), **native compilation on target platforms is strongly recommended**.

---

## ✅ Quick Reference: What Works Best

| Target | Type | Recommended Method | Difficulty |
|--------|------|-------------------|-----------|
| **Linux** | CLI + Core | Native on Linux ✅ | ⭐ Easy |
| **Windows** | CLI + Core | Native Visual Studio on Windows | ⭐⭐ Medium |
| **Windows** | VST3/CLAP Plugin | Native MSVC on Windows | ⭐⭐ Medium |
| **macOS** | CLI + Core | Native Clang on Mac | ⭐⭐ Medium |
| **macOS** | VST3/CLAP Plugin (Universal) | Native Xcode on Mac | ⭐⭐ Medium |
| **VCV Rack** | All Platforms | Native Rack SDK | ⭐⭐⭐ Hard |

---

## Linux (Already Working ✅)

Your Linux build is already complete and working perfectly!

```bash
cd build_test
./replacer_cli analyze ~/Music/samples output.rdb
./replacer_cli render output.rdb input.wav output.wav
./replacer_tests
```

---

## macOS (Recommended: Build Natively on a Mac)

### Option 1: Universal Binary (Intel + Apple Silicon) - Recommended

On a Mac with Xcode and JUCE installed:

```bash
# Clone/download Replacer on your Mac
git clone https://github.com/[your-repo]/Replacer
cd Replacer

# Build universal binary (arm64 + x86_64)
mkdir -p build_macos && cd build_macos

cmake -S .. -B . \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES='arm64;x86_64' \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=10.13 \
  -DREPLACER_BUILD_TOOLS=ON

cmake --build . -j$(sysctl -n hw.ncpu)

# Results:
# build_macos/replacer_cli           (universal binary)
# build_macos/replacer_tests         (universal binary)
# build_macos/libreplacer_core.a     (universal library)
```

### Option 2: VST3/CLAP Plugin (Recommended)

On macOS with Xcode + JUCE:

```bash
mkdir -p plugin/build && cd plugin/build

cmake -S ../.. -B . \
  -DJUCE_DIR=$HOME/src/JUCE \
  -DCLAP_EXT_DIR=$HOME/src/clap-juce-extensions \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES='arm64;x86_64' \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=10.13

cmake --build . -j8

# Results:
# plugin/build/Replacer_artefacts/Release/VST3/Replacer.vst3
# plugin/build/Replacer_artefacts/Release/CLAP/Replacer.clap
# plugin/build/Replacer_artefacts/Release/Standalone/Replacer.app

# Install:
cp -r Replacer_artefacts/Release/VST3/Replacer.vst3 ~/.vst3/
cp Replacer_artefacts/Release/CLAP/Replacer.clap ~/.clap/
```

### Option 3: VCV Rack Module (If Desired)

On macOS with Rack SDK:

```bash
cd rack
make RACK_DIR=/path/to/Rack-SDK-mac-arm64 install
# or for Intel:
make RACK_DIR=/path/to/Rack-SDK-mac-x86_64 install
```

---

## Windows (Recommended: Build Natively on Windows)

### Option 1: CLI + Core with Visual Studio 2022 - Recommended

On Windows with Visual Studio 2022 and CMake installed:

```bash
# Clone Replacer
git clone https://github.com/[your-repo]/Replacer
cd Replacer

# Build with MSVC
mkdir build_windows && cd build_windows

cmake -S .. -B . `
  -DCMAKE_BUILD_TYPE=Release `
  -DREPLACER_BUILD_TOOLS=ON `
  -G "Visual Studio 17 2022"

cmake --build . --config Release -j8

# Results:
# build_windows\Release\replacer_cli.exe
# build_windows\Release\replacer_tests.exe
# build_windows\Release\libreplacer_core.lib
```

### Option 2: VST3/CLAP Plugin with Visual Studio - Recommended

On Windows with Visual Studio 2022 + JUCE:

```bash
mkdir plugin\build && cd plugin\build

cmake -S ../.. -B . `
  -DJUCE_DIR=C:\path\to\JUCE `
  -DCLAP_EXT_DIR=C:\path\to\clap-juce-extensions `
  -DCMAKE_BUILD_TYPE=Release `
  -G "Visual Studio 17 2022"

cmake --build . --config Release -j8

# Results:
# plugin\build\Replacer_artefacts\Release\VST3\Replacer.vst3
# plugin\build\Replacer_artefacts\Release\CLAP\Replacer.clap
# plugin\build\Replacer_artefacts\Release\Standalone\Replacer.exe

# Install (VST3):
copy Replacer_artefacts\Release\VST3\Replacer.vst3 "%APPDATA%\VST3\"
# Install (CLAP):
copy Replacer_artefacts\Release\CLAP\Replacer.clap "%LOCALAPPDATA%\CLAP\"
```

---

## ⚠️ Cross-Compilation from Linux (Not Recommended)

If you absolutely must compile from Linux for Windows/macOS, here are the challenges and workarounds:

### Windows Cross-Compilation (MinGW-w64)

**Status:** ⚠️ Problematic for C++17 threading

**Issue:** MinGW-w64 on Linux has limited C++17 threading support (`std::mutex` issues)

```bash
# Install MinGW-w64
sudo apt-get install mingw-w64

# This will NOT work due to std::mutex issues with MinGW:
mkdir build_windows_cross && cd build_windows_cross
cmake -S .. -B . \
  -DCMAKE_SYSTEM_NAME=Windows \
  -DCMAKE_C_COMPILER=x86_64-w64-mingw32-gcc \
  -DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-g++ \
  -DCMAKE_BUILD_TYPE=Release
cmake --build .  # <- Will fail with std::mutex errors
```

**Recommendation:** Use native Windows + Visual Studio 2022 instead.

### macOS Cross-Compilation (osxcross)

**Status:** ⚠️ Possible but requires complex setup (1-2 hours)

**Requirements:**
1. macOS SDK (5-10 GB download)
2. osxcross installation
3. OSXCROSS_ROOT environment variable

```bash
# 1. Install dependencies
sudo apt-get install clang llvm-dev libclang-dev libc++-dev libc++abi-dev

# 2. Download macOS SDK from https://github.com/phracker/MacOSX-SDKs

# 3. Build osxcross
git clone https://github.com/tpoechtrager/osxcross
cd osxcross
export UNATTENDED=1
./build.sh
export OSXCROSS_ROOT=$(pwd)

# 4. Build Replacer
cd ~/Replacer
mkdir build_macos_cross && cd build_macos_cross

cmake -S .. -B . \
  -DCMAKE_SYSTEM_NAME=Darwin \
  -DCMAKE_C_COMPILER=o64-clang \
  -DCMAKE_CXX_COMPILER=o64-clang++ \
  -DCMAKE_OSX_ARCHITECTURES='arm64;x86_64' \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=10.13 \
  -DCMAKE_BUILD_TYPE=Release \
  -DREPLACER_BUILD_TOOLS=ON

cmake --build . -j$(nproc)
```

**Note:** osxcross cross-compilation is complex. Native macOS builds are **strongly recommended**.

---

## Troubleshooting

### MinGW std::mutex Errors

If you see: `error: 'mutex' is not a member of 'std'`

**Solution:** This is a known MinGW limitation. Use native Windows + Visual Studio instead.

### JUCE Not Found

If CMake can't find JUCE:

```bash
# macOS/Linux:
cmake -DJUCE_DIR=/full/path/to/JUCE ...

# Windows (PowerShell):
cmake -DJUCE_DIR=C:\full\path\to\JUCE ...
```

### clap-juce-extensions Not Found

```bash
cmake -DCLAP_EXT_DIR=/full/path/to/clap-juce-extensions ...
```

### CMAKE_OSX_ARCHITECTURES Ignored

Verify you're on a Mac using native Clang:

```bash
clang --version  # Should show Apple Clang
```

---

## Summary

**Best approach for each platform:**

1. ✅ **Linux:** Native builds work perfectly (you've completed this!)
2. 💻 **Windows:** Use Visual Studio 2022 on Windows (or Windows VM)
3. 🍎 **macOS:** Use Xcode on macOS (native builds strongly recommended)

**Key takeaway:** Replacer's C++17 threading requires native compilers. Cross-compilation from Linux is problematic and not recommended.
