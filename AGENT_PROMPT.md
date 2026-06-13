# One-Shot Build: Audio-First Walking Sim — First Playable

## Mission

Build a complete, runnable first version of an audio-first walking simulator in this repo (`audio_game/`). The deliverable is a Windows executable: launch it, put on headphones, and walk around a dark outdoor space containing a few static objects (trees, boulders, a creek) with binaurally spatialized sound sources. Visuals are minimal and proprioceptive: near-blackness, a faint wireframe world, objects flash bright when you bump into them, the ground glows under your feet, footsteps change sound by surface.

Everything you need is already in this folder. Do not reference any files outside it.

## Required reading (in this order, before writing any code)

1. `AUDIO_GAME_ASSESSMENT.md` — game concept, engine choice rationale
2. `FIRST_STEP_PLAN.md` — architecture decisions you must follow (threading model, coordinate mapping, repo layout)
3. `engine/include/xyzpan/Engine.h` and `engine/include/xyzpan/Types.h` — the audio engine's public API and `EngineParams`
4. `engine/docs/ARCHITECTURE.md` — engine design overview
5. `engine/docs/CODEBASE_DEEP_DIVE.md` — consult as needed for DSP details (it documents the engine in depth; skim, don't read linearly)

## Hard constraints

1. **Do not modify anything under `engine/`.** It is a vendored, verbatim snapshot of a working DSP library (see `engine/VENDORED_FROM.md`). It compiles standalone with its own CMakeLists.txt (C++20, zero external dependencies). Integrate with it through `EngineParams` and the public API only. If something seems impossible without an engine change, find a game-side workaround and document it in your final report.
2. **No allocation, no locks, no file I/O, no logging in the audio callback.** All buffers and engine instances are prepared at startup.
3. **No JUCE, no heavyweight frameworks.** Dependency list is fixed: SDL3, glm, miniaudio. Nothing else (no nlohmann — the scene is hardcoded in C++ for this version).
4. **No asset files.** All placeholder sounds are procedurally synthesized at startup (recipes below). The exe must run from a bare directory.

## Build system

- Root `CMakeLists.txt`: C++20, `cmake/CPM.cmake` already present. Subdirs: `engine/`, `game/`.
- Dependencies via CPM:
  - `gh:libsdl-org/SDL#release-3.2.14` — set `SDL_SHARED OFF`, `SDL_STATIC ON`, `SDL_TEST_LIBRARY OFF`
  - `gh:g-truc/glm#1.0.1`
  - `gh:mackron/miniaudio#0.11.21` — fetch with `DOWNLOAD_ONLY YES`, add its directory as an include path, compile the implementation in exactly one translation unit (`#define MINIAUDIO_IMPLEMENTATION`)
- OpenGL 3.3 core profile. Windows only exposes GL 1.1 headers, so write a small hand-rolled loader: declare the ~30–40 GL function pointers you actually use and resolve them with `SDL_GL_GetProcAddress` after context creation. Do not add glad or GLEW.
- Target: `audio_game.exe`, built with `cmake -B build -DCMAKE_BUILD_TYPE=Release` + `cmake --build build --config Release` under MSVC.
- Keep all GL usage within the WebGL2/GLES3-compatible subset (line primitives, no `glPolygonMode`, no geometry shaders) — a web port is planned.

## Repo layout to create

```
game/
  CMakeLists.txt
  src/
    main.cpp            # SDL init, GL context, main loop, CLI flags
    GLLoader.h/.cpp     # hand-rolled GL 3.3 function loading
    AudioDevice.h/.cpp  # miniaudio device wrapper; owns the callback
    AudioWorld.h/.cpp   # owns all Sources; renders the master mix
    Source.h/.cpp       # one emitter: engine instance + sound buffer + state
    ParamBuffer.h       # lock-free double-buffer for EngineParams handoff
    Sounds.h/.cpp       # procedural placeholder sound synthesis
    Player.h/.cpp       # movement, capsule collision, footstep logic
    Scene.h/.cpp        # hardcoded world: objects, colliders, emitters, materials
    Renderer.h/.cpp     # wireframe rendering, flash/glow effects
```

## Audio engine integration (follow exactly)

Each sound source owns one `xyzpan::XYZPanEngine` instance. Lifecycle: `prepare(sampleRate, maxBlockSize, initialParams)` at startup → per audio block: `setParams(snapshot)` then `process(...)`.

**Neutralize unused engine features via `EngineParams`** (never by editing engine code):
- `swarmNodeCount = 1` (only node 0 processes — verified)
- All LFO depths (`lfoXDepth/lfoYDepth/lfoZDepth`) and all stereo-orbit depths = 0
- `testToneEnabled = false`, `stereoWidth = 0`
- `process()` aux pointers = `nullptr`
- Tempo-sync fields: leave at defaults

**Coordinates.** Engine convention: X = right, Y = forward, Z = up. Adopt this for the game world directly (the renderer applies one fixed rotation to map to GL's Y-up clip space). Pass positions in **world meters**:
- `params.x/y/z` = source world position (meters)
- `params.listenerX/Y/Z` = player world position (meters)
- `params.listenerYaw/Pitch` = camera yaw/pitch in radians, `listenerRoll = 0`
- `params.sphereRadius = 35.0f` (the audible radius — distance attenuation reaches its −72 dB floor there; sources beyond it are effectively silent)
- `params.distDelayMaxMs = 35.0f / 343.0f * 1000.0f` (≈102 ms — physically correct propagation delay at the sphere edge, gives realistic doppler)

**Caution:** azimuth/elevation/distance cues derive from the spherical conversion (`Coordinates.cpp`) and are scale-safe. But before finalizing, check in `Engine.cpp` whether any cue (e.g., the comb bank's Y-driven blend or the pinna Z mapping) consumes raw axis values assuming a [-1, 1] range; if so, feed that path a direction-normalized value via whatever params control it, or accept the saturation and note it. Do not guess — read the code.

**Reverb/ER settings for an outdoor scene:** `verbWet ≈ 0.06`, `verbDecay` short, `erEnabled = false` (the ER model is a 6-wall room — wrong for outdoors). Tune by ear via the render test.

**Threading (from `FIRST_STEP_PLAN.md` §3):**
- Game thread, per frame, per source: build a full `EngineParams` snapshot, publish via `ParamBuffer` (double buffer + atomic index flip; reader copies the active slot at block start). The engine's internal smoothers absorb the 60 Hz → block-rate quantization.
- Audio callback: enable FTZ/DAZ (`_MM_SET_FLUSH_ZERO_MODE`, `_MM_SET_DENORMALS_ZERO_MODE`) at entry. For each active source: read params, `setParams`, advance its sound buffer, `process` into scratch, accumulate into master L/R with per-source gain ≈ 0.5. Then soft-clip the master (`tanh` or similar), interleave, write to device.
- miniaudio may request arbitrary frame counts — process in chunks of ≤ `maxBlockSize` (prepare engines with 512).
- Request 48 kHz stereo but use whatever sample rate the device actually gives (pass the real rate to `prepare()` and to all sound synthesis).
- `XYZPanEngine` is non-copyable: hold sources as `std::vector<std::unique_ptr<Source>>`, fully built before the device starts.

## The scene (hardcode in `Scene.cpp`)

A roughly 40×40 m glade, ground at z = 0:
- **6–8 trees**: trunk = wireframe cylinder (~0.4 m radius, ~2 m tall), canopy = wireframe cone above it. Collider: vertical cylinder. Scattered positions.
- **3 boulders**: wireframe boxes or low icosahedra, ~1 m. Collider: AABB.
- **A creek**: a ~2 m-wide strip crossing the glade (no collider), marked by a faintly glowing band on the ground. Ground within ~3 m of the creek is material `stone`; everywhere else is `grass`.
- **Sound emitters:**
  - 2 × water loops placed along the creek (continuous)
  - 3 × birdsong placed in tree canopies (~3 m up)
  - 1 × wind, fixed high above the glade center (~10 m up), low gain
  - Footsteps: one-shot voices at the player's feet (see below)

## Procedural placeholder sounds (`Sounds.cpp`)

Synthesize at startup into mono float buffers at the device sample rate. Make loops seamless (crossfade the tail into the head or design with matching endpoints):

- **Water** (~8 s loop): white noise → lowpass around 1–2 kHz, with 2–3 slow LFOs modulating amplitude and filter cutoff to give a burbling motion. Layer a quieter, brighter noise band for sparkle.
- **Birdsong** (~45–60 s loop, different seed per emitter): mostly silence; at randomized intervals, short chirp phrases — sine sweeps (3–8 kHz, 30–120 ms) with sharp attack/decay envelopes, grouped 2–5 per phrase, slight FM/vibrato. Baking the randomness into the buffer avoids any runtime scheduling.
- **Wind** (~12 s loop): noise → gently resonant bandpass around 300–800 Hz with slow random-walk modulation of cutoff and gain.
- **Footsteps** (8–10 one-shot variants per material, 150–250 ms each):
  - *grass*: soft noise burst, lowpassed ~3 kHz, fast attack, ~150 ms decay, slight crunch (a few tiny secondary bursts)
  - *stone*: sharper/clickier — shorter, brighter (lowpass ~6 kHz), small pitch-down thump layered under it
  - Randomize variant choice, gain (±2 dB), and playback rate (±5%) per step.

**Footstep voices:** pre-build a pool of ~6 dedicated one-shot sources (engines prepared at startup). Game thread triggers a step every ~0.75 m of horizontal travel: pick a free pool voice, assign the variant buffer and the player's foot position via the same `ParamBuffer` route plus an atomic trigger flag the callback consumes. Voice frees itself when the buffer ends.

## Player & visuals

**Movement:** WASD relative to yaw, mouse look (pointer captured; ESC releases the mouse, second ESC quits), walk speed ~1.6 m/s, hold Shift ~3 m/s. Eye height 1.7 m. Capsule (radius 0.35 m) vs cylinder and AABB colliders with slide response. No jumping, no gravity beyond staying on the ground plane.

**Rendering — dark, proprioceptive:**
- Clear color near-black (#050508)
- Ground: distance-faded grid lines, very dim
- All objects: wireframe at ~8% brightness by default — just barely visible
- **Bump flash:** on collider contact, that object's wireframe jumps to full brightness (give trees/boulders distinct colors) and decays exponentially over ~400 ms
- **Ground glow:** soft additive disc (~1 m radius) under the player, following movement; brighten it briefly on each footstep
- Creek band: faint slow-pulsing glow
- **Tab**: debug toggle to render everything at full brightness (for verification)
- **F1**: print stats to console once per second — FPS, active voices, audio CPU% (time spent in the callback as a fraction of block duration)

## CLI flags (required — these are your verification hooks)

- `--render-test`: no window, no audio device. Build the scene, simulate a scripted listener walk (e.g., start 15 m from the creek, walk past a tree to the water over 10 s, head turning), render 10 s of audio offline through the full mix path, write `render_test.wav` (stereo float or 16-bit), print peak level / RMS / NaN check / per-block CPU estimate, exit 0 on success, non-zero on any NaN or silence.
- `--auto-exit N`: run normally but quit cleanly after N seconds (for smoke-testing the windowed path).

## Verification protocol (do all of this before declaring done)

1. Clean Release build succeeds with no warnings-as-errors issues.
2. `audio_game.exe --render-test` exits 0; `render_test.wav` exists, is non-silent, peak < 1.0, no NaNs. Inspect the printed stats.
3. `audio_game.exe --auto-exit 5` exits 0 (window opens, runs, closes cleanly).
4. Listen-readiness: in the render test script, ensure the walk path passes *left* of one sound source so azimuth movement is verifiable in the WAV by channel asymmetry.
5. Final report: how to build, how to run, the controls, what each sound is, any deviations from this spec and why, and known issues.

## Known gotchas (read before coding)

- `process()` signature includes `auxL/auxR` — pass `nullptr`.
- `prepare()` takes `initialParams` — pass the source's real starting params so smoothers don't ramp from defaults; also call `snapListenerRotation()` after prepare with the initial camera yaw/pitch.
- `setParams()` exactly once per block, before `process()`.
- Engine accepts 1 input channel: pass an array of one pointer with `numInputChannels = 1`.
- Each engine preallocates 16 node pipelines (~1–2 MB) and a private FDN reverb. With ~12 sources this is fine — accepted POC waste, do not optimize it.
- Per-engine reverbs all running: keep `verbWet` low or zero on footstep voices to avoid smear.
- The sum of ~12 sources can clip — that's what the per-source gain and master soft clip are for.
- MSVC: the engine's CMakeLists already sets `/arch:AVX2 /fp:fast` for Release on its own target; don't fight it.

Work autonomously start to finish. Where this spec is silent, choose the simplest thing that serves the acceptance criteria. Build, verify, fix, re-verify — do not report done until the verification protocol passes.
