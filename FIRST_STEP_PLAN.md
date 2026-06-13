# First Step Implementation Plan — POC Runtime

> Written 2026-06-12. Companion to `AUDIO_GAME_ASSESSMENT.md` §8.
> Goal: prove the core loop — walk through a space and hear xyzpan's binaural rendering respond in real time — before any investment in the multi-source refactor, Steam Audio, or content.

---

## 0. Ground Rules

1. **`C:\Users\Luke\Desktop\programming\xyzpan` is read-only.** The engine is *vendored* (copied) into this repo, never referenced in place, never modified at the source.
2. **Only build what the current milestone needs.** No ECS, no material system, no editor. The fallback to Godot exists precisely so we can afford this discipline.
3. **No allocation, no locks, no logging in the audio callback.** Same contract the engine already enforces internally.

---

## 1. Engine Vendoring

Copy verbatim:

```
xyzpan/engine/include/  →  audio_game/engine/include/
xyzpan/engine/src/      →  audio_game/engine/src/
xyzpan/engine/CMakeLists.txt → audio_game/engine/CMakeLists.txt
```

- Keep the `xyzpan` namespace and `xyzpan_engine` target name. Renaming buys nothing and breaks diffability against upstream.
- Record the xyzpan git commit hash the copy was taken from in `engine/VENDORED_FROM.md` (one line: hash + date). Until the M5 voice refactor, upstream fixes can be re-synced by re-copying; after M5 the copy intentionally diverges and the file documents the fork point.
- **Nothing is stripped at copy time.** Tempo sync, test tone, swarm, aux bus all stay — they're neutralized through `EngineParams` defaults instead (see §3). Stripping happens during the M5 refactor when the per-voice chain is extracted, not before. This keeps M1 zero-DSP-risk.
- The engine's own `CMakeLists.txt` already builds standalone (no JUCE, C++20, AVX2 release flags). It should compile unmodified.

---

## 2. Repo Layout & Build

```
audio_game/
├── CMakeLists.txt              # root: C++20, CPM, subdirs
├── cmake/CPM.cmake             # copy from xyzpan/cmake/
├── engine/                     # vendored xyzpan_engine (see §1)
├── game/
│   ├── CMakeLists.txt
│   └── src/
│       ├── main.cpp            # SDL3 init, GL context, fixed-timestep main loop
│       ├── AudioDevice.h/.cpp  # miniaudio device wrapper, owns the callback
│       ├── AudioWorld.h/.cpp   # owns all Sources, renders the master mix
│       ├── Source.h/.cpp       # one emitter: engine instance + loop buffer + param snapshot
│       ├── ParamBuffer.h       # lock-free double buffer for EngineParams handoff
│       ├── Player.h/.cpp       # position, yaw/pitch, WASD+mouse, capsule collision (M3)
│       ├── Level.h/.cpp        # JSON load: room AABBs, emitter placements, materials
│       └── Renderer.h/.cpp     # GL 3.3: grid, wireframe boxes, flash quads, glow disc
├── assets/
│   ├── sounds/                 # WAV loops: creek, birds, frogs, wind, drone
│   └── levels/test_room.json
└── docs/
```

**Dependencies via CPM** (root `CMakeLists.txt`):
- `gh:libsdl-org/SDL` (release-3.x tag) — window, input, GL context
- `gh:mackron/miniaudio` — single header; device + WAV/FLAC/MP3 decode
- `gh:g-truc/glm#1.0.1` — same version xyzpan uses
- `gh:nlohmann/json` — level files

No JUCE, no Catch2 initially (add Catch2 back when the M5 refactor needs DSP regression tests — xyzpan's `tests/` show the pattern).

---

## 3. Audio Architecture (POC)

### Per-source = one full `XYZPanEngine`

Each `Source` owns an engine instance. Features are neutralized via params, not code edits:

| Param | Value | Effect |
|-------|-------|--------|
| `swarmNodeCount` | 1 | Only node 0's pipeline processes (verified: `Engine.cpp` loops over `activeNodeCount`) |
| `lfoXDepth/YDepth/ZDepth`, orbit depths | 0 | No autonomous movement |
| `testToneEnabled` | false | Input comes from the loop buffer |
| aux pointers to `process()` | nullptr | Aux bus inactive |
| `lfo*TempoSync`, `hostBpm` etc. | false / defaults | No DAW, ignored |

**Known accepted waste:** each engine preallocates 16 node pipelines (memory, ~1-2 MB/engine dominated by delay lines) and runs a private FDN reverb (CPU). Fine at ≤25 sources. The M5 refactor replaces this with a per-voice lite chain + one shared reverb bus — *out of POC scope, do not start it early.*

### Threading model

```
game thread (60 Hz)                        audio thread (callback, ~256-512 frames)
─────────────────                          ─────────────────────────
per frame, per source:                     per block, per source:
  build EngineParams                         params = ParamBuffer.read()   // latest snapshot
  (positions, listener pose)                 engine.setParams(params)
  ParamBuffer.write(params)   ──────────▶    engine.process(loopSamples, L, R, null, null, n)
                                             accumulate into master L/R
                                           master: soft-clip, write to device
```

- `ParamBuffer`: double buffer + atomic index. Writer fills the inactive slot, flips. Reader copies the active slot at block start. `EngineParams` is a plain ~600-byte struct — a copy per block per source is nothing. The engine's internal smoothers (already tuned for click-free position/rotation changes at block rate) absorb the 60 Hz → block-rate quantization.
- Set FTZ/DAZ (`_MM_SET_FLUSH_ZERO_MODE` / `_MM_SET_DENORMALS_ZERO_MODE`) at callback start — long reverb tails breed denormals.
- Loop buffers: mono, fully decoded to float at load via `ma_decoder`. No streaming in the POC.
- Master sum → `tanh`-style soft clip → interleave → device. Headphones assumed; no downmix logic.

### Coordinate mapping

Engine convention: **Y = front, Z = up**, positions normalized to [-1, 1] inside `sphereRadius`; listener pose passed via `listenerX/Y/Z` (same normalized space) + `listenerYaw/Pitch/Roll` (radians). The "scaled by R in processor" note in `Engine.h` means the *caller* divides by R — the game replicates that:

```
R = audible radius in meters (start: 30 m, tune by ear)
params.x = sourceWorld.x / R        params.listenerX = playerWorld.x / R
params.y = sourceWorld.y / R        params.listenerY = playerWorld.y / R
params.z = sourceWorld.z / R        params.listenerZ = playerWorld.z / R
params.listenerYaw = cameraYaw      params.listenerPitch = cameraPitch
params.sphereRadius = R-matched value (controls distance-curve scaling — verify against plugin's mapping in M1)
```

Game world axes adopt the engine's convention directly (Y-forward, Z-up) to avoid a permanent mental-translation tax. The renderer adapts (GL is Y-up; one fixed rotation in the view matrix).

Distance attenuation hits its -72 dB floor at the sphere boundary — sources beyond R are inaudible. That's the de-facto culling radius until real voice management exists (M5).

---

## 4. Milestones

### M0 — Scaffold (≈1-2 days)
- Root CMake + CPM deps fetch and build on MSVC
- SDL3 window, GL 3.3 core context, dark clear color
- Wireframe ground grid (distance-faded lines), free-fly FPS camera (WASD + mouse look, no collision)
- miniaudio device opens at 48 kHz stereo, callback outputs silence
- Frame loop: fixed-timestep update, simple frame timer readout

**Done when:** smooth mouse-look over a wireframe grid, audio device confirmed running.

### M1 — First voice (≈2-3 days) ← *the milestone that proves everything*
- Vendored engine compiles and links into the game target
- One `Source`: looping mono WAV (creek or bird loop), fixed world position, marked by a small wireframe diamond
- `ParamBuffer` handoff, coordinate mapping, listener pose from camera
- Walk around / past / under the source on headphones

**Done when:** azimuth tracks head rotation smoothly with no zipper noise, distance attenuation + air absorption read correctly on approach, doppler is audible on a fast strafe-by, elevation cue changes when walking under an elevated source.
**This is the go/no-go gate for the whole project.** If real-time game-context binaural doesn't convince here, stop and re-tune before building anything else.

### M2 — Polyphony + CPU reality check (≈2 days)
- `Level`: JSON with emitter list (position, sound file, gain, loop) + room AABBs (used by M3)
- 8-10 simultaneous emitters with distinct loops
- Master mix + soft clip
- CPU instrumentation: time `AudioWorld::render` per block, report as % of block budget (`numSamples/sampleRate`); on-screen or console at 1 Hz
- Measure at 10 / 25 / 50 sources (duplicate emitters), note the numbers in `docs/cpu_baseline.md`

**Done when:** 10+ sources stable with no underruns, and we have hard numbers telling us how urgent the M5 lite-path/shared-reverb refactor is.

### M3 — Body & proprioception (≈3-4 days)
- Player capsule vs room AABB collision (slide response)
- Wall flash: on contact, the touched face's wireframe brightens and decays over ~300 ms
- Ground glow: soft disc under the player, follows movement
- Footsteps: timer-driven by movement speed, sound chosen by floor material tag from the level JSON (2 materials suffice: stone, grass), each step a one-shot `Source` at the feet

**Done when:** walking the test room *feels located* — you bump a wall, see it, and the footstep material changes as you cross a boundary.

### M4 — Occlusion probe (stretch, ≈1-2 days)
- Segment test (source → listener) vs room AABBs
- When blocked: externally drive `airAbsMaxHz`/`airAbs2MaxHz` down and reduce a per-source gain on the game side, smoothed over ~100 ms
- Explicitly crude. Its real purpose is design input for M5: occlusion wants to be a first-class engine input (a per-voice occlusion amount with its own filter stage), not a param-hijack.

**Done when:** stepping behind a wall audibly muffles a source; notes captured on what the engine API should look like.

---

## 5. After the POC (sequenced, not started)

- **M5 — Voice refactor:** extract `setNodeBlockCoefficients` + `processNodeSample` logic from `Engine.cpp` into a `GameVoice` (doppler → mono EQ → binaural → chest → floor → distance, optional comb/ER), shared FDN reverb bus with per-voice sends, voice manager (priority, distance culling, LOD lite-path). This is where the vendored copy officially forks. Strip tempo sync / test tone / swarm / aux here.
- **M6 — Zone acoustics:** reverb presets per room volume, crossfade at boundaries, portal filtering.
- **M7 — Steam Audio:** geometry export, occlusion/transmission/reflection sim feeding xyzpan rendering (assessment §4 architecture).

---

## 6. Open Questions (answer during M1/M2, not before)

1. `sphereRadius` semantics — exact relationship between param value, the [-1,1] normalization, and the distance-gain curve. Verify against how the plugin processor scales it; tune R per-environment (indoor 15 m / outdoor 40 m?).
2. Whether per-engine FDN reverbs (all running identical room params) sum acceptably or smear — if they smear, M2 workaround is `verbWet=0` on all but a few near sources; the real fix is M5's shared bus either way.
3. Block size: 256 vs 512 frames — latency vs CPU headroom tradeoff, decide from M2 measurements.
4. Whether `prepare()`'s `initialParams` + `snapListenerRotation()` are enough to avoid an audible settle on level load, or whether a short fade-in mute is needed.
