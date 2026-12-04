# 🎵 Replacer: Cross-Platform Build Guide

## ✅ Status: Linux Build Complete

Your **Linux build is finished and working**! 

**Location:** `build_test/replacer_cli` ✓

---

## 📚 Documentation Files (Read in This Order)

### 1. **[QUICKSTART.md](QUICKSTART.md)** ⭐ START HERE
- 2-minute overview
- Copy-paste commands for each platform
- Best for quick reference

### 2. **[BUILD_STATUS.md](BUILD_STATUS.md)** 
- What's completed (Linux)
- What's ready to build (Windows, macOS)
- Effort estimates and time requirements
- Project layout

### 3. **[CROSS_PLATFORM_BUILD.md](CROSS_PLATFORM_BUILD.md)** 
- **For macOS:** Complete native build instructions (5 minutes)
- **For Windows:** Complete Visual Studio build instructions (5 minutes)
- **For VST3/CLAP plugins:** Detailed plugin build steps
- **Troubleshooting:** Common issues and solutions
- **Cross-compilation:** Advanced osxcross setup (not recommended)

---

## 🚀 TL;DR - Next Steps

### macOS
Get a Mac, then run:
```bash
mkdir build_macos && cd build_macos
cmake -S .. -B . -DCMAKE_OSX_ARCHITECTURES='arm64;x86_64' -DCMAKE_BUILD_TYPE=Release
cmake --build . -j$(sysctl -n hw.ncpu)
```
✅ Creates universal binary (Intel + Apple Silicon)

### Windows
Get Windows with Visual Studio 2022, then run:
```bash
mkdir build_windows && cd build_windows
cmake -S .. -B . -G "Visual Studio 17 2022" -DCMAKE_BUILD_TYPE=Release
cmake --build . --config Release -j8
```
✅ Creates Windows x64 executable

### VST3/CLAP Plugins
Same machines, build the plugin/ subdirectory instead (see CROSS_PLATFORM_BUILD.md)

---

## 📂 What Was Created

### Documentation
- `00_READ_ME_FIRST.md` (this file)
- `QUICKSTART.md` - Quick reference
- `BUILD_STATUS.md` - Overview and status
- `CROSS_PLATFORM_BUILD.md` - Detailed instructions
- `build-reference.sh` - Script with one-liner commands

### Build System
- `toolchains/windows-mingw.cmake` - Windows cross-compile config
- `toolchains/macos-osxcross.cmake` - macOS cross-compile config
- `toolchains/macos-native-universal.cmake` - macOS native config
- `build_cross_platform.sh` - Automated cross-compilation script

### Working Build
- `build_test/replacer_cli` ✅ Tested and working
- `build_test/replacer_tests` ✅ Unit tests
- `build_test/libreplacer_core.a` - Core library

---

## 💡 Key Points

✅ **Linux build is COMPLETE and TESTED**
- Both CLI tool and tests work perfectly
- All dependencies resolved

🏆 **Recommended approach for other platforms:**
- Build natively on the target machine (macOS or Windows)
- Faster (5 minutes each)
- No cross-compiler complications
- Better plugin support

⚠️ **Why not cross-compile from Linux?**
- MinGW-w64 (Linux→Windows) has C++17 threading issues
- osxcross (Linux→macOS) requires 1-2 hour setup + 5-10GB SDK
- Native builds on target platform are simpler and cleaner

---

## 📋 Build Summary Table

| Platform | Status | Time | Difficulty | Method |
|----------|--------|------|-----------|--------|
| **Linux** | ✅ Done | - | Easy | Native |
| **macOS** | 📋 Ready | 5 min | Medium | Native Xcode |
| **Windows** | 📋 Ready | 5 min | Medium | Native MSVC |
| **VST3/CLAP** | 📋 Ready | 10 min | Medium | Native + JUCE |
| **VCV Rack** | 📋 Ready | 1-2 hr | Hard | Native SDK |

---

## 🔧 Test Your Linux Build

```bash
cd build_test

# Show CLI usage
./replacer_cli --help

# Run unit tests
./replacer_tests

# Test scanning a folder
./replacer_cli scan ~/Music/Samples

# Test analysis
./replacer_cli analyze ~/Music/Samples output.rdb

# Test rendering
./replacer_cli render output.rdb input.wav output.wav
```

---

## ❓ Questions?

- **Quick commands:** See [QUICKSTART.md](QUICKSTART.md)
- **Overview:** See [BUILD_STATUS.md](BUILD_STATUS.md)
- **Detailed instructions:** See [CROSS_PLATFORM_BUILD.md](CROSS_PLATFORM_BUILD.md)
- **Show all commands:** Run `./build-reference.sh`

---

**You're all set!** Linux is done. When you have access to Windows/macOS machines, follow the instructions in [QUICKSTART.md](QUICKSTART.md) or [CROSS_PLATFORM_BUILD.md](CROSS_PLATFORM_BUILD.md).
