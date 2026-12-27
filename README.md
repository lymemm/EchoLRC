# EchoLRC

<p align="center">
  <img src="resources/windows/app.png" width="120" alt="EchoLRC icon" />
</p>

<p align="center">
  <b>100% local, offline audio-to-text, lyrics and subtitle generator</b><br/>
  Windows x64 · Linux x64 / ARM64 · Android arm64-v8a
</p>

<p align="center">
  <a href="README.md">English</a> · <a href="README.zh-CN.md">简体中文</a> · <a href="docs/BUILD.md">Build guide</a> · <a href="docs/ARCHITECTURE.md">Architecture</a> · <a href="docs/DEVELOPMENT_ROADMAP.md">Refactor roadmap</a> · <a href="docs/AUDIT_0.6.3.md">0.6.5.2 audit</a> · <a href="docs/MODEL_MANIFEST.md">Model manifest</a>
</p>

![EchoLRC desktop UI](docs/screenshots/gui-main.png)

> Screenshot: the Qt 6 desktop app on Windows with four demo lyric lines. After a real transcription, the timeline and the grid show your own segments.

## Table of contents

- [What it is](#what-it-is)
- [Features](#features)
- [Platforms](#platforms)
- [Install and quick start](#install-and-quick-start)
- [CLI reference](#cli-reference)
- [Desktop GUI](#desktop-gui)
- [Android app](#android-app)
- [Models and tiers](#models-and-tiers)
- [Inference engines](#inference-engines)
- [Output formats and embedded MP3 lyrics](#output-formats-and-embedded-mp3-lyrics)
- [Privacy and offline guarantees](#privacy-and-offline-guarantees)
- [Building from source](#building-from-source)
- [Verified and not yet verified](#verified-and-not-yet-verified)
- [Packaging and releases](#packaging-and-releases)
- [Repository layout](#repository-layout)
- [Limitations and roadmap](#limitations-and-roadmap)
- [Licence](#licence)

## What it is

EchoLRC turns audio files (MP3, WAV, FLAC, M4A) into local, editable transcriptions and timed lyrics: TXT, LRC, SRT, VTT, plus ID3v2 USLT + SYLT lyric tags written into MP3 files. Everything runs on your device: **no cloud API, no account, no telemetry, no network permission on Android, no model-download code**.

The product is deliberately positioned as **"AI first draft + human review"**. Recognition quality depends on the model you choose and the audio; the apps let you adjust timing and text line by line and re-export.

Layered like the original specification:

```
UI layer (Qt desktop GUI / Android Java + JNI)
        ↓
Application service layer (task queue, batch dispatch, config, progress callbacks)
        ↓
unified core libasrcore (audio preprocessing, engine dispatch, timeline, ID3v2 tags)
        ↓
local resources (user models, audio files, output files)
```

## v0.6.6 update (development version, no tag yet)

**Phase 2 frozen; Phase 3 core file storage landed; Phase 3 fix1 hardens lifecycle concurrency, symlinks, directory fsync and Repository operation invariants. Runtime version is now 0.6.6 (Android versionCode 18).**

- Added `ModelFileStore` / `ObjectStore` / streaming SHA-256 / import-delete journal recovery / reference-safe GC (147 checks; see `docs/MODEL_REGISTRY_IMPLEMENTATION_PLAN.md` §13).
- Phase 3 fix1: a unified lifecycle transaction lock per models root (in-process + cross-process `.locks/store.lock`) serializes import/delete/recover/GC/reconcile; POSIX uses `openat`/`O_NOFOLLOW`/`O_EXCL`/`linkat`, Windows checks reparse points and uses exclusive creation; directory fsync distinguishes unsupported degradation from real I/O errors; Repository validates operation type/stage/association fields; 225 checks at fix1 (§14); 265 checks after fix2, 285 checks after fix3 on Windows locally (see §15).
- fix2 wrap-up: `.locks` and `store.lock` reject symlinks/reparse points; real child-process cross-process lock test; concurrency tests use explicit lock-attempt events (no fixed sleep); Windows holds directory handles (no DELETE sharing) to block directory replacement, with junction-based directory reparse tests; Windows no-replace publishing uses `MOVEFILE_WRITE_THROUGH` and removes ignored directory-sync calls; 265 model-file checks on Windows locally (Linux also runs file-symlink subcases).
- fix3 wrap-up: real OS lock-contention events (`lock:contention` / `lock:acquired`) for cross-process/concurrency tests, asserting only after contention was observed; Windows staging/object/quarantine validation is handle-driven (one HANDLE for reparse/size/SHA), publishing re-checks file identity and re-reads SHA from the verified handle with rollback on mismatch, deletion uses a DELETE-access handle + `FileDispositionInfo`; 285 model-file checks on Windows locally (Linux also runs file-symlink subcases).
- Not wired yet: real `ModelLease` (only a gate callback exists), Android JNI/SAF file-store adapter and on-device C++ tests, legacy model migration, Inspector/format detection, Resolver, model-management UI. Phase 3 core completion is not a complete user-facing model management flow.
- Version unified to **0.6.6** (Android versionCode 18); no tag or formal packaging yet.

## v0.6.5.3 update (2026-12-26)

**Fixes for the v0.6.5.2 review: Windows tag job model restoration and final portable package verification; strict Android versionCode mapping.**

- **Windows tag job restores Qwen Q8**: the `windows` job now runs `python scripts/prepare_release_models.py --platform windows` before staging on tag builds, extracting the pinned v0.6.3 Release setup via full 7z into `resources/models/Qwen3-ASR-0.6B-Q8_0.gguf` (850,423,456 bytes) and Silero VAD, verifying each file against Manifest size+SHA.
- **Final Windows portable verification (tags)**: after staging `dist-win/EchoLRC/models/`, `check_builtin_manifest.py --portable-dir dist-win/EchoLRC` verifies actual size/SHA-256 of Qwen Q8, Silero VAD, tiny; then staged `echolrc-cli.exe models` must list `Qwen3-ASR-0.6B-Q8_0.gguf` and `silero-vad-v6.2-F32.gguf`, and `engines` must list `qwen3-asr`. GUI and CLI share `scanModelLibraries(defaultBundledModelsDir())`; bundled model discovery is proven on the staged CLI.
- **prepare script Windows support**: `find_7z()` also checks common GitHub Windows runner locations such as `C:\Program Files\7-Zip\7z.exe` beyond PATH.
- **Strict Android versionCode mapping**: new `scripts/version_codes.json` (0.6.3→12 … 0.6.5.3→17); `check_version_consistency.py` requires the current kVersion in the map, Gradle versionCode equal to the expected value, unique codes strictly increasing with semantic versions (no rollback/reuse). Locally verified a temporary rollback makes the script fail.
- **README history fix**: v0.6.5.1 historical note wrongly said `0.6.5.2 (Android versionCode 15)`; restored to `0.6.5.1 (Android versionCode 15)`.
- Version unified to **0.6.5.3** (Android versionCode 17).

## v0.6.5.2 update (2026-12-26)

**Fixes for the v0.6.5.1 review: release-gate model restoration, Android verification-cache call chain, JVM fault tests in CI.**

- **Tag CI model sourcing**: `model-manifest/builtin-model.json` now has `releaseSources` pinning the official `v0.6.3` Release archives (APK 666,636,673 B / setup 1,025,295,521 B with pinned archive SHA-256). New `scripts/prepare_release_models.py`: on tag builds restores large models from those pinned archives (Android from APK `assets/models/*`; Windows from NSIS setup recursively via full 7z), verifying each file against Manifest size+SHA and never overwriting on failure. Ordinary main/PR CI does not download.
- **Tag CI flow**: Linux job installs `p7zip-full` → `prepare_release_models.py --platform all` → `check_builtin_manifest.py --require-all`; Android job runs `prepare_release_models.py --platform android` before tagging build and `check_builtin_manifest.py --apk` on the final APK (checks Qwen Q4/Silero VAD/tiny). Tag gate no longer inevitably lacks models.
- **Android verification-cache call chain fixed**: `recoverBuiltinFile()` enters recovery only when `.bak` exists; normal startup without `.bak` no longer calls `recoverBackup()` / hashes the full file. Integrity goes through `isIntactVerified()`: prefer `.verified` cache, full SHA-256 only on missing/invalid/truncated cache then write back; after first launch the 590MB model is not rehashed every start.
- **Atomic/integrity-protected cache**: `.verified` uses versioned `ELRC-VERIFY-1|sha256|size|mtime|<payload-sha256>` (bad digest/truncated invalidates & rehashes); write `.verified.tmp` → flush + `FileDescriptor.sync()` → ATOMIC_MOVE/REPLACE_EXISTING, clean temp on failure, old cache intact.
- **Fault-injection tests in CI**: Android job compiles and runs `ModelFileTransactionTest.java` with `javac`/`java` before Gradle (18 checks); test failures fail CI.
- Version unified to **0.6.5.2** (Android versionCode 16); `scripts/check_version_consistency.py` validates all sources.

## v0.6.5.1 update (2026-12-26)

**Fixes for issues found in the v0.6.5 review** (per "0.6.5提交检查与下一步动作"), same direction; hardens timeline consistency plus Android/CI release reliability.

- **Long-sentence split prefers native Token boundaries**: when a cut falls exactly on a Token boundary use the Token boundary time (no longer uniform character-ratio time); only cuts inside a Token use proportional interpolation and mark pieces/Segment `Estimated`; added a non-uniform Token duration test.
- **Missing-timestamp Tokens are never dropped**: on mapping failure/timeless Tokens follow an explicit retention policy (first/left part, source `Unknown`); added a test.
- **Normalization demotes Segment source**: when a Segment boundary is clamped/truncated/extended, Native/ForcedAlignment etc. becomes `Estimated`; Token bounds are synced too.
- **TimelineClock/shift defenses**: `secondsToSamples` returns 0 for NaN/Inf/invalid sample rate and saturates beyond int64; `shiftSegments` no-ops for NaN/Inf, clamps negative/cross-zero shifts to 0 for both Segment and Tokens, and does not overflow on extreme shifts; boundary tests added.
- **Android crash recovery & transactions**: new pure-Java `ModelFileTransaction` (`.part` → fsync → size/SHA verify → `.bak` → atomic replace → rollback/explicit failure report); `recoverBackup` runs at startup/install; `ModelStore` rewritten for recovery/verification-cache/transaction install; the marker no longer hides crash remnants or damaged files. Fixes ignored copy interruption and success-report despite failed rollback.
- **Android startup verification cache**: `<model>.verified` stores `sha256|size|lastModified`; unchanged mtime/size skips full 590MB hashing, changed/missing files are rehashed and re-cached.
- **Fault-injection tests**: `tests/android/ModelFileTransactionTest.java` (pure JVM) covers interrupted copy, bad .part hash, crash-after-backup → recover rollback, before-swap failure rollback, recovery failure keeping backup for retry, crash-after-swap keeping new dest & clearing stale `.bak`, damaged dest rollback; all 18 checks pass.
- **CI gates**: workflow `push.tags: ["v*"]`; tag builds force `--require-all`; Android job runs `check_builtin_manifest.py --apk` on the final APK for tag builds (ordinary PR/debug CI still permits missing local large models). Added `scripts/check_version_consistency.py` checking CMake/kVersion/app.rc/NSIS/Android Gradle/Linux script/RELEASE_NOTES heading and wired into CI.
- **Version consistency fixes**: corrected obsolete/corrupted versionCode notes in README v0.6.1 history and Android build/release docs; unified version **0.6.5.1** (Android versionCode 15).

## v0.6.5 update (2026-12-26)

**Timeline and editing consistency (v0.6.5)** — continuing the [refactor roadmap](docs/DEVELOPMENT_ROADMAP.md).

- **Unified timebase**: new `TimelineClock`, `kAsrTimelineSampleRate=16000`, `samplesToSeconds/secondsToSamples/clampSampleRange`; Token sample positions are explicitly in the ASR normalized clock (16kHz), which future Alignment modules must follow too.
- **TimelineEditor unified edit entry**: `TimelineEditor::shift/merge/split/splitByText/normalize/splitLong`; TaskQueue, transcriber and GUI edit paths use it (old functions remain compatible).
- **End-to-end token consistency**: merge combines both Token groups and preserves times; text/token splits slice at codepoint/Token boundaries, splitting inside a Token interpolates by proportion and marks `Estimated`, using native token time when the boundary matches; shifting moves Segment and Token samples together and marks `Manual`; normalize clamps Token ranges to the Segment; automatic `splitLongSegments` no longer drops Tokens/three-state text/confidence and marks pieces cut inside a Token as `Estimated`; when text no longer maps to Tokens (e.g. user edits), original Tokens are retained by time with demoted sources.
- **GUI table**: writing back inherits Tokens/texts/confidence from the current task's Segments; time-only edits keep Tokens, text edits store `editedText` separately and demote old Token sources to Unknown.
- **Android copy hardening**: `.part` write → fsync → size/SHA-256 verify → backup old file → atomic replace; rollback on failure; a damaged file is repaired even if the marker exists.
- **CI release gate**: tag builds run `check_builtin_manifest.py --require-all` (ordinary PR still allows missing local large models); new `--apk <apk>` verifies bytes/SHA-256 of `assets/models/*` inside the final APK.
- Added `testTimelineClock` and `testTokenEditConsistency`; updated shift-source and Qwen-build default-engine assertions. All MinGW Vulkan+Qwen `echolrc-tests.exe` tests pass (including real Whisper tiny Native Token inference).

## v0.6.4 update (2026-12-26)

**First architecture refactor milestone (Phase 1/P0 + start of Phase 2)** — see [Refactor roadmap](docs/DEVELOPMENT_ROADMAP.md) and the [0.6.3 audit](docs/AUDIT_0.6.3.md).

- **Unified timeline data types**: new `timeline_types.h` with `TimestampSource` (Unknown/Native/ForcedAlignment/Estimated/Manual), `Token`, `TranscriptText`, `VocalEvent`, `TimelineItem`; `Segment` gains trailing `timestampSource`/`tokens`/`texts`/`confidence` while old `{start,end,text}` initializers and exports remain compatible.
- **Trustworthy timestamp sources**: Whisper segments/tokens are `Native`; Qwen3-ASR VAD/character-ratio sentence times are explicitly `Estimated`; table edits are `Manual`; automatic long-sentence splits and chunk estimates are `Estimated`.
- **Whisper native token timestamps reach the unified result**: enabled `token_timestamps` are now read into `Segment::tokens` (text, 16k sample start/end, confidence, Native), with 300-second chunk offsets and `--offset` applied; control/timestamp special tokens are filtered.
- **Audio Pipeline / ChunkScheduler modules**: FFmpeg filters are merged into one `-af` chain (fixing the duplicate-`-af` override); the 300s chunking/tail-merge logic moved to pure helpers in `echolrc/audio/chunk_scheduler.*`, called by transcriber; filter-chain construction in `echolrc/audio/audio_pipeline.*`.
- **Unified framework interfaces (skeleton)**: `echolrc/asr/i_asr_engine.h`, `echolrc/alignment/i_aligner.h` (ISpeechAligner / ISingingAligner), `echolrc/text/i_text_processor.h`, aggregated by `echolrc.h`; existing engines still run through the compatible entry points.
- **Built-in model Manifest**: new `model-manifest/builtin-model.json` (Android Qwen Q4/VAD/tiny; Windows Qwen Q8/VAD/tiny with actual size/SHA-256). Android `ModelStore` reads names/sizes/SHA from the asset Manifest and verifies after copying; `MainActivity` picks the default model from the Manifest; Gradle merges `model-manifest/` into assets; new `scripts/check_builtin_manifest.py` runs in CI.
- **Regression**: new tests for unified types, filter chain, chunk scheduling, Whisper native tokens; all MSVC unit tests pass (including real tiny-model inference). Later phases (full ModelRegistry, overlapping chunks/checkpoints, real Alignment models, six ASR adapters, OpenCC/VocalEvent) are not yet implemented — see roadmap.

## v0.6.3 update (2026-12-26)

- **Fixed: preferences stayed disabled after tasks finished.** Root cause: busy-state logic used `QueueSnapshot.running = workerRunning_ && !paused_`. Once started, the worker thread stays alive waiting for new tasks, so `running` remained true even when all tasks were done/idle, keeping the whole Preferences page disabled (the same wrong signal also affected Start/Pause/Stop and task-checkbox guards).
- Busy state now follows **real task state**: `QueueSnapshot.running` is true only when at least one `TaskState::Running` task exists; the GUI uniformly treats `snap.active > 0` as busy. After a task ends, preferences are editable, task checkboxes work, and Stop/Pause disable correctly.
- `QueueSnapshot.running` now matches task state (it no longer means the worker thread is alive); a unit-test assertion was added for `running == false` after completion while the worker is idle. `workerLoop` now finalizes any task still marked Running after processing returns (marks it Failed), so a task can no longer stay stuck in "transcribing".
- **Fixed the Select All button after clearing the selection**: the tristate toggle now uses `st != Qt::Unchecked` instead of `st == Qt::Checked`, so the Unchecked→PartiallyChecked click also selects all; verified with two clicks: checked 2→0→2.
- **Detailed logging & crash records**: "Write local log" moved from the Settings menu to Settings → Preferences… → Log (still off by default, now Debug level when enabled). Logs cover startup environment, UI actions, task state/progress, engine/model/timing/segments, exports, Qt messages, unhandled exception code/address/RVA/read-write target/raw stack; std::terminate is logged too. Crashes are still handed to WER; added an "Open log folder" button.
- **Import model moved into the Settings menu**: Settings → Import model… / Import unpacked model folder…; removed the task toolbar button and old File-menu entries, and updated the model-download page wording.

## v0.6.2 update (2026-12-25)

- **Player progress bar UI**: thicker 6px groove and 14px handle for easier hit targets; the bar flexes with the transport width (longer in wide layouts, shorter in narrow ones).
- **Click/drag seeking**: click anywhere on the bar to jump; press and drag to scrub, release to commit. Position, clock and timeline stay in sync.
- **Left/Right arrow keys**: each press rewinds/forwards by the seek step (default 5 s; 1–120 s configurable in Settings → Preferences… → Player).
- **Hold-to-speed seeking**: optional (on by default), default 2.0× (1.0–8.0×). After holding about 0.45 s, every 0.5 s it seeks by "step × speed" in the held direction; releasing stops. It does not change audio pitch or playbackRate.
- New "Player" category in Preferences; `config.json` gains `seekStepSeconds`, `longPressSpeed`, `longPressSpeedFactor`, saved on window close.
- Arrow keys still move the cursor while a text input has focus; dialogs such as Preferences/Model downloads do not get their arrow keys hijacked.

## v0.6.1 update (2026-12-25)

- **Dropped files no longer auto-start**: dragging audio onto the task queue/window only enqueues it; click Start to begin.
- **Pause now works**: pressing pause aborts the current recognition and returns that task to pending (shown as paused); pressing Continue restarts it from the beginning. Previously pause only stopped picking the next task while the current one kept running.
- **Fixed crash on Play**: `onPlayerPosition` called `centralWidget()->findChild(...)` although no central widget is set (null pointer). The first position update crashed in Qt6Core.dll `qt_qFindChild_helper` at offset 0xc5404. It now calls `findChild` on the MainWindow itself.
- Version bumped to **0.6.1** (Android versionCode 10); features are the same as 0.6.0 (Qwen3-ASR Q8_0/Q4_K_M + Silero VAD sentence timing). The 0.6.0 release was withdrawn; use 0.6.1.

- UI: per-task checkboxes + Select All (Start runs checked tasks only; checks locked while running); new Stop button; Remove applies to checked tasks (Clear button removed); recognition settings moved to Settings → Preferences (two-pane dialog, instant apply, disabled while running); player docked at the bottom-right in the default layout; Help → Model downloads… page.

## v0.6.0 update (2026-12-25)

- **New built-in Qwen3-ASR-0.6B engine `qwen3-asr`** (transcribe.cpp / ggml, MIT): Windows desktop bundles Q8_0 (850 MB), Android bundles Q4_K_M (590 MB); simplified Chinese + punctuation, 30-language auto detection.
- **Sentence-level timing**: Qwen3-ASR has no native timestamps. Silero VAD v6.2 splits speech at pauses (max ~12 s per chunk), Qwen3-ASR transcribes each chunk, text is split at sentence punctuation and the chunk duration is distributed by UTF-8 codepoint count. This is VAD sentence-level estimation, not word-level forced alignment.
- Fresh configs on Qwen-enabled Windows builds default to `qwen3-asr`; older configs migrate when a Qwen model is present. CLI: `--engine qwen3-asr` (default model Q8_0). The same models directory must contain `silero-vad-v6.2-F32.gguf`. whisper.cpp (with Vulkan GPU) remains an optional fallback.
- Details: v0.6.5.2 section of [docs/RELEASE_NOTES.md](docs/RELEASE_NOTES.md) and the Qwen3-ASR build notes in [docs/BUILD.md](docs/BUILD.md).

## v0.5.2 update (2026-12-25)

- **Fixes "GPU acceleration is checked but the CPU does the work"**: the v0.5.1 Windows binaries contained no whisper.cpp GPU backend (`ECHOLRC_WITH_VULKAN=OFF`), so `use_gpu=true` silently fell back to the CPU when no GPU device existed. The v0.6.5.2 Windows GUI/CLI are rebuilt with Vulkan SDK 1.4.370.0 and `-DECHOLRC_WITH_VULKAN=ON`; the ggml Vulkan backend is linked into the executables.
- Measured on RTX 3060 Laptop (driver 576.88): `whisper_backend_init_gpu: using Vulkan0 backend`; devices Vulkan0=NVIDIA RTX 3060, Vulkan1=Intel Iris Xe. The 4.85 s Chinese clip with `--gpu` took 11.16 s cold (shader cache init) and 0.55 s warm, versus 45.33 s on the v0.5.1 CPU build, with the same transcript. A 12 s real song clip took 1.1 s; nvidia-smi showed 526→738 MiB memory during the run.
- Requires a working Vulkan driver (bundled with GPU drivers); systems without a Vulkan device still fall back to CPU. Only whisper.cpp uses this checkbox; sherpa-onnx / faster-whisper are unaffected.
- Everything else is as v0.5.1; version bumped to **0.5.2** (Android versionCode 8). Build notes: the Vulkan section of [docs/BUILD.md](docs/BUILD.md).

## v0.5.1 update (2026-12-23)

- Merged contributor YMY873's [PR #1 · Fix/reliability audit](https://github.com/lymemm/EchoLRC/pull/1) after all three CI jobs passed, plus maintainer follow-ups:
  - fixed the queue **pause deadlock**; exports now **do not overwrite existing lyrics** by default (numbered copies; new `--overwrite`), with atomic temp-file publishing;
  - MP3 embedding is now transactional: write a staged copy → read-back verify → atomic replace; the original is left untouched on failure;
  - Android: current-task cancellation, DONE only after export/embed, `AtomicFile` state persistence, and 300 s PCM chunking for long audio without ffmpeg.exe;
  - CLI batch `--out/--prompt/--offset/--overwrite`, Windows wide-argv/path fixes, CI ctest + APK checks;
- Maintainer follow-ups: rebuilt Android JNI/core `.so`; `reexportTask` overwrites only this task's previous outputs (never a pre-existing manual lyric file); Windows CI locates `vcvars64.bat` via `vswhere` instead of a hard-coded Enterprise path; version bumped to **0.5.1** (Android versionCode 7).
- See the v0.5.1 section of [docs/RELEASE_NOTES.md](docs/RELEASE_NOTES.md).

## Features

| Capability | Status | Notes |
|---|---|---|
| Fully local offline ASR (Qwen3-ASR / whisper.cpp / sherpa-onnx / faster-whisper) | ✅ all engines built in | **Qwen3-ASR-0.6B (transcribe.cpp ggml + Silero VAD sentence timing; Windows bundles Q8_0 850MB, Android bundles Q4_K_M 590MB)**; whisper.cpp static link (Vulkan GPU on Windows); sherpa-onnx C API bundled; faster-whisper uses the embedded Python 3.12 + CTranslate2 runtime on desktop; no network requests |
| Single-file / batch-folder transcription | ✅ | CLI recursive folders, GUI drag & drop, Android multi-select queue |
| MP3 / WAV / FLAC / M4A input | ✅ | FFmpeg on Windows/Linux; bundled libffmpeg.so on Android |
| 16 kHz mono 16-bit PCM preprocessing | ✅ | `-ar 16000 -ac 1 -sample_fmt s16` |
| TXT / LRC / SRT / VTT export | ✅ | standard timestamps; TXT has UTF-8 BOM |
| MP3 embedded lyrics USLT + SYLT | ✅ | TagLib 2.1.1, ID3v2.4, automatic `.bak` backup, readable back via `inspect` |
| Visual timeline, manual correction, global offset | ✅ desktop / Android | Qt TimelineView + editable table; Android per-line editor |
| Merge / split lines, auto split long lines | ✅ | merge-next, midpoint split, split by text position, `--max-chars` |
| Task queue: pause / resume / cancel / clear | ✅ | CLI and desktop queue; Android foreground service queue |
| Manual model import, switching, tier hints | ✅ | copies into local model library, never downloads |
| Interface language, light/dark theme & dockable layout | ✅ Windows offscreen render + dock/tab/float persistence automated; Android 0.5.0 installed and cold-started on a physical tablet; 0.6.5.2 APK statically verified (no adb device attached at release time) | Settings menu switches apply instantly and persist; redundant header removed; six QDockWidget tool windows support dragging, docking, tab merging and floating; new Project directory tree; custom-drawn combo boxes and check boxes; JetBrains New UI palette |
| Local logging | ✅ opt-in setting (off by default) | Desktop Settings → Write local logs; CLI `echolrc config set logging=true`; Android Settings → Local logs; no log folder is created by default |
| Multiple engines | ✅ built in | whisper.cpp built in; sherpa-onnx (C API DLL/.so) and faster-whisper (embedded Python 3.12 + CTranslate2) bundled in the Windows/Linux packages; Android bundles sherpa-onnx too |
| Optional denoise / loudness normalisation | ✅ | FFmpeg `afftdn` / `loudnorm` |
| Optional vocal separation | ⚠️ hook only | `separationCommand` config placeholder for a user-provided local Demucs/MDX/UVR command |
| Model persistence, interrupted-task recovery | ✅ Android | foreground service + persisted task JSON; running tasks marked failed after a kill |
| Zero network permission | ✅ Android | no `INTERNET` in the manifest, no network code |

## Platforms

| Platform | Requirements | Deliverables |
|---|---|---|
| Windows x64 | Windows 10/11 | `EchoLRC-0.6.5.2-win64-setup.exe` (NSIS; GUI, CLI, tiny model, FFmpeg), portable `dist-win/EchoLRC/` |
| Linux x64 | glibc ≥ 2.28 | `echolrc_0.6.5.2_amd64.deb`, `echolrc-0.6.5.2-1.x86_64.rpm` (CLI) |
| Linux ARM64 | glibc ≥ 2.28 | `echolrc_0.6.5.2_arm64.deb`, `echolrc-0.6.5.2-1.aarch64.rpm` (CLI) |
| Android arm64-v8a | Android 8.0 (API 26)+, target API 36 | `EchoLRC-0.6.5.2-arm64-v8a-release.apk` (sideload, release signed) |
| Linux x64 desktop GUI | Ubuntu 24.04+ / glibc 2.39 / Qt 6.4+ | `EchoLRC-0.6.5.2-linux-x64-gui` (4.6 MB ELF built by GitHub Actions; see `docs/LINUX_GUI_BUILD.md`, Chinese only) |

Linux desktop GUI shares `src/gui/` Qt6 Widgets code with Windows and is now built by GitHub Actions on Ubuntu 24.04 (Qt 6.4.2 + Qt Multimedia + Wayland plugins, run 51035572038): `--version`, ELF/Qt dependency check and offscreen dark/light × zh/en screenshots all pass. Real Wayland compositor sessions are still untested; build/run notes (Chinese only) are in `docs/LINUX_GUI_BUILD.md`.

## Install and quick start

### Windows

1. Run `dist/EchoLRC-0.6.5.2-win64-setup.exe` (**requests administrator rights via UAC** and installs to `%ProgramFiles%\EchoLRC`, with machine-wide Start Menu/Desktop shortcuts and uninstall registry entries). Confirm the UAC prompt.
2. Keep the default components: desktop app, built-in tiny model, bundled FFmpeg, CLI, docs.
3. Launch **EchoLRC** from the desktop/start menu, drop an audio file in, click **开始识别** ("Start recognition").
4. When done, select segments on the timeline or in the grid to edit text/timings, then click **重新导出** ("Re-export").

> Permissions: installing into a protected directory without elevation failed with "无法写入: …" (confirmed by the user to be caused by missing administrator rights). The installer now runs elevated (`RequestExecutionLevel admin`); for a silent install start `setup.exe /S [/D=target]` from an already-elevated shell. Uninstall from Settings → Apps or the Start Menu (UAC prompt again).

Portable: copy `dist-win/EchoLRC/` anywhere and run `EchoLRC.exe` or `echolrc-cli.exe`; the adjacent `ffmpeg/` and `models/` folders are discovered automatically.

### Linux

```bash
sudo apt install ./echolrc_0.6.5.2_amd64.deb      # Debian / Ubuntu
sudo dnf install ./echolrc-0.6.5.2-1.x86_64.rpm   # Fedora / RHEL family
echolrc doctor
echolrc models
echolrc transcribe song.mp3 --language zh --formats all
```

The Debian package depends on the system `ffmpeg`; on RPM distributions enable a repository providing ffmpeg (e.g. RPM Fusion). The post-install script prints quick-start hints.

### Android

```bash
adb install -r dist/android/EchoLRC-0.6.5.2-arm64-v8a-debug.apk
```

On first launch the built-in tiny model is copied into the app-private directory. Tap **＋ 音频**, pick MP3/WAV/FLAC/M4A files with the system file picker (SAF), choose model and language, then tap **▶ 开始识别**.

## CLI reference

`echolrc-cli` (symlinked as `echolrc` on Linux):

```text
echolrc transcribe <audio-file> [options]     transcribe one file and export
echolrc batch <folder> [options]              recursively transcribe a folder
echolrc lrc <file.lrc> [--out <dir>]          convert an existing LRC to SRT/VTT/TXT
echolrc embed <audio.mp3> <file.lrc>          write LRC into MP3 ID3v2 (USLT+SYLT)
echolrc inspect <audio.mp3>                   read back embedded USLT/SYLT
echolrc models [--dir <models>]               list models with tier recommendations
echolrc import <model-file> [--dir <models>]  copy a local model into the library
echolrc engines                               list engines and availability
echolrc config show | set <key>=<value> ...   inspect / modify local config
echolrc doctor                                show environment and self-check
echolrc --version
```

| Option | Meaning |
|---|---|
| `--model <path>` | local model path (whisper.cpp: `ggml-*.bin`) |
| `--engine <id>` | `whisper.cpp` (built in), `sherpa-onnx` (built in), `faster-whisper` (built-in embedded Python/CTranslate2 runtime) |
| `--language <lang>` | `zh`, `en`, `yue`, `ja`, `ko`, … or `auto` |
| `--formats <list>` | `lrc,srt,vtt,txt` or `all` (default: all four) |
| `--out <dir>` | output directory (default: next to the audio); `batch` preserves input subdirectories |
| `--overwrite` | explicitly replace existing text outputs; otherwise a shared numbered suffix preserves them |
| `--embed` | also embed lyrics into MP3 (auto `.bak` backup) |
| `--no-backup` | skip the `.bak` copy when writing MP3 tags |
| `--offset <seconds>` | global timeline shift (may be negative) |
| `--translate` | translate to English (whisper.cpp) |
| `--denoise` | FFmpeg `afftdn` denoise |
| `--normalize` | FFmpeg `loudnorm` loudness normalisation |
| `--max-chars <n>` | split sentences longer than n UTF-8 code points by time proportion |
| `--threads <n>` | inference threads (default: all logical CPUs) |
| `--prompt <text>` | whisper initial prompt (context / hot-word hint) |
| `--ffmpeg <path>` | explicit FFmpeg path (or env `ECHOLRC_FFMPEG`) |
| `--gpu` | use the GPU; **Windows 0.6.5.2 builds include the ggml Vulkan backend** (validated on RTX 3060) and fall back to CPU when no Vulkan device exists; other platforms/engines do not enable it |
| `--quiet` | suppress progress output |

```bash
# Chinese song, embed lyrics into the MP3
echolrc transcribe "song.mp3" --model ggml-small-q5_0.bin --language zh --embed --out ./lyrics

# Whole album, all formats, wrap long lines at 26 characters
echolrc batch "D:/Music/Album" --model ggml-small-q5_0.bin --language zh --formats all --max-chars 26

# Convert reviewed LRC into subtitles
echolrc lrc lyrics/song.lrc --out lyrics/subs --formats srt,vtt,txt

# Embed into MP3 and verify
echolrc embed "song.mp3" lyrics/song.lrc
echolrc inspect "song.mp3"
```

When MP3 embedding is enabled, non-MP3 inputs still export lyrics and subtitles and report that tagging was skipped. MP3 tags are edited and read back on a temporary copy before the original is replaced. The desktop Pause button pauses after the current task. On Android, Cancel now requests interruption of the current copy, decode, or inference; a task is not marked complete before its outputs are written.

Config file: `%APPDATA%\EchoLRC\config.json` on Windows, `$XDG_CONFIG_HOME/echolrc/config.json` or `~/.config/echolrc/config.json` on Linux. Example: `echolrc config set threads=8 embedMp3=true language=zh formats=lrc,srt`. Model lookup order: next to the executable (`models/`), `resources/models/`, share directory, current directory, config directory.

## Desktop GUI

- **Dockable workspace (JetBrains-style tool windows)**: six `QDockWidget` panels — Project, Task queue, Transcription settings, Player, Timeline and Lyrics proofreading. By default the left column stacks Project above Task queue and the right column stacks the other four; drag any title bar to dock left/right/bottom, drop onto another panel to merge as tabs, or drag out to float as a separate window. Splitters resize freely; **Window (&W)** toggles panels (`Ctrl+Alt+1..6`) and offers **Reset layout**; layout and window geometry persist in `ui/dockState` / `ui/dockGeometry`.
- **Project directory**: choose any folder in the Project tool window to browse its sub-folders and supported audio (MP3 / WAV / FLAC / M4A) as a lazily-loaded tree; double-click audio (or right-click → Add to task queue) to enqueue it, right-click a folder to add it recursively; the last project is remembered.
- **Add work**: "＋ 音频文件" / "文件夹" buttons, drop files/folders onto the window, or enqueue straight from the project tree.
- **Auto-start & retry (v0.6.5.2)**: adding audio (button, drop, project tree) starts recognition automatically; clicking Start retries Failed/Cancelled tasks; running tasks can be cancelled and removed. Defaults: Chinese language, LRC + TXT, GPU acceleration, backup-before-write; MP3 embedding is split into **SYLT (synchronised, checked by default)** and **USLT (plain, optional)**; denoise and loudness-normalisation were removed from the desktop UI.
- **MP3 embedded lyrics**: the editor toolbar's "导入 MP3 歌词" button loads SYLT (preferred) or USLT lyrics from the current MP3. Every embedded write is read back and verified; mismatches retry up to 3 times and finally report `往 *.mp3 文件中导入歌词失败，原因：“…”`.
- **Model tiers**: new 模型分级 filter (轻量级 / 均衡主力 / 高精度 / 中文优化); the model list only shows models compatible with the selected engine. sherpa-onnx needs ONNX + tokens.txt, faster-whisper needs model.bin; the bundled ggml tiny is no longer offered to those engines.
- **Editor performance**: progress updates no longer rebuild the lyric table; cell edits update only the changed items; the offset row uses uniform heights and native spin-box arrows.
- **Settings**: engine, local model, language, CPU threads; output formats, MP3 embedding, backup, denoise, normalisation, GPU, translation. Engine hints and model tier/device advice are shown inline. No automatic engine switching.
- **Queue**: serial processing with live progress; pause/resume, clear, remove; retry is available in the library layer.
- **Player**: local playback of the selected task; seek slider.
- **Timeline**: each sentence is a block; click selects the matching row, hover shows timings and text.
- **Lyric editor**: double-click Start / End / Text cells; Merge next, Split, Apply offset; "重新导出" writes the selected formats using the edits.
- **Import model**: choose any local `ggml-*.bin` (or `.onnx` / `.gguf`) — copied into the library, collisions never overwrite (renamed `name-1.ext`).
- **Import LRC**: load an existing LRC as a finished task, review and re-export.
- **Export to folder**: writes text files only; does not touch the source audio.
- **Help → Diagnostics / About**: FFmpeg path, core capabilities, model directory.

JetBrains New UI-inspired dark/light themes (Fusion + stylesheet + custom-drawn combo boxes, check boxes and focus/hover states), instant 简体中文/English switch from the Settings menu, and an optional local diagnostic log (off by default).

## Android app

- **Permissions**: SAF is used to pick audio/models/export folders. The manifest has no `INTERNET` and no storage or microphone permission.
- **Model**: built-in `ggml-tiny-q5_1.bin` is copied from assets on first launch; "导入模型" imports multiple local `ggml-*.bin` / `.onnx` / `tokens.txt` files or a model-pack ZIP (SenseVoice ONNX is supported by the built-in sherpa-onnx engine; faster-whisper is desktop-only). Large models are downloaded from official links in `docs/MODEL_DOWNLOADS.md` and imported in one step.
- **Recognition**: the foreground service `RecognizeService` runs with an ongoing notification and processes the queue serially; Android 13+ notification permission is optional.
- **Audio**: `MediaBridge.convertToWav` decodes MP3/WAV/FLAC/M4A and resamples to 16 kHz mono 16-bit PCM through the bundled LGPL `libffmpeg.so`; `NativeCore.transcribeWav` calls whisper.cpp via JNI.
- **Review**: "校对歌词" opens a per-line editor (timestamps `mm:ss.xx` or `hh:mm:ss`, text); saving re-exports.
- **Export to folder**: "导出到文件夹" opens the SAF directory picker and writes LRC/SRT/VTT/TXT; if MP3 embedding is enabled, a tagged copy `<title>.tagged.mp3` (with USLT+SYLT) is also written there. The original SAF file is not modified.
- **Controls**: pause/resume, cancel all, clear finished. After a kill, interrupted "running" tasks become failed while finished results persist.
- **Device advice**: large/medium models are discouraged on phones; tiny/base or small-Q5 recommended; threads capped at 6 by default.
- Imported `.onnx` models (SenseVoice/Paraformer/Whisper ONNX) run with the built-in sherpa-onnx engine; faster-whisper is not available on Android.

## Models and tiers

Installers ship all inference engines/runtimes and only the bundled tiny model; **large model weights are obtained by the user from official Hugging Face direct links** (see `docs/MODEL_DOWNLOADS.md`; the app contains no network code). Import via GUI/CLI file or folder picker, or ZIP pack. Supported naming:

- whisper.cpp: `ggml-*.bin` (e.g. `ggml-tiny-q5_1.bin`, `ggml-base.bin`, `ggml-small-q5_0.bin`, `ggml-medium-q5_0.bin`, `ggml-large-v3-turbo-q5_0.bin`)
- sherpa-onnx: SenseVoiceSmall (`sherpa/sense-voice/`), Paraformer (`sherpa/paraformer-zh/`), Whisper ONNX (`sherpa/whisper-base/`); original Hugging Face folder names can be imported and are normalised automatically
- faster-whisper (desktop): CTranslate2 folders `faster-whisper/<name>/` with `model.bin` + `config.json` + tokenizer/vocabulary
- other: `.gguf` (shown, compatibility not guaranteed)

| File-name hint | Tier | Advice |
|---|---|---|
| `tiny`, `base` | Light | old devices, quick preview |
| `small`, `medium` | Balanced | general-purpose default |
| `large` | High accuracy | desktop only; not recommended on mobile |
| `sensevoice`, `sense-voice`, `paraformer` | Chinese-optimised | needs sherpa-onnx adapter |
| other / `.onnx` | Other / Balanced | user verifies compatibility |

`importModel` copies into the library; same-name collisions are renamed, never overwritten. The bundled `resources/models/ggml-tiny-q5_1.bin` (30.7 MB) comes from the whisper.cpp model collection (see `THIRD_PARTY_NOTICES.md`). It is a quick-start model with limited accuracy — in our test it transcribed Chinese speech into traditional Chinese and was fine for English short sentences; import larger models for real work.

## Inference engines

| Engine | Status | Notes |
|---|---|---|
| **whisper.cpp** | ✅ built-in real inference | MIT; shared C++ core; FFmpeg → 16 kHz mono → 5-minute chunks → `whisper_full` beam search with timestamps → timeline normalisation |
| **sherpa-onnx** | ✅ built-in | onnxruntime + sherpa-onnx C API loaded from the package (`sherpa-onnx-c-api.dll` / `.so`); SenseVoice, Paraformer and Whisper ONNX models |
| **faster-whisper / WhisperX** | ✅ built-in (desktop only) | embedded Python 3.12 + faster-whisper 1.2.1 + CTranslate2 4.9.4 + PyAV 15.1.0 in Windows/Linux packages; optional `ECHOLRC_FASTER_WHISPER_CMD` external command still overrides |

Engines are decoupled: the UI/service layer only calls `transcribeFile` / `transcribeStandardWav`. Adding an engine means implementing the external protocol or an internal adapter like `runWhisperEngine`. The engine is always chosen manually; unavailable engines show the reason.

## Output formats and embedded MP3 lyrics

- **LRC**: `[mm:ss.xx]text`, optional `[ti:] [ar:] [al:] [by:] [offset:ms]`; parser accepts multiple time tags per line, `[mm:ss:xx]` old-style, `hh:mm:ss.xxx`. 10 ms resolution.
- **SRT**: index / `hh:mm:ss,mmm --> hh:mm:ss,mmm` / text / blank line.
- **VTT**: `WEBVTT` header, dot milliseconds, HTML-escaped text (`& < >`).
- **TXT**: UTF-8 with BOM, one sentence per line (Windows Notepad friendly).
- **MP3**: TagLib 2.1.1 writes ID3v2.4 with
  - `USLT` (UnsynchronizedLyricsFrame): full LRC text, description `EchoLRC`, UTF-8;
  - `SYLT` (SynchronizedLyricsFrame): absolute millisecond timestamps, type Lyrics;
  - original MP3 is backed up to `.bak` before the first write (numbered if needed); old SYLT frames are replaced by the new lyrics; previous USLT frames are kept;
  - verify with `echolrc inspect` (tested: 2 Chinese lines, timings and text correct).

Enabling embedding for non-MP3 files returns a Chinese error from the core; Android skips it and explains.

## Privacy and offline guarantees

- No HTTP/socket code in the core, CLI, GUI or Android app; the Android manifest declares no `INTERNET` (only `FOREGROUND_SERVICE`, `FOREGROUND_SERVICE_DATA_SYNC`, optional `POST_NOTIFICATIONS` and AndroidX's internal receiver permission).
- No account, telemetry, ads, remote kill switch, or content filtering.
- Data stays local: Windows config in `%APPDATA%\EchoLRC`; Linux config in `~/.config/echolrc`; Android everything under `/data/data/com.lymemm.echolrc/files` until you export via SAF.
- Temp pre-processing WAVs go to `<system temp>/echolrc-<pid>-<timestamp>/` and are deleted after recognition (falls back to `./echolrc-tmp-<pid>` if temp is not writable).
- Models come from the bundle or the user; nothing is downloaded.

## Building from source

**The complete step-by-step environment / configuration / compile / run / test / package guide is [docs/BUILD.md](docs/BUILD.md).** Short version:

| Target | Toolchain (tested) |
|---|---|
| Windows core + CLI | Visual Studio 2022 (MSVC 14.44), CMake 3.31, Ninja, FFmpeg on PATH |
| Windows GUI | Qt 6.11.2 (mingw_64, Widgets + Multimedia + Network), MinGW 13.1, CMake 3.30, Ninja, `windeployqt`, `rc.exe` or `windres` |
| Linux CLI | GCC/Clang natively; or Zig 0.15.1 cross-compile from Windows (`cmake/toolchains/zig-linux-*.cmake`) |
| Android | JDK 17+ (tested JDK 25), Android SDK compileSdk 37 + build-tools 36.0.0, NDK r27, Gradle 9.8.1 (wrapper) |
| Packaging | NSIS 3.11, nFPM 2.49.2, Python 3.10+ standard library |

All C/C++ third-party sources are vendored (`third_party/`): whisper.cpp/ggml, TagLib 2.1.1, utfcpp, nlohmann/json; Android prebuilt FFmpeg (`third_party/ffmpeg-android/`). No network is needed to fetch sources.

```powershell
# Windows core + CLI + tests (MSVC + Ninja)
cmake -S . -B build-win -G Ninja -DCMAKE_BUILD_TYPE=Release -DECHOLRC_BUILD_GUI=OFF -DECHOLRC_BUILD_TESTS=ON
cmake --build build-win --target echolrc-cli echolrc-tests -j 8
.\build-win\echolrc-tests.exe

# Windows GUI (MinGW + Qt)
cmake -S . -B build-gui -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=D:/Qt/6.11.2/mingw_64 -DECHOLRC_BUILD_TESTS=OFF
cmake --build build-gui --target echolrc-gui echolrc-cli -j 8
```

Add `Qt\Tools\mingw1310_64\bin`, `Qt\6.11.2\mingw_64\bin`, `Qt\Tools\CMake_64\bin`, `Qt\Tools\Ninja` to PATH first. Paths with Chinese characters or `&` can break Gradle, `windres` child processes and CMake wrappers — clone to an ASCII-only path (e.g. `E:\dev\echolrc`) for builds.

```bash
# Android
cd android && ./gradlew --offline assembleDebug      # or without --offline to resolve Maven deps once
# app/build/outputs/apk/debug/app-debug.apk
```

The JNI native libraries are built with the NDK CMake toolchain from `android/app/src/main/jni/CMakeLists.txt` (which includes the root CMake project to build `libasrcore.so` and `libecholrc_jni.so`); copy them plus `third_party/ffmpeg-android/lib/libffmpeg.so` and NDK `libc++_shared.so` into `android/app/src/main/jniLibs/arm64-v8a/`. Detailed commands in [docs/BUILD.md](docs/BUILD.md) and [docs/ANDROID_BUILD.md](docs/ANDROID_BUILD.md).

```powershell
# Linux packages (nFPM via the Python driver)
python scripts/linux/build_packages.py --x86-cli build-linux/echolrc-cli --arm64-cli build-linux-arm64/echolrc-cli --models resources/models --out dist/linux --nfpm C:\tools\nfpm.exe
```

## Verified and not yet verified

Actually exercised on the build machine:

| Check | Result |
|---|---|
| Core unit tests (`echolrc-tests`) — time formats, LRC round-trips, editing, normalisation, model tiers, config, import, export, diagnostics | ✅ all assertions pass ("全部单元测试通过") |
| Real whisper.cpp inference (Windows MSVC build + ggml-tiny-q5_1.bin) | ✅ Chinese MP3 4.85 s → 2 segments 「今天天氣很好」「我們一起去公園散步吧」; English M4A 9.35 s → 1 segment; **batch mode 7/7 files succeeded**; after the abort-callback fix the same holds on Debian 13 |
| MP3 ID3v2 USLT + SYLT write/read | ✅ `embed` then `inspect`: USLT full LRC + SYLT 2 lines with timings; `.bak` created |
| Windows GUI rendering | ✅ v0.6.5.2 `--screenshot` at 1420×880 (dark + light/en + 900×580 narrow + tabbed/custom): six dockable tool windows (Project tree, Task queue, settings, Player, Timeline, Lyrics proofreading) all render and persist; dock/tab/float/hide layout round-trips via isolated `ui/dockState`. No vision model available for aesthetic review; real mouse-drag feel should be confirmed by a human |
| Windows installer | ✅ NSIS 3.11 built `EchoLRC-0.6.3-win64-setup.exe` (~977 MiB / 1,025,295,521 bytes; 7-Zip verifies `Everything is Ok`, 5960 files; the GUI/CLI include the ggml Vulkan backend + Qwen3-ASR Q8_0, RTX 3060 GPU inference validated in 0.6.3); staging has GUI/CLI, FFmpeg, sherpa-onnx DLLs, embedded Python 3.12 + faster-whisper runtime, Qwen3-ASR-0.6B-Q8_0 (850,423,456 bytes) + silero-vad-v6.2-F32.gguf + transcribe.cpp runtime DLLs, tiny fallback model. ⚠️ silent-install verify not run here (non-admin sandbox); double-click install→run→uninstall recommended on a normal desktop |
| Android APK | ✅ v0.6.3 `EchoLRC-0.6.3-arm64-v8a-release.apk` (666,636,673 bytes, release-signed v2/v3; bundles Q4_K_M 590MB + Silero VAD + transcribe.cpp arm64 .so); `aapt dump badging`: versionCode 12, versionName 0.6.3, arm64-v8a, no INTERNET permission. ⚠️ The 0.5.0 APK was installed/cold-started on a physical tablet (25079RPDCC / Android 17); at 0.6.3 packaging time `adb devices` showed no device, so the 0.6.3 APK was only statically verified (apksigner/aapt); the Vulkan GPU path was validated separately through the Windows CLI on an RTX 3060 |
| Linux x86_64 ELF | ✅ Zig cross-compiled, ELF64 x86_64, max GLIBC symbol 2.27; **installed and run in a real Debian 13 (trixie) x86_64 VM** |
| Linux ARM64 ELF | ✅ Zig cross-compiled with `-DGGML_CPU_REPACK=OFF`, ELF64 AArch64 (machine 183) |
| Linux deb/rpm | ✅ 4 packages built; deb ar members/control/files parsed (amd64/arm64, Depends: ffmpeg, postinst, `/usr/bin/echolrc-cli`, symlink `/usr/bin/echolrc`, model, docs); rpm lead/header valid and arch strings present. ✅ **`sudo dpkg -i echolrc_0.6.5.2_amd64.deb` on Debian 13 succeeded**; `echolrc doctor`, Chinese MP3 and explicit zh/en transcription, `batch` with mixed MP3/FLAC/M4A (`--language auto`, 3/3, nested output, LRC+SRT), `lrc` conversion, `config set/show`, `embed` + `inspect` (USLT+SYLT, `.bak`) all passed on the VM. ⚠️ ARM64 packages and RPMs were not run on matching machines |

Not done / not exercised:

- Running Linux GUI, ARM64 Linux packages, or releasing the RPMs on a real RPM-based system (only the x86_64 deb was installed/run on a real Debian VM).
- Fully automated Windows installer install/uninstall flow (see above).
- Android on a real device/emulator (the host has an x86_64 AVD image but `avdmanager` rejected the bundled JDK and the app is arm64-only).
- Real sherpa-onnx on Linux/Android and faster-whisper on Linux (runtimes are bundled and archives checked, but no Linux/Android real-machine run was possible in this environment).
- Vocal separation runtime (hook/config only).
- Real Wayland compositor session behaviour (decorations/input method/fractional scaling) and audio playback of the Linux GUI; CI covers compile, startup, offscreen rendering.

## Packaging and releases

- Windows: `packaging/windows/installer.nsi` (NSIS MUI2) → `dist/EchoLRC-0.6.5.2-win64-setup.exe` (copy also kept in `dist-win/` during staging).
- Linux: `scripts/linux/build_packages.py` → `dist/linux/echolrc_0.6.5.2_amd64.deb`, `echolrc_0.6.5.2_arm64.deb`, `echolrc-0.6.5.2-1.x86_64.rpm`, `echolrc-0.6.5.2-1.aarch64.rpm`, `SHA256SUMS-linux.txt`.
- Android: `dist/android/EchoLRC-0.6.5.2-arm64-v8a-debug.apk` (~61 MB, debug signed; use your own release keystore before publishing).
- Checksums: `dist/SHA256SUMS.txt`.
- Git tags: `v0.4.0-src` (core stage) and `v0.4.0` (full delivery). Release notes: [docs/RELEASE_NOTES.md](docs/RELEASE_NOTES.md). CI examples: `.github/workflows/`.
- Published: [github.com/lymemm/EchoLRC](https://github.com/lymemm/EchoLRC) — current [Release v0.6.5.2](https://github.com/lymemm/EchoLRC/releases/tag/v0.6.5.2) with all six packages and `SHA256SUMS.txt` attached.

## Repository layout

```
├─ CMakeLists.txt                  top-level CMake build entry
├─ include/echolrc/                public C++ API
├─ src/
│  ├─ core/                        recognition core, models/config, timeline, FFmpeg, export & tags
│  ├─ service/                     task queue service layer
│  ├─ cli/                         echolrc-cli
│  └─ gui/                         Qt6 desktop app (main window, player, preferences, logging)
├─ android/                        Android Gradle project (Java UI + JNI)
├─ resources/
│  ├─ models/                      tiny model (tracked); local Qwen Q8_0 + Silero VAD (large files not tracked)
│  └─ windows/                     app.rc/app.res, icons
├─ packaging/                      Windows NSIS, embedded engine adapters & licences
├─ scripts/                        per-platform build/package helpers (windows/linux/android/macos)
├─ cmake/toolchains/               Zig Linux cross-compilation toolchains
├─ tools/                          local Windows build batch files
├─ tests/                          unit tests, CLI smoke test, fixture audio
├─ docs/                           architecture/build/packaging/Android/models/release notes/screenshots
├─ third_party/                    third-party sources & prebuilt libs (whisper.cpp/ggml/taglib/ffmpeg-android, …)
├─ model-manifest/                 built-in model manifest (builtin-model.json: file names/size/SHA; shared by Android/desktop/CI)
├─ dist/                           release artifacts (not tracked): all v0.4.0–v0.6.5.2 packages + current checksums
│  ├─ android/                     APKs for every version
│  └─ linux/                       per-version deb/rpm/GUI ELF + SHA256SUMS-linux.txt
├─ .github/workflows/build.yml     CI
└─ README.md / README.zh-CN.md / LICENSE / THIRD_PARTY_NOTICES.md / AGENTS.md
```

> `build*/`, `dist-win/`, `test-out/` and `dist/linux/.work/` are generated build/package staging directories that can be recreated from scripts; they are cleaned up and not tracked.

## Limitations and roadmap

- Recognition uses whisper.cpp sentence-level timestamps; word-level alignment (WhisperX) is not built in.
- 5-minute chunking currently has no overlap; long-audio accuracy relies on whisper.cpp's per-chunk timestamps plus global offset.
- GPU: Windows 0.6.5.2 builds ship the ggml Vulkan backend (`ECHOLRC_WITH_VULKAN=ON`, Vulkan SDK 1.4.370.0) and were validated on an RTX 3060; CUDA is not built in, sherpa-onnx / faster-whisper GPU paths are unverified.
- Vocal separation and hot-word dictionaries are hooks/config (`separationCommand`, `--prompt`) rather than complete features.
- Linux deb/rpm packages still contain the CLI only; the Qt GUI ships as the standalone ELF `EchoLRC-0.6.5.2-linux-x64-gui` (built by CI, requires system Qt 6.4+).
- Windows bundled FFmpeg is a GPL shared build (from BtbN); replace it with your own LGPL build if needed.
- Android build is debug-signed and debuggable; use a release keystore before distributing.
- Fixed before release: the whisper abort callback mistakenly tested `std::function::operator bool` instead of calling the callback, which made all GUI/batch queues fail with `-6`; `whisper_full`'s `detect_language` is detect-only and must stay `false` for normal auto language handling; deb `postinst` must use LF and the `echolrc` symlink must be package-relative. Details: [docs/RELEASE_NOTES.md](docs/RELEASE_NOTES.md).
- Not tested on real phones/tablets or a real Linux desktop.
- Model quality: tiny can output traditional Chinese or miss sentences; import larger models and proofread.

## Licence

- EchoLRC itself: **GPL-3.0-or-later** — see [LICENSE](LICENSE).
- Third-party components and their licences: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
- EchoLRC is a local technical tool; responsibility for how you use it and for audio content rests with the user.
