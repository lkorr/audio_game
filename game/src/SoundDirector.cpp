#include "SoundDirector.h"
#include <glm/geometric.hpp>
#include <algorithm>
#include <cmath>

namespace {

float frand(std::mt19937& rng, float lo, float hi) {
    return std::uniform_real_distribution<float>(lo, hi)(rng);
}

AudioWorld::VoiceConfig configFor(const SoundRule& r, float gain) {
    AudioWorld::VoiceConfig cfg;
    cfg.gain = gain;
    cfg.audibleRadius = r.audibleRadius;
    cfg.verbWet = r.verbWet;
    cfg.doppler = r.doppler;
    cfg.dopplerScale = r.dopplerScale;
    return cfg;
}

} // namespace

void SoundDirector::init(AudioWorld* world, SoundLibrary* lib) {
    world_ = world;
    lib_ = lib;
}

bool SoundDirector::fireOneShot(const SoundRule& rule, const glm::vec3& pos,
                                const ListenerPose& listener) {
    const std::vector<float>* buf = lib_->randomVariant(rule.soundSet, rng_);
    if (buf == nullptr) return false;
    const float db = frand(rng_, -rule.gainJitterDb, rule.gainJitterDb);
    const float gain = rule.gain * std::pow(10.0f, db / 20.0f);
    const double rate = 1.0 + frand(rng_, -rule.pitchJitter, rule.pitchJitter);
    return world_->playOneShot(buf, pos, rate, configFor(rule, gain), listener);
}

void SoundDirector::audition(const SoundRule& rule, const glm::vec3& pos,
                             const ListenerPose& listener) {
    if (rule.soundSet >= 0) fireOneShot(rule, pos, listener);
}

void SoundDirector::updateObject(float dt, uint32_t id, SoundProfile& prof,
                                 const glm::vec3& pos, const ListenerPose& listener) {
    ObjState& st = states_[id];
    st.seen = true;
    st.proxCooldown = std::max(0.0f, st.proxCooldown - dt);
    st.impactCooldown = std::max(0.0f, st.impactCooldown - dt);

    const float dist = glm::length(pos - listener.pos);

    // ---- Loop slot ----
    {
        const SoundRule& r = prof.rule(SoundSlot::Loop);
        const bool want = r.wantsSound() && lib_->valid(r.soundSet);
        const bool configChanged = st.loopVoice >= 0 &&
            (st.loopSet != r.soundSet || st.loopGain != r.gain ||
             st.loopRadius != r.audibleRadius ||
             st.loopVerb != r.verbWet || st.loopDoppler != r.doppler ||
             st.loopDopplerScale != r.dopplerScale);
        if (st.loopVoice >= 0 && (!want || configChanged)) {
            world_->stopLoop(st.loopVoice);
            st.loopVoice = -1;
            // On config change the restart lands next frame, once the faded
            // voice has freed itself.
        } else if (want && st.loopVoice < 0) {
            // Stable per-object variant + start phase so objects sharing a
            // set stay decorrelated.
            const SoundSet& set = lib_->set(r.soundSet);
            const std::vector<float>* buf =
                lib_->variant(r.soundSet, id % set.variants.size());
            const size_t offset = static_cast<size_t>(id) * 7919u * 257u;
            st.loopVoice = world_->placeLoop(buf, offset, pos,
                                             configFor(r, r.gain), listener);
            if (st.loopVoice >= 0) {
                st.loopSet = r.soundSet;
                st.loopGain = r.gain;
                st.loopRadius = r.audibleRadius;
                st.loopVerb = r.verbWet;
                st.loopDoppler = r.doppler;
                st.loopDopplerScale = r.dopplerScale;
            }
        } else if (st.loopVoice >= 0) {
            // Follow moving objects (bugs): publish the current position.
            world_->setLoopPos(st.loopVoice, pos);
        }
    }

    // ---- IdleRandom slot ----
    {
        const SoundRule& r = prof.rule(SoundSlot::IdleRandom);
        if (r.wantsSound()) {
            if (st.idleTimer < 0.0f)
                st.idleTimer = frand(rng_, 0.0f, std::max(r.minInterval, 0.1f));
            st.idleTimer -= dt;
            if (st.idleTimer <= 0.0f) {
                // Skip when out of this sound's own audible range.
                if (dist <= r.audibleRadius) fireOneShot(r, pos, listener);
                st.idleTimer = frand(rng_, std::max(r.minInterval, 0.1f),
                                     std::max(r.maxInterval, r.minInterval + 0.1f));
            }
        } else {
            st.idleTimer = -1.0f;
        }
    }

    // ---- Proximity slot ----
    {
        const SoundRule& r = prof.rule(SoundSlot::Proximity);
        if (r.wantsSound()) {
            if (!st.inProximity && dist <= r.radius) {
                st.inProximity = true;
                if (st.proxCooldown <= 0.0f) {
                    fireOneShot(r, pos, listener);
                    st.proxCooldown = r.cooldown;
                }
            } else if (st.inProximity && dist > r.radius * 1.2f) {
                st.inProximity = false;   // hysteresis re-arm
            }
        } else {
            st.inProximity = false;
        }
    }
}

void SoundDirector::update(float dt, Scene& scene, const ListenerPose& listener) {
    for (auto& [id, st] : states_) st.seen = false;

    for (Tree& t : scene.trees)
        updateObject(dt, t.id, t.sounds, t.soundPos(), listener);
    for (Boulder& b : scene.boulders)
        updateObject(dt, b.id, b.sounds, b.soundPos(), listener);
    for (Emitter& e : scene.emitters)
        updateObject(dt, e.id, e.sounds, e.soundPos(), listener);
    for (Bug& b : scene.bugs)
        updateObject(dt, b.id, b.sounds, b.soundPos(), listener);

    // Sweep: free loop voices of objects deleted since last frame.
    for (auto it = states_.begin(); it != states_.end();) {
        if (!it->second.seen) {
            if (it->second.loopVoice >= 0) world_->stopLoop(it->second.loopVoice);
            it = states_.erase(it);
        } else {
            ++it;
        }
    }
}

void SoundDirector::onFootstep(const Scene& scene, int mat, const glm::vec3& pos,
                               const ListenerPose& listener) {
    const size_t mi = static_cast<size_t>(mat);
    if (mat < 0 || mi >= scene.materials.size()) return;
    const FloorMaterial& m = scene.materials[mi];

    const std::vector<float>* buf = lib_->randomVariant(m.soundSet, rng_);
    if (buf == nullptr) return;
    const float db = frand(rng_, -m.gainJitterDb, m.gainJitterDb);
    const float gain = m.gain * std::pow(10.0f, db / 20.0f);
    const double rate = 1.0 + frand(rng_, -m.pitchJitter, m.pitchJitter);
    // Steps are at the feet: default radius, dry, no propagation delay.
    AudioWorld::VoiceConfig cfg;
    cfg.gain = gain;
    cfg.doppler = false;
    world_->playOneShot(buf, pos, rate, cfg, listener);
}

void SoundDirector::onImpact(Scene& scene, uint32_t objectId, const glm::vec3& contactPos,
                             const ListenerPose& listener) {
    SoundProfile* prof = nullptr;
    for (Tree& t : scene.trees)
        if (t.id == objectId) { prof = &t.sounds; break; }
    if (prof == nullptr)
        for (Boulder& b : scene.boulders)
            if (b.id == objectId) { prof = &b.sounds; break; }
    if (prof == nullptr) return;

    const SoundRule& r = prof->rule(SoundSlot::Impact);
    if (!r.wantsSound()) return;

    ObjState& st = states_[objectId];
    if (st.impactCooldown > 0.0f) return;
    if (fireOneShot(r, contactPos, listener))
        st.impactCooldown = r.cooldown;
}
