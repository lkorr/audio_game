#pragma once
// Game-thread brain that turns scene SoundProfiles into AudioWorld voice
// calls. Each frame, update() walks every object (trees, boulders, emitters),
// keeps per-object state keyed by stable object id, and evaluates the slots:
//
//   Loop        starts/stops/restarts a loop voice to match the rule; any
//               config edit (dev mode) is detected by comparing the applied
//               config and applies live via restart
//   IdleRandom  counts down a randomized timer, fires a one-shot at the object
//   Proximity   edge-triggers a one-shot when the player enters the radius
//               (hysteresis re-arm at 1.2x radius + cooldown)
//   Impact      fired externally by onImpact() from player bump events
//
// Footsteps route through here too (onFootstep) using the scene's per-material
// FloorMaterial table.
//
// Extending: new behaviors (combat, entity-reacts-to-entity, scripted cues)
// add a SoundSlot, a field or two on SoundRule if needed, and either a block
// in updateObject() (polled conditions, like Proximity) or an onXxx() entry
// point (event conditions, like Impact).

#include "Scene.h"
#include "AudioWorld.h"
#include "SoundLibrary.h"
#include <glm/vec3.hpp>
#include <random>
#include <unordered_map>

class SoundDirector {
public:
    void init(AudioWorld* world, SoundLibrary* lib);

    // Once per frame, after player movement. Manages loops, idle timers,
    // proximity triggers, cooldowns; sweeps state of deleted objects.
    void update(float dt, Scene& scene, const ListenerPose& listener);

    // Footstep event (player or render test). `mat` indexes Scene::materials.
    void onFootstep(const Scene& scene, int mat, const glm::vec3& pos,
                    const ListenerPose& listener);

    // Player bumped object `objectId` at `contactPos`.
    void onImpact(Scene& scene, uint32_t objectId, const glm::vec3& contactPos,
                  const ListenerPose& listener);

    // Dev mode: play a rule's sound once at a position (slot audition).
    void audition(const SoundRule& rule, const glm::vec3& pos, const ListenerPose& listener);

private:
    struct ObjState {
        int loopVoice = -1;
        // Loop config as applied to the voice; a mismatch with the rule
        // triggers a restart.
        int loopSet = -1;
        float loopGain = 0.0f, loopRadius = 0.0f, loopVerb = 0.0f;
        float loopDopplerScale = 1.0f;
        bool loopDoppler = false;
        float idleTimer = -1.0f;        // <0: not scheduled yet
        bool inProximity = false;
        float proxCooldown = 0.0f;
        float impactCooldown = 0.0f;
        bool seen = false;              // mark/sweep flag
    };

    void updateObject(float dt, uint32_t id, SoundProfile& prof, const glm::vec3& pos,
                      const ListenerPose& listener);
    // Random variant + pitch/gain jitter, then AudioWorld::playOneShot.
    bool fireOneShot(const SoundRule& rule, const glm::vec3& pos, const ListenerPose& listener);

    AudioWorld* world_ = nullptr;
    SoundLibrary* lib_ = nullptr;
    std::unordered_map<uint32_t, ObjState> states_;
    std::mt19937 rng_{0x50D17u};
};
