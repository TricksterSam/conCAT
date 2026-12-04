# Replacer

Concatenative-synthesis "novel replacement": live input is analyzed and replaced
by the nearest-matching events from an analyzed sound corpus. Targets: VST3/CLAP
(JUCE), Pure Data external, VCV Rack module. Planned license: GPLv3.

## Layout

- `core/` – C++17 core: scanner, budget selection, bank slots, match controls, database, decoding,
  resampling, analyzer, bank loader, `BankManager` (the eight banks, the worker thread and the A/B hand-over shared by every front end) and the real-time engine
- `cli/` – `replacer_cli scan|analyze|render|bench|check|ignore|relink` (see below)
- `third_party/` – vendored pffft (BSD-style FFT) and dr_libs (public-domain WAV/FLAC/MP3 decoders; AIFF is read by the core itself)
- `rack/` – VCV Rack module (see below)
- `plugin/` – JUCE plugin: VST3, CLAP and a standalone app (see below)
- `tests/` – unit tests (`ctest` or `./build/replacer_tests`)
- `prototype/` – offline Python prototype for tuning matching by ear

## Build

    cmake -S . -B build && cmake --build build && ./build/replacer_tests

## Analysis

    ./build/replacer_cli analyze ~/Music/Samples/violoncello cello.rdb [--threads N]

Files are decoded (WAV/FLAC/MP3/AIFF/AIFC; other formats can be added by injecting a `Decoder`), averaged to
mono and resampled to 48 kHz (originals are never modified). Onsets are found with spectral flux and
refined in the time domain to about 1 ms. Each file becomes units of 2048 samples: one anchored at
every onset, then one every 512 samples (4x overlap) until the next onset. Each unit has 19 features
(13 MFCC, loudness, centroid, flatness, zero crossings, attack sharpness, peak position).
Files are analyzed in parallel and merged in file order, so the result does not depend on the
thread count. On a 16-core machine: roughly 3,000x real time (410 s of audio in 0.14 s).

## Real-time engine

    ./build/replacer_cli render cello.rdb input.wav out.wav [--bank-b other.rdb --crossfade 0.5 --tone 1.5 ...]
    ./build/replacer_cli bench cello.rdb 25 input.wav

`Engine` (`core/include/replacer/Engine.hpp`) is the mono matcher the plugins will wrap. It runs at
48 kHz; wrappers convert other host rates. `process()` never allocates, locks or blocks (a test traps
heap allocations to prove it). Banks are loaded off-thread (`loadBank`) and handed over with
`publishBank`; reference counts let the audio thread release a bank safely and `collectGarbage()`
frees it later.

- Sustained sound: every 512 samples the last 2048 are analyzed and the nearest unit is played with a
  Hann grain (4x overlap), level-matched to the input. If the sound already playing has a next unit
  that is nearly as good (Smoothness), it simply continues. A repeat penalty and Variety avoid loops.
- Transients: a 1 ms block detector sees an onset within about 1 ms; 5 ms later the first 256 samples
  are matched against the bank's onset units, a hard-attack grain starts, and grains already playing
  are faded out over 2 ms. The next two hops follow that unit's own continuation.
- Crossfade: each fresh match chooses bank B with probability `crossfade`, then searches that bank.
  A sound keeps playing in its bank only while the crossfade still gives that bank a chance.
- Search: exact nearest neighbour with per-block bounding boxes to skip blocks. Banks over ~65k units
  are searched a slice per audio sample so no callback spikes; their grain starts one hop (10.7 ms)
  later. With 1M units (about 3 h) the search averaged 2 ms and peaked at 6 ms per hop (`bench`).
- Timing: no buffering latency, but output follows the input with roughly 20 ms lag, and transient
  replacements start about 5 ms after the input onset.

## Database (one per bank)

Binary, little-endian, versioned header plus a checksummed body. Holds the file table
(relative path, absolute path, size, hash, sample rate, active flag), the units
(file, start, length, flags), the feature matrix, z-score statistics and the folders
chosen in the picker. Saved atomically; loading validates every size and rejects
corrupt or newer-version files without touching the caller's data.

- Paths: both are stored. `ProjectRelative` (all files under the database's folder)
  tries the relative path first; `Absolute` tries the absolute path first. The other is the fallback.
- Missing files: `missingFiles()` lists them; `setActive(false)` ignores them (units are kept,
  not searched) and they can be relinked later.
- Relink: `relinkFromFolder()` searches a folder recursively. A candidate must match size and
  content hash, so renamed or moved files are found and look-alikes are rejected.
- Known gap: `selectedDirs` is stored as given; it is not rewritten when a project moves.

    ./build/replacer_cli check bank.rdb
    ./build/replacer_cli ignore bank.rdb
    ./build/replacer_cli relink bank.rdb /new/sample/folder

## VCV Rack module (`rack/`)

Build and install (needs the Rack SDK, `cmake`, `jq`; the core is built by CMake as static libraries first):

    cd rack && make RACK_DIR=~/src/Rack-SDK install

Headless test of the module (analysis, loading, A/B banks, host rates 44.1/48/96 kHz, patch JSON,
missing files, over-budget picker, shutdown mid-analysis): `rack/test/run.sh`.

Panel: eight bank buttons (amber = slot A, blue = slot B, grey = loaded or set, dark = empty), a status
display, seven match knobs (Tone, Loudness, Brightness, Attack, Smoothness, Variety, Freshness; hover for
descriptions), Length (1-8 steps) and Adapt knobs, Crossfade with a CV input (0-10 V = 0-100%, added to the knob), audio IN and OUT.

- Left-click a bank to select it (selections alternate A, B, A, B); left-clicking an empty bank opens the
  menu below instead. A progress bar (a sweeping bar while the length is unknown) shows on the button and
  under the status display while a bank is scanning, analyzing or loading. Right-click for Analyze folder..., Analyze single file...,
  Load database..., Reload / check for missing files, Clear bank. **Analyze several folders...** asks for a
  folder, then "Add another folder?", repeating until you say no; all of them go into the one bank and share its
  limits (the plugin's "Analyze folder(s)..." works the same way).
- The status display counts as it works: `Scanning 1240 files, 312 folders`, then
  `Analyzing 340/2100 16% ~2m10s` (files done/total, percent of the audio, estimated time left once a few seconds
  of data exist). The bar follows the same percentage, and Loading shows the same counts afterwards.
- Analyze folder asks for the folder, then where to save the `.rdb` (default: inside the folder, which
  gives project-relative paths). Folders over 3 h / 5,000 files open a picker menu with a shrinking budget (long lists are split into submenus of 20 folders).
- Missing files after loading prompt: Yes = pick the folder they moved to, No = ignore them.
- The patch stores each bank's `.rdb` path and the A/B slots; banks reload when the patch opens.
- Banks stay in RAM (up to 3 GB total); the least recently selected banks outside A/B are dropped first
  and reload when selected. Audio runs at 48 kHz inside; other host rates are resampled (about 1.4 ms plus
  the 20 ms matching lag).

## VST3 / CLAP plugin (`plugin/`)

JUCE 8 plus [clap-juce-extensions](https://github.com/free-audio/clap-juce-extensions), both checked out outside the repo
(defaults `~/src/JUCE` and `~/src/clap-juce-extensions`; override with `-DJUCE_DIR=... -DCLAP_EXT_DIR=...`).

    cmake -S plugin -B plugin/build && cmake --build plugin/build -j8
    # results: plugin/build/Replacer_artefacts/Release/{VST3,CLAP,Standalone}
    cp -r plugin/build/Replacer_artefacts/Release/VST3/Replacer.vst3 ~/.vst3/
    cp plugin/build/Replacer_artefacts/Release/CLAP/Replacer.clap ~/.clap/

- Stereo by default (mono in/out layouts also work). Matching always runs on the mono sum of the input.
  With a stereo output each replacement grain is panned (equal-power) to where the input currently sits,
  estimated from the smoothed L/R levels. A mono input is therefore centred.
- **Width** (0-100 %): scatters grains randomly across the field around that position. A grain that continues
  the previous one keeps its place, so the image does not flutter at the hop rate; new events get a new place.
  At 0 % the output follows the input's panning exactly. Out-of-phase stereo input cancels in the mono sum.
- Eight bank buttons with the same behaviour as the Rack module (click empty = menu, right-click = menu,
  amber = slot A, blue = slot B), the seven match controls, Crossfade (pie knob, blue = B, amber = A), Width and Mix.
- **Mix** blends the delay-aligned dry input with the replacement. All controls are host parameters, so they can be automated. The banks' `.rdb` paths and A/B slots are saved in the session.
- At 48 kHz there is no added latency; other rates use a windowed-sinc resampler and report about 6-8 ms to the host.
- Tests: `plugin/build/ReplacerProcessorTest_artefacts/Release/ReplacerProcessorTest /path/to/bank.rdb`
  (processing at 44.1/48/96 kHz and several block sizes, state round trip). Also validated with pluginval
  (strictness 5) and clap-validator.

## Design decisions

- Mono; analysis and playback cache at 48 kHz (16-bit, TPDF dither). Wrappers convert other host rates.
- Per-bank caps: 3 h, 5,000 files, 1.5 GB cache (first reached wins). 3 GB across resident banks.
- Over-budget folders open a picker whose budget shrinks as directories are selected.
- 8 banks; selections alternate into crossfade slots A, B, A, B...
  Crossfade is a percentage (probability of choosing B for each new match, then search within that bank).
  Switching is instant; voices already playing finish on the old bank (ref-counted audio).
- Latency target under 20 ms, up to 30 ms.

## Grain length (blend)

**Length** sets the longest grain, in whole steps of 42.7 ms (1 = 43 ms ... 8 = 341 ms, default 1). The hop is a
quarter of the grain, so the overlap stays 4x. Each grain's Hann fade is stretched over its whole length, so
longer grains fade in and out more slowly and sustained music blends instead of sounding granular. Grains are
shortened near the end of a file.

**Adapt** (default 100 %) lets the length follow the input. Every 512 samples the engine measures how much the
input's timbre, loudness, centroid and flatness changed. Steady input gets grains up to Length and, because
consecutive grains then continue the same corpus sound, a smooth sustained blend. Changing input gets short
grains, and a change under a long grain triggers a new decision at once instead of at the end of its hop.
A chain's grains grow by at most 2x per step. Detected onsets still cut off the playing grains within 2 ms and
start with a 1 ms attack; their grain is shorter the more Adapt is up. Adapt 0 makes every grain exactly Length.
The steadiness thresholds were set from the cello corpus and synthetic tones, not by ear.

**Level**: the output is the average of the sounding grains weighted by their envelopes, so grains of different
lengths never make the level swell or dip.

**Splice alignment**: when a grain starts a new sound (not a continuation) its start moves up to 8 ms later in
the file to where it best correlates with what is about to be played by the sounding grains, so overlapping
sounds are in phase instead of partly cancelling. Continuations keep their chain's offset.

CLI: `--length N --adapt X`. Rack: Length and Adapt knobs (stored after Crossfade so old patches still load).
Plugin: Length and Adapt parameters. Matching still analyzes the last 2048 input samples.

## Pulse following

Beats and subdivisions that are quieter than a full drum hit used to be missed, because the fast onset path only
fires on a +9 dB energy jump. The **Pulse** control (0-100 %, default 50 %) adds a pulse tracker:

- Onset strength comes from the spectrum (log-magnitude rise of a 1024-point FFT every 4 ms, scaled to the recent
  level), not from loudness, so a beat is still seen inside a full mix. It watches how that repeats over the last ~6 s
  (autocorrelation on a 4 ms grid, 100 ms to 1 s) and chooses the shortest clear period, so subdivisions are
  followed when they are strong enough to show.
- It **locks** when the repetition is strong (two checks in a row above 0.30) and **relaxes** when it fades
  (three checks below 0.17), so irregular or sustained material is left alone. Checks run about four times a second.
- While locked, the onset threshold drops to as low as 30 % of normal within about 15 ms of a predicted beat and rises a
  little away from it, so soft hits on the grid are caught.
- A predicted beat that passes with no onset forces a fresh decision at that moment.
- Grains end at the next beat instead of hopping over it, so long Length settings stop smearing across beats.
- Detected onsets near a predicted beat pull the grid toward them (25 % of the error each time).
- 0 turns it all off. In Rack a small white light next to the knob glows as the pulse locks.

Checked on a recorded minute of a radio stream (about 100 BPM, compressed pop): the light was on 81 % of the time, against 2 % when
the strength came from loudness. Real music repeats less cleanly than a drum machine, so the lock threshold is low.

Limits: it cannot hear the future, so the first hit of a new tempo is still found the old way; very quiet passages
may not give the tracker enough to lock on; with alternating strong and weak hits it tends to follow the stronger,
slower pulse.

## Output limiter

The engine ends in a look-ahead peak limiter (L/R linked, ceiling 0.98 = -0.2 dBFS, 2 ms look-ahead,
about 50 ms release), so summed grains and level-matching gain can no longer clip. The gain is the minimum
of the required gain over the look-ahead window, smoothed by a moving average of the same length, which
guarantees the ceiling without overshoot. It adds 95 samples (2 ms at 48 kHz) of latency; the plugin adds
that to its reported latency and to the dry path used by Mix.
