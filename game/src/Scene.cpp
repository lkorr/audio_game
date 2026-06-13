#include "Scene.h"
#include "SoundLibrary.h"
#include <algorithm>
#include <cmath>

const char* soundSlotName(SoundSlot s) {
    switch (s) {
        case SoundSlot::Loop:       return "loop";
        case SoundSlot::IdleRandom: return "idle";
        case SoundSlot::Proximity:  return "near";
        case SoundSlot::Impact:     return "impact";
        default:                    return "?";
    }
}

namespace {

SoundRule loopRule(int set, float gain, float verbWet, bool doppler) {
    SoundRule r;
    r.soundSet = set;
    r.gain = gain;
    r.verbWet = verbWet;
    r.doppler = doppler;
    return r;
}

SoundRule impactRule(int set, float gain) {
    SoundRule r;
    r.soundSet = set;
    r.gain = gain;
    r.verbWet = 0.0f;
    r.doppler = false;   // impacts happen at arm's length
    r.cooldown = 0.5f;
    return r;
}

} // namespace

void Scene::paintCircle(float x, float y, float radius, int mat) {
    if (mat < 0 || mat >= static_cast<int>(materials.size())) return;
    const int i0 = cellIndexOf(x - radius), i1 = cellIndexOf(x + radius);
    const int j0 = cellIndexOf(y - radius), j1 = cellIndexOf(y + radius);
    const float r2 = radius * radius;
    for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) {
            const float cx = -kHalfExtent + (static_cast<float>(i) + 0.5f) * kCellSize;
            const float cy = -kHalfExtent + (static_cast<float>(j) + 0.5f) * kCellSize;
            const float dx = cx - x, dy = cy - y;
            if (dx * dx + dy * dy <= r2) cell(i, j) = static_cast<uint8_t>(mat);
        }
}

void Scene::paintRect(glm::vec2 a, glm::vec2 b, int mat) {
    if (mat < 0 || mat >= static_cast<int>(materials.size())) return;
    const int i0 = cellIndexOf(std::min(a.x, b.x)), i1 = cellIndexOf(std::max(a.x, b.x));
    const int j0 = cellIndexOf(std::min(a.y, b.y)), j1 = cellIndexOf(std::max(a.y, b.y));
    for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i)
            cell(i, j) = static_cast<uint8_t>(mat);
}

float Scene::areaOf(int mat) const {
    size_t n = 0;
    for (uint8_t c : floor)
        if (c == mat) ++n;
    return static_cast<float>(n) * kCellArea;
}

SoundRule makeBugLoopRule(const SoundLibrary& lib) {
    SoundRule r;
    r.soundSet = lib.find("saw");
    r.gain = 0.45f;
    r.audibleRadius = 6.0f;   // tiny: audible only up close
    r.verbWet = 0.0f;
    r.doppler = true;
    r.dopplerScale = 3.0f;    // exaggerated pitch swing on flybys
    return r;
}

// Multi-sine wander: incommensurate frequencies give a non-repeating-looking
// path; per-bug phase from the id (golden-angle spread) decorrelates bugs.
// Peak horizontal speed ~= wanderRadius * 1.06 m/s.
void updateBugs(Scene& scene, float dt) {
    const float lim = Scene::kHalfExtent - 0.5f;
    for (Bug& b : scene.bugs) {
        b.t += dt;
        const float ph = static_cast<float>(b.id) * 2.39996f;
        const float t = b.t + ph * 7.0f;
        const float R = b.wanderRadius;
        b.pos.x = b.home.x + R * (0.6f * std::sin(0.70f * t + ph)
                                + 0.4f * std::sin(1.60f * t + 2.0f * ph));
        b.pos.y = b.home.y + R * (0.6f * std::sin(0.62f * t + 1.7f * ph)
                                + 0.4f * std::sin(1.45f * t + 0.8f * ph));
        b.pos.z = std::max(0.4f, b.home.z + 0.30f * std::sin(0.9f * t + ph)
                                         + 0.15f * std::sin(2.3f * t));
        b.pos.x = std::clamp(b.pos.x, -lim, lim);
        b.pos.y = std::clamp(b.pos.y, -lim, lim);
    }
}

Scene buildScene(const SoundLibrary& lib) {
    Scene s;

    const int water = lib.find("water");
    const int wind = lib.find("wind");
    const int bird = lib.find("bird");
    const int knock = lib.find("knock");
    const int thud = lib.find("thud");

    // Footstep materials (floor grid indices).
    s.materials.push_back({ "grass", lib.find("grass"), 0.7f, 0.05f, 2.0f });
    s.materials.push_back({ "stone", lib.find("stone"), 0.7f, 0.05f, 2.0f });

    // Stone band along the creek (same region the old hardcoded rule covered:
    // y within kStoneHalfWidth of the creek centerline).
    s.paintRect({ -Scene::kHalfExtent, Scene::kCreekY - Scene::kStoneHalfWidth },
                { Scene::kHalfExtent, Scene::kCreekY + Scene::kStoneHalfWidth }, 1);

    // 8 trees. Tree 0 sits just right of the render-test walk path (x = 0,
    // y: -7 -> 8) so the test pass goes left of its bird emitter.
    s.trees.push_back({ { 1.5f, -2.0f } });
    s.trees.push_back({ { -6.0f, 3.0f } });
    s.trees.push_back({ { 8.0f, -5.0f } });
    s.trees.push_back({ { -12.0f, -8.0f } });
    s.trees.push_back({ { 10.0f, 9.5f } });
    s.trees.push_back({ { -4.0f, 12.0f } });
    s.trees.push_back({ { 13.0f, -12.0f } });
    s.trees.push_back({ { -15.0f, 6.0f } });
    for (Tree& t : s.trees) {
        t.id = s.takeId();
        t.sounds.rule(SoundSlot::Impact) = impactRule(knock, 0.55f);
    }

    // 3 boulders (~1 m AABBs resting on the ground)
    s.boulders.push_back({ { 3.0f, -10.0f, 0.5f }, { 0.6f, 0.5f, 0.5f } });
    s.boulders.push_back({ { -9.0f, -3.0f, 0.4f }, { 0.5f, 0.6f, 0.4f } });
    s.boulders.push_back({ { 9.0f, 3.0f, 0.45f }, { 0.55f, 0.45f, 0.45f } });
    for (Boulder& b : s.boulders) {
        b.id = s.takeId();
        b.sounds.rule(SoundSlot::Impact) = impactRule(thud, 0.6f);
    }

    // Looping sound emitters.
    // 2 water loops along the creek (y = kCreekY), just above the surface.
    // 3 birdsong emitters in tree canopies (~3 m up); the "bird" set has 3
    // variants and the SoundDirector picks one per object id, so they differ.
    // Wind fixed high above the glade center, low gain, no doppler.
    auto addEmitter = [&](glm::vec3 pos, const SoundRule& loop) {
        Emitter e;
        e.pos = pos;
        e.id = s.takeId();
        e.sounds.rule(SoundSlot::Loop) = loop;
        s.emitters.push_back(std::move(e));
    };
    addEmitter({ -7.0f, Scene::kCreekY, 0.1f }, loopRule(water, 0.9f, 0.05f, true));
    addEmitter({ 6.0f, Scene::kCreekY, 0.1f }, loopRule(water, 0.9f, 0.05f, true));
    addEmitter({ 1.5f, -2.0f, 3.0f }, loopRule(bird, 0.8f, 0.08f, true));
    addEmitter({ 10.0f, 9.5f, 3.0f }, loopRule(bird, 0.8f, 0.08f, true));
    addEmitter({ -4.0f, 12.0f, 3.0f }, loopRule(bird, 0.8f, 0.08f, true));
    addEmitter({ 0.0f, 0.0f, 10.0f }, loopRule(wind, 0.22f, 0.0f, false));

    // 2 bugs droning around head height; audible only within a few meters.
    auto addBug = [&](glm::vec3 home) {
        Bug b;
        b.home = home;
        b.pos = home;
        b.id = s.takeId();
        b.sounds.rule(SoundSlot::Loop) = makeBugLoopRule(lib);
        s.bugs.push_back(b);
    };
    addBug({ -3.0f, -4.0f, 1.6f });
    addBug({ 5.0f, 2.0f, 1.5f });

    return s;
}
