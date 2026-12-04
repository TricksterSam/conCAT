# 🎵 Replacer: Distribution Guide

## ✅ What's Ready to Share

You have **three types** of Replacer builds ready:

### 1. **VST3 Plugin** ✅ 
- **Location:** `plugin/build/Replacer_artefacts/Release/VST3/Replacer.vst3`
- **Format:** VST3 plugin bundle (macOS/Linux)
- **Status:** Built and ready
- **Size:** ~4 MB

### 2. **CLAP Plugin** ✅
- **Location:** `plugin/build/Replacer_artefacts/Release/CLAP/Replacer.clap`
- **Format:** CLAP plugin (Linux native)
- **Status:** Built and ready (10 MB)
- **Size:** ~10 MB

### 3. **Standalone Application** ✅
- **Location:** `plugin/build/Replacer_artefacts/Release/Standalone/Replacer`
- **Format:** Linux standalone executable
- **Status:** Built and ready (12 MB)
- **Size:** ~12 MB

### 4. **VCV Rack Module** ✅
- **Location:** `rack/plugin.so`
- **Format:** VCV Rack plugin
- **Status:** Built and ready (3.1 MB)
- **Size:** ~3.1 MB

---

## ⚠️ Important Notes About These Builds

### Platform Limitation
**All built plugins are for Linux only** (x86_64):
- VST3: Contains Linux binary
- CLAP: Linux native
- Standalone: Linux binary
- VCV Rack: Linux binary

**You'll need to rebuild on Windows/macOS** to get plugins for those platforms.

---

## 🔄 How to Distribute

### For Linux Users (Ready Now)

**VST3 Plugin Installation:**
```bash
# For most DAWs
mkdir -p ~/.vst3
cp -r plugin/build/Replacer_artefacts/Release/VST3/Replacer.vst3 ~/.vst3/

# or in Bitwig, Reaper, etc.
# Check your DAW's VST3 folder
```

**CLAP Plugin Installation:**
```bash
mkdir -p ~/.clap
cp plugin/build/Replacer_artefacts/Release/CLAP/Replacer.clap ~/.clap/
```

**Standalone:**
```bash
# Just run it
./plugin/build/Replacer_artefacts/Release/Standalone/Replacer
```

**VCV Rack Module Installation:**
```bash
# User plugins directory
mkdir -p ~/.local/share/Rack2/plugins-v2
cp -r rack/ ~/.local/share/Rack2/plugins-v2/Replacer
# Restart Rack to load
```

---

## 🏗️ Build for Windows & macOS

**VST3/CLAP Plugins:**

### macOS (Creates Universal Binary - Intel + Apple Silicon)

```bash
mkdir -p plugin/build_macos && cd plugin/build_macos

cmake -S ../.. -B . \
  -DJUCE_DIR=$HOME/src/JUCE \
  -DCLAP_EXT_DIR=$HOME/src/clap-juce-extensions \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES='arm64;x86_64' \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=10.13

cmake --build . -j8

# Output:
# plugin/build_macos/Replacer_artefacts/Release/VST3/Replacer.vst3
# plugin/build_macos/Replacer_artefacts/Release/CLAP/Replacer.clap
# plugin/build_macos/Replacer_artefacts/Release/Standalone/Replacer.app
```

### Windows (with Visual Studio 2022)

```bash
mkdir plugin\build_windows && cd plugin\build_windows

cmake -S ../.. -B . `
  -DJUCE_DIR=C:\path\to\JUCE `
  -DCLAP_EXT_DIR=C:\path\to\clap-juce-extensions `
  -DCMAKE_BUILD_TYPE=Release `
  -G "Visual Studio 17 2022"

cmake --build . --config Release -j8

# Output:
# plugin\build_windows\Replacer_artefacts\Release\VST3\Replacer.vst3
# plugin\build_windows\Replacer_artefacts\Release\CLAP\Replacer.clap
# plugin\build_windows\Replacer_artefacts\Release\Standalone\Replacer.exe
```

---

## 📦 Distribution Package Structure

Suggested structure for sharing:

```
Replacer-Linux-x86_64/
├── replacer_vst3.vst3/          (VST3 plugin)
├── replacer_clap.clap           (CLAP plugin)
├── replacer_standalone          (Standalone executable)
├── Replacer.so                  (VCV Rack module)
├── README.md
├── INSTALL.md                   (Installation instructions)
└── LICENSE.txt                  (GPLv3)
```

---

## 🎯 Sharing Options

### 1. **GitHub Releases** (Recommended)
Create a GitHub release with:
- Linux builds (Linux x86_64)
- macOS builds (Intel + Apple Silicon universal)
- Windows builds (x64)
- Each platform gets VST3, CLAP, Standalone, and/or VCV Rack plugin

### 2. **Direct Download Links**
Host built plugins on:
- Your website
- GitLab releases
- Gumroad (if monetizing)
- Itch.io (for game audio users)

### 3. **Package Managers**
- **Linux:** AUR (Arch User Repository)
- **macOS:** Homebrew
- **Windows:** Chocolatey, Scoop

### 4. **Plugin Registries**
- Clap Plugin Registry (for CLAP)
- VCV Library (for Rack)
- KVR Audio (for VST)

---

## ✅ Checklist Before Sharing

- [ ] Test on actual DAW/host software
- [ ] Verify audio I/O works
- [ ] Check plugin parameters are exposed
- [ ] Test GUI/editor
- [ ] Verify no crashes or hangs
- [ ] Add installation instructions
- [ ] Include README with features
- [ ] Add LICENSE file (GPLv3 mentioned in README)
- [ ] Create release notes
- [ ] Test on multiple hosts if possible

---

## 📋 Recommended Release Format

**For Each Platform:**
```
replacer-0.1.0-linux-x86_64.tar.gz
  ├── replacer-vst3.vst3/
  ├── replacer-clap.clap
  ├── replacer-standalone
  ├── replacer-rack.so
  ├── README.md
  └── INSTALL.md

replacer-0.1.0-macos-universal.tar.gz
  ├── Replacer.vst3/
  ├── Replacer.clap
  ├── Replacer.app/
  ├── Replacer-rack.so
  ├── README.md
  └── INSTALL.md

replacer-0.1.0-windows-x64.zip
  ├── Replacer.vst3/
  ├── Replacer.clap
  ├── Replacer.exe
  ├── README.md
  └── INSTALL.md
```

---

## 🔄 Next Steps

1. **Test the Linux builds** on actual DAWs/hosts
2. **Build for macOS and Windows** using the commands above
3. **Create release notes** describing features
4. **Package** in tar.gz or zip format
5. **Upload** to GitHub Releases or preferred distribution platform
6. **Announce** on:
   - Reaper Forum
   - KVR Audio
   - Reddit r/makinghiphop, r/audioengineering
   - Gearspace
   - Your social media

---

## 📄 Sample Installation Instructions

```markdown
# Replacer Installation Guide

## VST3 Plugin

### Linux
```bash
mkdir -p ~/.vst3
tar xzf replacer-linux-vst3.tar.gz -C ~/.vst3/
# Restart your DAW
```

### macOS
```bash
cp -r Replacer.vst3 ~/Library/Audio/Plug-Ins/VST3/
# Restart your DAW
```

### Windows
```
1. Extract the .zip file
2. Copy Replacer.vst3 folder to: %APPDATA%\VST3\
3. Restart your DAW
4. Scan for new plugins
```

## CLAP Plugin

### Linux
```bash
mkdir -p ~/.clap
tar xzf replacer-linux-clap.tar.gz -C ~/.clap/
```

### macOS
```bash
cp Replacer.clap ~/Library/Audio/Plug-Ins/CLAP/
```

### Windows
```
1. Extract the .zip file
2. Copy Replacer.clap to: %LOCALAPPDATA%\CLAP\
3. Scan for new plugins
```

...etc
```

---

## 🚀 You're Ready!

**Current Status:**
- ✅ Linux plugins/modules built and ready to test
- 📋 Windows builds ready (with Visual Studio 2022)
- 📋 macOS builds ready (with Xcode)
- 📋 All distribution documentation created

Pick a DAW and test the Linux builds, then build for other platforms!
