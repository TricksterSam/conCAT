# 🎵 Replacer: Testing Guide (Linux)

## ✅ What You Have

| Product | Location | Type | Size | Status |
|---------|----------|------|------|--------|
| **VST3 Plugin** | `plugin/build/Replacer_artefacts/Release/VST3/Replacer.vst3` | VST3 Bundle | ~4 MB | ✅ Built |
| **CLAP Plugin** | `plugin/build/Replacer_artefacts/Release/CLAP/Replacer.clap` | CLAP Plugin | ~10 MB | ✅ Built |
| **Standalone** | `plugin/build/Replacer_artefacts/Release/Standalone/Replacer` | Linux ELF | ~12 MB | ✅ Built |
| **VCV Rack** | `rack/plugin.so` | Rack Module | ~3.1 MB | ✅ Built |
| **CLI Tool** | `build_test/replacer_cli` | Linux ELF | 645 KB | ✅ Built |

---

## 🧪 Testing the Standalone App

**Quick test - no DAW needed:**

```bash
# Run the standalone
./plugin/build/Replacer_artefacts/Release/Standalone/Replacer

# It should open a GUI window with:
# - 8 bank buttons (amber/blue slots)
# - Control knobs (Tone, Loudness, Brightness, etc.)
# - Audio I/O ports
```

**Expected GUI Features:**
- Bank selector with A/B slots
- Match control knobs
- Length/Adapt sliders
- Crossfade control
- Width (stereo panning) control
- Mix (dry/wet blend) control
- Status display

---

## 🎹 Testing with DAWs

### REAPER (Linux)

```bash
# 1. Install VST3
mkdir -p ~/.vst3
cp -r plugin/build/Replacer_artefacts/Release/VST3/Replacer.vst3 ~/.vst3/

# 2. Open REAPER
# 3. Insert plugin as effect
# 4. REAPER auto-scans VST3 folder on startup
# 5. Look for "Replacer" in plugin menu
```

### Bitwig Studio (Linux)

```bash
# 1. CLAP support (if Bitwig version supports it)
mkdir -p ~/.clap
cp plugin/build/Replacer_artefacts/Release/CLAP/Replacer.clap ~/.clap/

# 2. CLAP requires Bitwig 5.0+
# 3. Scan plugins in settings
```

### VCV Rack (Linux)

```bash
# 1. Install module
mkdir -p ~/.local/share/Rack2/plugins-v2
cp -r rack/ ~/.local/share/Rack2/plugins-v2/Replacer

# 2. Start VCV Rack
# 3. Look for "Replacer" in plugin browser (might show up under "Contrib")
# 4. Right-click module for load/analyze options
```

---

## ⚡ Testing Checklist

### Audio I/O
- [ ] Plugin opens without crashes
- [ ] Audio input works (test tone plays)
- [ ] Audio output is audible
- [ ] No distortion or crackling
- [ ] Latency is acceptable (~20-30ms as documented)

### Controls
- [ ] All 8 bank buttons work
- [ ] Knobs respond to mouse/MIDI
- [ ] Length slider works (1-8 steps)
- [ ] Adapt slider works (0-100%)
- [ ] Crossfade control responds
- [ ] Width/Mix controls respond

### GUI
- [ ] Window resizes without crashing
- [ ] Graphics render smoothly
- [ ] Status display updates
- [ ] No visual glitches

### Banks
- [ ] Can load a database (.rdb file)
- [ ] Bank switching works
- [ ] A/B slot selection works
- [ ] Status shows loaded bank info

---

## 🎼 Test Workflow

### 1. Create a Test Bank

```bash
# Use the CLI tool to create a test database
mkdir -p test_samples
cp /path/to/audio/files test_samples/

# Analyze them (use a small folder for quick testing)
./build_test/replacer_cli analyze test_samples/ test_bank.rdb --threads 4

# This creates test_bank.rdb (~50-500 MB depending on audio)
```

### 2. Load in Standalone or Plugin

**Standalone:**
```bash
./plugin/build/Replacer_artefacts/Release/Standalone/Replacer
# Then use GUI to load test_bank.rdb
```

**VST3 in DAW:**
```bash
# 1. Insert Replacer VST3 in a DAW
# 2. Click bank button to load test_bank.rdb
# 3. Play audio into the plugin
# 4. Adjust match controls
```

### 3. Test Features

**Matching:**
- Play different input audio
- Watch it get replaced by corpus sounds
- Adjust Tone/Loudness/Brightness to change matching

**Banks:**
- Load Bank A and Bank B
- Use Crossfade to blend between them
- Test A/B switching

**Timing:**
- Test Length setting (longer = smoother)
- Test Adapt setting (follows input changes)
- Note transient detection speed

**Output:**
- Test Mix slider (blend dry/wet)
- Test Width slider (stereo imaging on output)

---

## 🐛 Common Issues & Fixes

### "Plugin not found in DAW"
- Verify VST3 path: `~/.vst3/`
- Try scanning manually in DAW settings
- Check DAW's plugin paths
- Restart DAW after copying

### "No audio output"
- Check DAW's audio I/O settings
- Verify input is being sent to plugin
- Check Mix slider (might be at 0%)
- Try the standalone first (simpler debugging)

### "GUI doesn't appear"
- Some DAWs need plugins to be re-scanned
- Try restarting the DAW
- Check if plugin is in "effect" or "instrument" mode

### "Crashes on load"
- Try the standalone first to isolate issue
- Check if test_bank.rdb is readable
- Verify JUCE was built correctly

### "CLAP plugin won't load"
- Ensure your DAW supports CLAP (Bitwig 5.0+, etc.)
- Verify CLAP file is at: `~/.clap/Replacer.clap`
- Check DAW's plugin scanner in settings

---

## 📊 Performance Testing

### Benchmark Mode (CPU usage)

```bash
# CLI tool has bench mode
./build_test/replacer_cli bench test_bank.rdb 10 input.wav

# This runs the engine on a bank repeated 10x
# Shows processing time and CPU efficiency
```

### VST3/CLAP Profiling

Most DAWs show CPU usage:
- Reaper: Show CPU meter in mixer
- Bitwig: Performance monitor
- VCV Rack: Module CPU meter

**Expected:**
- ~1-2% CPU per instance at normal playback rates
- ~6-8ms processing latency at 48kHz

---

## 📸 Screenshots to Capture (for Release)

- Standalone app GUI
- Plugin in DAW (VST3)
- VCV Rack module in patch
- Matching in action with different timbres
- Bank loading UI
- Control panels

---

## ✅ Release Readiness Checklist

- [ ] Standalone runs without crashes
- [ ] VST3 loads in at least one DAW
- [ ] CLAP works (if DAW supports it)
- [ ] VCV Rack module loads
- [ ] Audio I/O works
- [ ] All controls respond
- [ ] No obvious bugs
- [ ] Performance is acceptable
- [ ] GUI looks professional
- [ ] Docs are complete

---

## 🚀 Once Tests Pass

1. **Document Results:** Note which DAWs/hosts work
2. **Build for Other Platforms:** Use Windows/macOS machines
3. **Create Release Package:** Tar.gz/zip with all three formats
4. **Write Release Notes:** Features, known issues, system requirements
5. **Share:** Upload to GitHub, forums, plugin sites

---

**Ready to test!** Try the standalone first, then test in your favorite DAW.
