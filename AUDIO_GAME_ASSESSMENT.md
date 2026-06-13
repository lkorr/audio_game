# Audio-First Walking Simulator — Feasibility Assessment

> XYZPan spatial audio engine → all-audio game where the player explores acoustic environments through sound alone.
> Written 2026-03-22 for future reference when actionable planning begins.

---

## 1. Concept

A walking simulator with no (or minimal) visuals - the entire visual and graphics system will be mostly blackness + visual indicators so that you know what direction you're lookign in - a wireframe grid surroiunding the player perhaps. And if the player bumps into any surfaces, the surface will light up briefly at the moment of impact to indicate the sensation of touch. the ground the user walks on will light up directly underneath them as they walk on it as well - these visual effects are to emulate proprioception as that is an important aspect. The player navigates architectural spaces — rooms, corridors, outdoor areas, forests, caves — populated with spatialized sound objects - animals, birds, frogs, creeks, running water etc. footsteps make different sound based on material, bushes make sound as you walk through them and so on, so the user navigatets entirely by spatially mapping the space in their minds eye via acoustic cues.. The entire experience is conveyed through binaural audio over headphones. Acoustic realism is the core mechanic: reverb tells you you're in a cathedral, occlusion tells you there's a wall between you and the sound, doppler tells you something is moving past you. The user will be able to interact with the environment by making sounds, and the game will probably be a mystery / puzzle game to try and solve audio based acoustic puzzles.

---

## 2. Engine Portability

The XYZPan DSP engine (`xyzpan_engine`) is a **standalone pure C++20 static library** with zero JUCE dependency. Extraction is trivial.

**Interface:** `prepare(sr, blockSize)` → `setParams(EngineParams)` → `process(in, out, numSamples)` → `reset()`

**`EngineParams`** is a plain struct (~80 floats/bools). Raw float buffer I/O. No framework types cross the boundary.

### What transfers directly
- ITD/ILD binaural panning (azimuth-based delay + gain + head shadow)
- Pinna EQ chain (elevation-mapped notch sweep, 8-10 bands)
- Chest bounce + floor bounce (vertical localization cues)
- Distance attenuation (inverse-square) + air absorption (cascaded one-pole LP)
- Doppler delay (distance delay with Hermite/Sinc interpolation)
- Comb filter bank (front/back depth perception, 10 filters)
- Early reflections (image source method, 6 walls)
- FDN reverb (4-delay Householder matrix)
- All DSP primitives: FractionalDelayLine, SVF, Biquad, FeedbackCombFilter, OnePoleSmooth, LFO

### What gets stripped
- LFO tempo sync (no DAW host)
- Test tone oscillator
- Aux bus routing
- JUCE parameter bridges (replaced by game engine bindings)

---

## 3. Game Engine Choice

### Recommended: Custom C++ runtime (SDL3 + OpenGL + miniaudio)

> Revised 2026-06-12. Original recommendation was Godot 4.x + GDExtension; overturned after weighing the audio threading model and the near-zero rendering requirements.

**Why custom wins for this specific game:**

- **Visuals are deliberately near-zero.** Blackness + wireframe grid + impact flashes + ground glow. A general-purpose engine's two biggest assets — the renderer and the visual editor — are mostly dead weight. The entire visual layer is a few hundred lines of GL line/quad drawing.
- **Audio thread ownership.** In a custom runtime, `xyzpan_engine` lives directly inside the audio device callback (WASAPI via miniaudio, pull model, lowest latency, no marshalling). In Godot, custom DSP must be pushed through `AudioStreamGenerator` or a custom `AudioStream` GDExtension and then mixed by Godot's audio server — extra buffering and an awkward ownership boundary at exactly the layer this game lives in.
- **Steam Audio is a C API.** Binding it into a plain C++ app is direct. Through GDExtension it becomes a three-layer sandwich (Godot scene → extension glue → Steam Audio), including geometry export across the boundary.
- **One process, one language, one debugger.** GDExtension debugging spans GDScript and native code; iteration requires rebuilding the extension against godot-cpp.
- **Existing skills and infra transfer.** XYZPan already has CMake + CPM + C++20 + glm, and a hand-written OpenGL renderer (Camera, Mesh, Shaders in `ui/`) whose wireframe look can be adapted almost directly.

**Stack:**

| Layer | Choice | Notes |
|-------|--------|-------|
| Window / input / GL context | SDL3 | CPM-able, cross-platform |
| Audio device + decode | miniaudio | Single header; WASAPI/CoreAudio/ALSA; WAV/FLAC/MP3 decode built in |
| Rendering | OpenGL 3.3 core | Wireframe lines, flash quads, grid — trivial shaders |
| Math | glm | Already a xyzpan dependency |
| Level / scene data | JSON (nlohmann) | Sound emitters, room boxes, materials; hot-reloadable |
| Collision (POC) | Custom capsule-vs-AABB | Rooms are boxes initially |
| Collision (later) | Jolt Physics | Arbitrary mesh collision + raycasts for occlusion; CPM-able |
| Level authoring (later) | TrenchBroom or Blender→glTF | Brush-based architectural geometry; per-face material names map to acoustic materials |

**What we give up vs Godot, and the mitigation:**
- Scene editor → levels are JSON + hot reload now, TrenchBroom later (brush-based editing suits boxy architectural acoustics well)
- Built-in physics → walking-sim collision is just a capsule vs static geometry; Jolt when needed
- Asset import pipeline → miniaudio decodes everything we need
- Save/load scaffolding → serialize a small JSON state blob; this game's state is tiny

**The real risk of going custom: engine scope creep.** The antidote is a hard rule — only build what the current milestone needs. No generic ECS, no material system, no editor tooling until a concrete game need exists.

### Alternatives considered
- **Godot 4.x + GDExtension** — the fallback if custom scope creeps beyond control. Gives editor, physics, packaging; costs audio-path awkwardness and a binding layer. Re-evaluate if/when level content scale demands real editor tooling.
- **Unreal/Unity** — overkill renderer overhead for zero visual output, licensing complexity

---

## 4. Acoustic Simulation: Steam Audio

**OpenAL is not the answer.** It has zero built-in ray tracing or acoustic propagation — it's purely an audio rendering API. Your engine already exceeds OpenAL's spatialization capabilities.

### Steam Audio (Valve, open source, C API)
The right tool for geometry-aware acoustic simulation:

- **Ray-traced propagation** — traces up to 4096+ rays against actual level geometry
- **Occlusion** — partial occlusion as a 0-1 fraction for non-point sources
- **Transmission** — 3-band frequency-dependent material EQ (wood vs concrete vs glass)
- **Reflection simulation** — produces Ambisonic impulse responses from actual room geometry
- **Pathing** — baked probe-based sound propagation around corners, through hallways, multiple openings
- **GPU acceleration** — Intel Embree (~20x CPU), AMD Radeon Rays (50-150x, GPU)
- **C API** — works with any engine, no middleware lock-in
- **Dynamic geometry support** (Embree backend)

### Recommended architecture: Steam Audio + XYZPan

Steam Audio computes the physics (ray hits, materials, propagation paths). It outputs raw simulation data: occlusion fractions, transmission EQ, reflection IRs, propagation directions.

XYZPan takes those results and applies the final binaural rendering with its parametric pipeline. Steam Audio says "60% occluded by concrete" — XYZPan applies appropriate filtering while keeping ITD/ILD/elevation/distance processing.

**Why not replace XYZPan with Steam Audio's renderer?** Steam Audio's HRTF is a black-box measured filter. XYZPan's parametric approach (explicit ITD/ILD/head shadow/pinna/chest/floor) gives finer control, is more CPU-efficient to instance, and allows creative manipulation of spatial perception. Best of both worlds: Steam Audio for simulation, XYZPan for rendering.

### Resonance Audio (Google)
Not recommended. Ambisonics-first, efficient for mobile/VR but uses a shoebox reverb model — not sophisticated enough for complex architectural acoustics. Google has stepped back from active development.

---

## 5. What the Engine Currently Lacks

### 5.1 Multi-Source Processing — Critical, Large Scope

**Current:** Processes exactly one source. One `EngineParams`, one position, one output.

**Needed:** Dozens to hundreds of simultaneous sound objects.

- Refactor to manage N source instances with independent DSP state
- Voice management: priority system, distance-based culling, max polyphony
- Sum all binaural outputs to single stereo master
- Memory: ~50KB per source instance → 100 sources ≈ 5MB (manageable)
- CPU: 100 sources at 48kHz = 4.8M samples/sec through full chain → needs LOD
  - Full chain for near/important sources
  - Lite path for distant sources (skip combs, skip ER, simplified reverb)

### 5.2 Acoustic Propagation — Critical, Very Large Scope

**Current:** Fixed 6-wall cube image source + algorithmic FDN reverb.

**Needed (progressive complexity):**

| Stage | What | Complexity |
|-------|------|-----------|
| 1 | Zone-based reverb presets with crossfading at boundaries | Low-Medium |
| 2 | Direct-path occlusion via physics raycasting | Medium |
| 3 | Steam Audio integration for geometry-aware reflections + transmission | Large |
| 4 | Baked pathing for multi-room propagation (sound around corners) | Large |
| 5 | Full stochastic ray tracing (optional, may be covered by Steam Audio) | Very Large |

Key sub-problems:
- **Occlusion:** Wall between source and listener → attenuate direct path
- **Diffraction:** Sound bending around corners/doorways (hardest problem)
- **Material absorption:** Frequency-dependent per surface type
- **Dynamic ER:** Replace fixed cube with geometry-derived reflections
- **Late reverb:** Derive FDN params from room volume/surface area (Sabine/Eyring)
- **Portaling:** Sound filtered by doorway geometry when crossing rooms

### 5.3 Reverb Expansion — Medium Scope

- Per-room reverb parameters (geometry-derived or hand-authored)
- Reverb crossfading between zones during movement
- Possibly larger FDN (8-16 delays) for richer late reverb
- Convolution reverb option for pre-captured spaces (IR loading)
- Separate ER engine (geometry-derived) feeding late reverb (FDN)

### 5.4 Listener Movement & Orientation — Medium Scope

**Current:** Listener fixed at origin facing +Y.

- Player has world-space position and orientation
- Transform all source positions to listener-relative coordinates each frame
- Head rotation (yaw + pitch) changes azimuth/elevation of every source
- Optional: head tracking hardware (headphone IMUs) to decouple head from body rotation
- Already have `Coordinates.h` for spherical ↔ Cartesian transforms

### 5.5 Audio Asset Pipeline — Medium Scope

- Loading and streaming audio files (WAV, OGG, FLAC) — miniaudio decoders; fully-decoded in-memory loops for POC, streaming later
- Looping, one-shot, triggered playback modes
- Crossfading and transition logic for ambient layers
- Procedural audio for environmental sounds (wind, rain, footsteps per surface)

### 5.6 Game Systems — Large Scope (Not DSP)

- World representation (rooms, corridors, outdoor spaces)
- Collision for player movement
- Trigger zones for narrative events
- Audio object placement and behavior scripting
- Save/load
- Footstep system with surface detection

---

## 6. Scope Summary

| Component | Effort | Notes |
|-----------|--------|-------|
| Engine extraction + custom runtime scaffold (SDL3/GL/miniaudio) | Small-Medium | Engine copies verbatim; scaffold is boilerplate |
| Multi-source voice management + LOD | Medium-Large | Core refactor, CPU budgeting |
| Listener-relative coordinate transform | Small | Matrix math, Coordinates.h exists |
| Zone-based room acoustics | Medium | Presets, crossfading, portal filtering |
| Direct-path occlusion (raycast) | Medium | AABB segment tests now, Jolt raycasts later |
| Steam Audio integration | Large | C API binding, geometry export, parameter mapping |
| Reverb expansion (per-room, crossfade) | Medium | FDN param derivation, smooth transitions |
| Audio asset loading/streaming | Medium | miniaudio decode; in-memory first, streaming later |
| Level design tools & content creation | Very Large | The game itself |
| Head tracking | Small-Medium | Optional, headphone IMU input |
| Procedural audio (wind, rain, footsteps) | Medium-Large | Major immersion factor |

---

## 7. Strengths & Risks

### What makes this feasible
1. **Hardest DSP is done** — binaural, elevation, distance, reverb. Months of tuning, working now.
2. **Engine is already JUCE-free** — clean static lib, no decontamination.
3. **Parametric HRTF scales** — lightweight enough to instance N times (unlike convolution HRTF).
4. **The non-audio infrastructure is genuinely small** — capsule collision, JSON levels, wireframe GL. Weeks, not months; xyzpan's `ui/` GL renderer is a head start.
5. **Steam Audio solves the propagation problem** — battle-tested, GPU-accelerable, C API.

### What makes this hard
1. **Multi-source CPU budget** — 100+ sources through full chain at 48kHz is demanding.
2. **Acoustic propagation is an open research problem** — even AAA simplifies heavily.
3. **Content creation** — every sound must be spatially precise and narratively meaningful. Sound design replaces the art pipeline.
4. **Playtesting** — can't screenshot an audio bug. Every test requires listening.
5. **Steam Audio integration complexity** — geometry export, baking pipeline, parameter mapping.

---

## 8. Proof of Concept — First Step

Before committing to full scope, build a minimal POC. Detailed milestone-by-milestone plan lives in `FIRST_STEP_PLAN.md`; summary:

1. **M0 — Scaffold:** CMake + SDL3 window + GL wireframe grid + FPS camera + silent miniaudio device
2. **M1 — First voice:** vendored `xyzpan_engine` compiles here; one looping WAV through one engine instance; walk around it and validate binaural spatialization in real time
3. **M2 — Polyphony:** 8-10 emitters from a JSON level, master mix, CPU% measured at 10/25/50 sources
4. **M3 — Body:** capsule collision vs room boxes, wall flash on bump, ground glow, material-tagged footsteps
5. **M4 — Occlusion probe (stretch):** segment raycast vs boxes, crude per-source LP/gain when occluded

This proves the core loop before investing in the multi-source voice refactor, Steam Audio integration, or content creation.

**Key POC simplification:** each source gets its own full `XYZPanEngine` instance with `swarmNodeCount=1`, LFO depths 0, test tone off, aux = nullptr. Verified in `Engine.cpp`: only `swarmNodeCount` node pipelines process per block, so cost per source ≈ one full chain + one FDN reverb. N private reverbs is CPU waste — acceptable at POC scale (≤25 sources), fixed properly by the M5 voice refactor (per-voice lite chain + shared reverb bus).

---

## 9. Reference Links

- [Steam Audio C API](https://valvesoftware.github.io/steam-audio/doc/capi/guide.html)
- [Steam Audio GitHub](https://github.com/ValveSoftware/steam-audio)
- [SDL3](https://github.com/libsdl-org/SDL) — window/input/GL context
- [miniaudio](https://github.com/mackron/miniaudio) — audio device + decoding
- [Jolt Physics](https://github.com/jrouwe/JoltPhysics) — collision + raycasts (post-POC)
- [TrenchBroom](https://trenchbroom.github.io/) — brush-based level authoring (post-POC)
- [Godot GDExtension Docs](https://docs.godotengine.org/en/stable/tutorials/scripting/gdextension/) — fallback path if custom runtime scope creeps
- [OpenAL Soft](https://openal-soft.org/) — not recommended but useful reference for EFX reverb presets
- [Resonance Audio](https://resonance-audio.github.io/resonance-audio/) — not recommended for this use case
