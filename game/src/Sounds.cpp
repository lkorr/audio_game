#include "Sounds.h"
#include "SoundLibrary.h"
#include <cmath>
#include <random>
#include <algorithm>
#include <vector>

namespace {

constexpr float kTwoPi = 6.28318530717958647692f;

// Simple one-pole lowpass (same topology the engine uses for air absorption).
struct OnePoleLP {
    float a = 0.0f, y = 0.0f;
    void setCutoff(float hz, float sr) {
        a = std::exp(-kTwoPi * std::max(10.0f, hz) / sr);
    }
    float process(float x) { y = (1.0f - a) * x + a * y; return y; }
};

// RBJ biquad bandpass (constant skirt gain), used for the wind whistle band
// and the water sparkle layer.
struct Bandpass {
    float b0 = 0, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    float z1 = 0, z2 = 0;
    void set(float hz, float q, float sr) {
        const float w0 = kTwoPi * hz / sr;
        const float alpha = std::sin(w0) / (2.0f * q);
        const float a0 = 1.0f + alpha;
        b0 = alpha / a0;
        b1 = 0.0f;
        b2 = -alpha / a0;
        a1 = -2.0f * std::cos(w0) / a0;
        a2 = (1.0f - alpha) / a0;
    }
    float process(float x) {
        const float out = b0 * x + z1;
        z1 = b1 * x - a1 * out + z2;
        z2 = b2 * x - a2 * out;
        return out;
    }
};

float frand(std::mt19937& rng, float lo, float hi) {
    return std::uniform_real_distribution<float>(lo, hi)(rng);
}

void normalize(std::vector<float>& buf, float peakTarget) {
    float peak = 0.0f;
    for (float v : buf) peak = std::max(peak, std::abs(v));
    if (peak > 1e-9f) {
        const float g = peakTarget / peak;
        for (float& v : buf) v *= g;
    }
}

// Crossfade the final fadeLen samples into the head so the loop point is
// seamless, then drop the tail.
void makeSeamless(std::vector<float>& buf, int fadeLen) {
    if (static_cast<int>(buf.size()) <= fadeLen * 2) return;
    const int n = static_cast<int>(buf.size()) - fadeLen;
    for (int i = 0; i < fadeLen; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(fadeLen);
        buf[static_cast<size_t>(i)] = buf[static_cast<size_t>(i)] * t
                                    + buf[static_cast<size_t>(n + i)] * (1.0f - t);
    }
    buf.resize(static_cast<size_t>(n));
}

std::vector<float> synthWater(float sr, unsigned seed) {
    std::mt19937 rng(seed);
    const int n = static_cast<int>(sr * 8.5f);  // extra 0.5 s consumed by loop crossfade
    std::vector<float> buf(static_cast<size_t>(n));
    std::uniform_real_distribution<float> noise(-1.0f, 1.0f);

    OnePoleLP body;     // burble body
    OnePoleLP sparkLP;  // tames the sparkle band
    Bandpass spark;
    spark.set(4000.0f, 1.2f, sr);
    sparkLP.setCutoff(7000.0f, sr);

    // Slow LFOs for amplitude + cutoff motion (random phases per seed)
    const float r1 = frand(rng, 0.11f, 0.16f), p1 = frand(rng, 0.0f, kTwoPi);
    const float r2 = frand(rng, 0.27f, 0.37f), p2 = frand(rng, 0.0f, kTwoPi);
    const float r3 = frand(rng, 0.05f, 0.08f), p3 = frand(rng, 0.0f, kTwoPi);

    for (int i = 0; i < n; ++i) {
        const float t = static_cast<float>(i) / sr;
        const float l1 = std::sin(kTwoPi * r1 * t + p1);
        const float l2 = std::sin(kTwoPi * r2 * t + p2);
        const float l3 = std::sin(kTwoPi * r3 * t + p3);

        // Cutoff wanders 900-2100 Hz; refresh coefficient every 64 samples.
        if ((i & 63) == 0) {
            const float cutoff = 1500.0f + 450.0f * l1 + 150.0f * l2;
            body.setCutoff(cutoff, sr);
        }
        const float amp = 0.75f + 0.18f * l2 + 0.07f * l3;
        const float burble = body.process(noise(rng)) * amp;

        const float sparkAmp = 0.10f + 0.05f * l3;
        const float sparkle = sparkLP.process(spark.process(noise(rng))) * sparkAmp;

        buf[static_cast<size_t>(i)] = burble + sparkle;
    }
    makeSeamless(buf, static_cast<int>(sr * 0.5f));
    normalize(buf, 0.9f);
    return buf;
}

std::vector<float> synthWind(float sr, unsigned seed) {
    std::mt19937 rng(seed);
    const int n = static_cast<int>(sr * 12.5f);
    std::vector<float> buf(static_cast<size_t>(n));
    std::uniform_real_distribution<float> noise(-1.0f, 1.0f);

    Bandpass band;
    float cutoff = 500.0f, cutoffTarget = 500.0f;
    float gain = 0.7f, gainTarget = 0.7f;
    band.set(cutoff, 1.8f, sr);

    for (int i = 0; i < n; ++i) {
        // Random-walk targets, gentle slew, coefficient refresh every 128 samples.
        if ((i & 2047) == 0) {
            cutoffTarget = std::clamp(cutoffTarget + frand(rng, -120.0f, 120.0f), 300.0f, 800.0f);
            gainTarget = std::clamp(gainTarget + frand(rng, -0.15f, 0.15f), 0.35f, 1.0f);
        }
        cutoff += (cutoffTarget - cutoff) * 0.0004f;
        gain += (gainTarget - gain) * 0.0004f;
        if ((i & 127) == 0) band.set(cutoff, 1.8f, sr);
        buf[static_cast<size_t>(i)] = band.process(noise(rng)) * gain;
    }
    makeSeamless(buf, static_cast<int>(sr * 0.5f));
    normalize(buf, 0.9f);
    return buf;
}

// One chirp: sine sweep with sharp attack/decay envelope and light vibrato.
void addChirp(std::vector<float>& buf, float sr, int start,
              float f0, float f1, float durS, float amp, float vibHz, float vibDepth) {
    const int len = static_cast<int>(durS * sr);
    float phase = 0.0f;
    for (int i = 0; i < len; ++i) {
        const int idx = start + i;
        if (idx >= static_cast<int>(buf.size())) break;
        const float t = static_cast<float>(i) / static_cast<float>(len);
        const float freq = f0 + (f1 - f0) * t
                         + vibDepth * std::sin(kTwoPi * vibHz * static_cast<float>(i) / sr);
        phase += freq / sr;
        // Fast attack (~10% of length), exponential-ish decay
        const float att = std::min(1.0f, t * 10.0f);
        const float dec = std::exp(-3.5f * t);
        buf[static_cast<size_t>(idx)] += std::sin(kTwoPi * phase) * amp * att * dec;
    }
}

std::vector<float> synthBird(float sr, unsigned seed) {
    std::mt19937 rng(seed);
    const float durS = frand(rng, 45.0f, 60.0f);
    const int n = static_cast<int>(durS * sr);
    std::vector<float> buf(static_cast<size_t>(n), 0.0f);

    // Phrases at randomized intervals; randomness baked into the buffer so no
    // runtime scheduling is needed. Leave the first/last second silent so the
    // loop point is trivially seamless.
    float t = frand(rng, 1.0f, 3.0f);
    while (t < durS - 2.0f) {
        const int chirps = std::uniform_int_distribution<int>(2, 5)(rng);
        float ct = t;
        for (int c = 0; c < chirps; ++c) {
            const float f0 = frand(rng, 3000.0f, 7000.0f);
            const float f1 = std::clamp(f0 + frand(rng, -2500.0f, 2500.0f), 3000.0f, 8000.0f);
            const float dur = frand(rng, 0.03f, 0.12f);
            addChirp(buf, sr, static_cast<int>(ct * sr), f0, f1, dur,
                     frand(rng, 0.5f, 0.9f), frand(rng, 25.0f, 60.0f), frand(rng, 0.0f, 220.0f));
            ct += dur + frand(rng, 0.02f, 0.12f);
        }
        t = ct + frand(rng, 1.5f, 6.0f);
    }
    normalize(buf, 0.9f);
    return buf;
}

std::vector<float> synthGrassStep(float sr, std::mt19937& rng) {
    const float durS = frand(rng, 0.16f, 0.22f);
    const int n = static_cast<int>(durS * sr);
    std::vector<float> buf(static_cast<size_t>(n), 0.0f);
    std::uniform_real_distribution<float> noise(-1.0f, 1.0f);

    OnePoleLP lp;
    lp.setCutoff(frand(rng, 2500.0f, 3500.0f), sr);
    const float decay = frand(rng, 18.0f, 26.0f);
    for (int i = 0; i < n; ++i) {
        const float t = static_cast<float>(i) / sr;
        const float att = std::min(1.0f, t * 500.0f);  // ~2 ms attack
        buf[static_cast<size_t>(i)] = lp.process(noise(rng)) * att * std::exp(-decay * t);
    }
    // A few tiny secondary crunch bursts
    const int crunches = std::uniform_int_distribution<int>(2, 4)(rng);
    for (int c = 0; c < crunches; ++c) {
        const int start = static_cast<int>(frand(rng, 0.025f, 0.12f) * sr);
        const int len = static_cast<int>(frand(rng, 0.004f, 0.010f) * sr);
        OnePoleLP clp;
        clp.setCutoff(frand(rng, 3000.0f, 5000.0f), sr);
        const float amp = frand(rng, 0.25f, 0.5f);
        for (int i = 0; i < len && start + i < n; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(len);
            buf[static_cast<size_t>(start + i)] += clp.process(noise(rng)) * amp * (1.0f - t);
        }
    }
    normalize(buf, 0.9f);
    return buf;
}

std::vector<float> synthStoneStep(float sr, std::mt19937& rng) {
    const float durS = frand(rng, 0.10f, 0.15f);
    const int n = static_cast<int>(durS * sr);
    std::vector<float> buf(static_cast<size_t>(n), 0.0f);
    std::uniform_real_distribution<float> noise(-1.0f, 1.0f);

    // Sharp, bright click layer
    OnePoleLP lp;
    lp.setCutoff(frand(rng, 5000.0f, 7000.0f), sr);
    const float decay = frand(rng, 35.0f, 50.0f);
    for (int i = 0; i < n; ++i) {
        const float t = static_cast<float>(i) / sr;
        const float att = std::min(1.0f, t * 1000.0f);  // ~1 ms attack
        buf[static_cast<size_t>(i)] = lp.process(noise(rng)) * att * std::exp(-decay * t);
    }
    // Pitch-down thump underneath (~120 -> 60 Hz over 60 ms)
    const float thumpAmp = frand(rng, 0.4f, 0.6f);
    const float fStart = frand(rng, 110.0f, 140.0f);
    float phase = 0.0f;
    const int thumpLen = std::min(n, static_cast<int>(0.06f * sr));
    for (int i = 0; i < thumpLen; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(thumpLen);
        const float freq = fStart * (1.0f - 0.5f * t);
        phase += freq / sr;
        buf[static_cast<size_t>(i)] += std::sin(kTwoPi * phase) * thumpAmp * std::exp(-6.0f * t);
    }
    normalize(buf, 0.9f);
    return buf;
}

// Band-limited saw tone loop (bug drone). Additive synthesis with harmonics
// up to Nyquist; loop length is an exact integer number of periods so the
// seam is click-free without crossfading.
std::vector<float> synthSaw(float sr, float f0) {
    const int periods = std::max(1, static_cast<int>(2.0f * f0));  // ~2 s
    const int n = static_cast<int>(std::round(static_cast<float>(periods) * sr / f0));
    const float fExact = static_cast<float>(periods) * sr / static_cast<float>(n);
    std::vector<float> buf(static_cast<size_t>(n), 0.0f);

    const int harmonics = static_cast<int>(0.45f * sr / fExact);
    for (int k = 1; k <= harmonics; ++k) {
        const float amp = 1.0f / static_cast<float>(k);
        const float w = kTwoPi * fExact * static_cast<float>(k) / sr;
        float phase = 0.0f;
        for (int i = 0; i < n; ++i) {
            buf[static_cast<size_t>(i)] += std::sin(phase) * amp;
            phase += w;
            if (phase > kTwoPi) phase -= kTwoPi;
        }
    }
    normalize(buf, 0.9f);
    return buf;
}

// Hollow wood knock (tree trunk bump): two damped resonant modes excited by a
// short noise burst, plus the burst itself for the attack transient.
std::vector<float> synthKnock(float sr, std::mt19937& rng) {
    const float durS = frand(rng, 0.09f, 0.14f);
    const int n = static_cast<int>(durS * sr);
    std::vector<float> buf(static_cast<size_t>(n), 0.0f);
    std::uniform_real_distribution<float> noise(-1.0f, 1.0f);

    const float f1 = frand(rng, 420.0f, 560.0f);
    const float f2 = f1 * frand(rng, 1.9f, 2.4f);
    Bandpass m1, m2;
    m1.set(f1, 9.0f, sr);
    m2.set(f2, 11.0f, sr);

    OnePoleLP burstLP;
    burstLP.setCutoff(frand(rng, 2500.0f, 4000.0f), sr);
    const int burstLen = static_cast<int>(0.006f * sr);

    for (int i = 0; i < n; ++i) {
        const float t = static_cast<float>(i) / sr;
        const float exc = (i < burstLen) ? burstLP.process(noise(rng)) : 0.0f;
        buf[static_cast<size_t>(i)] = exc * 0.8f
            + m1.process(exc) * 5.0f * std::exp(-38.0f * t)
            + m2.process(exc) * 3.0f * std::exp(-55.0f * t);
    }
    normalize(buf, 0.9f);
    return buf;
}

// Heavy dull thud (boulder bump): pitch-dropping low sine plus a lowpassed
// noise scuff.
std::vector<float> synthThud(float sr, std::mt19937& rng) {
    const float durS = frand(rng, 0.12f, 0.18f);
    const int n = static_cast<int>(durS * sr);
    std::vector<float> buf(static_cast<size_t>(n), 0.0f);
    std::uniform_real_distribution<float> noise(-1.0f, 1.0f);

    const float fStart = frand(rng, 80.0f, 110.0f);
    float phase = 0.0f;
    OnePoleLP scuff;
    scuff.setCutoff(frand(rng, 700.0f, 1100.0f), sr);
    const float scuffAmp = frand(rng, 0.25f, 0.4f);

    for (int i = 0; i < n; ++i) {
        const float t = static_cast<float>(i) / sr;
        const float freq = fStart * (1.0f - 0.45f * std::min(1.0f, t * 12.0f));
        phase += freq / sr;
        const float att = std::min(1.0f, t * 700.0f);
        buf[static_cast<size_t>(i)] =
            std::sin(kTwoPi * phase) * att * std::exp(-22.0f * t)
            + scuff.process(noise(rng)) * scuffAmp * att * std::exp(-35.0f * t);
    }
    normalize(buf, 0.9f);
    return buf;
}

} // namespace

void registerBuiltinSounds(SoundLibrary& lib, double sampleRate) {
    const float sr = static_cast<float>(sampleRate);

    lib.addVariant(lib.getOrAddSet("water", true), synthWater(sr, 0xA1CE5EEDu));
    lib.addVariant(lib.getOrAddSet("wind", true), synthWind(sr, 0xB1077EEDu));

    const int bird = lib.getOrAddSet("bird", true);
    lib.addVariant(bird, synthBird(sr, 101u));
    lib.addVariant(bird, synthBird(sr, 202u));
    lib.addVariant(bird, synthBird(sr, 303u));

    std::mt19937 stepRng(0x57E9u);
    const int grass = lib.getOrAddSet("grass", true);
    const int stone = lib.getOrAddSet("stone", true);
    for (int i = 0; i < 8; ++i) lib.addVariant(grass, synthGrassStep(sr, stepRng));
    for (int i = 0; i < 8; ++i) lib.addVariant(stone, synthStoneStep(sr, stepRng));

    std::mt19937 hitRng(0x817u);
    const int knock = lib.getOrAddSet("knock", true);
    const int thud = lib.getOrAddSet("thud", true);
    for (int i = 0; i < 4; ++i) lib.addVariant(knock, synthKnock(sr, hitRng));
    for (int i = 0; i < 4; ++i) lib.addVariant(thud, synthThud(sr, hitRng));

    // Saw drone, 3 pitches (bugs sharing the set pick variants by object id).
    const int saw = lib.getOrAddSet("saw", true);
    lib.addVariant(saw, synthSaw(sr, 196.0f));
    lib.addVariant(saw, synthSaw(sr, 247.0f));
    lib.addVariant(saw, synthSaw(sr, 311.0f));
}
