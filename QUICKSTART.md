# 🚀 Quick Start: Building Replacer

## ✅ You Have (Linux)

```bash
./build_test/replacer_cli              # Working CLI tool
./build_test/replacer_tests            # Working tests
```

---

## 🎯 For Windows

**On Windows with Visual Studio 2022:**

```bash
mkdir build_windows && cd build_windows
cmake -S .. -B . -G "Visual Studio 17 2022" -DCMAKE_BUILD_TYPE=Release
cmake --build . --config Release -j8
```

**Output:** `build_windows\Release\replacer_cli.exe`

---

## 🍎 For macOS

**On a Mac with Xcode:**

```bash
mkdir build_macos && cd build_macos
cmake -S .. -B . -DCMAKE_OSX_ARCHITECTURES='arm64;x86_64' -DCMAKE_BUILD_TYPE=Release
cmake --build . -j$(sysctl -n hw.ncpu)
```

**Output:** 
- `build_macos/replacer_cli` (universal binary)
- Works on both Intel and Apple Silicon Macs

---

## 🔌 VST3/CLAP Plugins

**On macOS or Windows, same commands but build plugin:**

```bash
mkdir plugin/build && cd plugin/build
cmake -S ../.. -B . -DCMAKE_BUILD_TYPE=Release
cmake --build . -j8
```

---

## 📚 More Details

- **BUILD_STATUS.md** - Complete overview
- **CROSS_PLATFORM_BUILD.md** - Detailed instructions for all platforms
- **./build-reference.sh** - Quick reference commands

---

**Done!** Linux is complete. For Windows/macOS, follow the commands above on those machines.
