#include "Renderer.h"
#include "GLLoader.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <cmath>
#include <cstdio>
#include <vector>

namespace {

constexpr float kPi = 3.14159265358979f;

const char* kLineVS = R"(#version 330 core
layout(location = 0) in vec3 aPos;
uniform mat4 uMVP;
uniform vec3 uOffset;   // world-space offset (dev preview shapes; 0 otherwise)
uniform float uScale;   // uniform scale (paint brush ring; 1 otherwise)
out vec3 vWorld;
void main() {
    vWorld = aPos * uScale + uOffset;
    gl_Position = uMVP * vec4(vWorld, 1.0);
}
)";

const char* kLineFS = R"(#version 330 core
in vec3 vWorld;
uniform vec3 uColor;
uniform float uBrightness;
uniform vec3 uPlayerPos;
uniform float uFadeRadius;    // <= 0: no distance fade
uniform vec3 uFlashPos;       // world-space contact point of the last bump
uniform float uFlashAmount;   // 0..1 flash intensity (decays on game thread)
uniform float uFlashRadius;   // falloff radius around the contact point
out vec4 fragColor;
void main() {
    float a = 1.0;
    if (uFadeRadius > 0.0) {
        float d = distance(vWorld, uPlayerPos);
        a = clamp(1.0 - d / uFadeRadius, 0.0, 1.0);
        a *= a;
    }
    // Localized bump flash: brighten only the surface near the touch point.
    float bright = uBrightness;
    if (uFlashAmount > 0.001) {
        float fd = distance(vWorld, uFlashPos);
        float falloff = clamp(1.0 - fd / uFlashRadius, 0.0, 1.0);
        bright += uFlashAmount * falloff * falloff;
    }
    fragColor = vec4(uColor * bright * a, 1.0);
}
)";

const char* kGlowVS = R"(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in float aAlpha;
uniform mat4 uMVP;
uniform vec3 uOffset;
out float vAlpha;
void main() {
    vAlpha = aAlpha;
    gl_Position = uMVP * vec4(aPos + uOffset, 1.0);
}
)";

const char* kGlowFS = R"(#version 330 core
in float vAlpha;
uniform vec3 uColor;
uniform float uIntensity;
out vec4 fragColor;
void main() {
    fragColor = vec4(uColor * uIntensity * vAlpha, 1.0);
}
)";

const char* kOverlayVS = R"(#version 330 core
layout(location = 0) in vec2 aPos;    // pixels, origin top-left
layout(location = 1) in vec4 aColor;
uniform vec2 uScreen;                 // framebuffer size in pixels
out vec4 vColor;
void main() {
    vColor = aColor;
    gl_Position = vec4(aPos.x / uScreen.x * 2.0 - 1.0,
                       1.0 - aPos.y / uScreen.y * 2.0, 0.0, 1.0);
}
)";

const char* kOverlayFS = R"(#version 330 core
in vec4 vColor;
out vec4 fragColor;
void main() { fragColor = vColor; }
)";

// Classic 5x7 pixel font, ASCII 32..95 (space .. underscore). Each glyph is
// 7 rows, 5 bits per row, MSB = leftmost column. Lowercase is mapped to
// uppercase at draw time; anything else falls back to '?'.
constexpr unsigned char kFont5x7[64][7] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // space
    {0x04,0x04,0x04,0x04,0x04,0x00,0x04}, // !
    {0x0A,0x0A,0x0A,0x00,0x00,0x00,0x00}, // "
    {0x0A,0x0A,0x1F,0x0A,0x1F,0x0A,0x0A}, // #
    {0x04,0x0F,0x14,0x0E,0x05,0x1E,0x04}, // $
    {0x18,0x19,0x02,0x04,0x08,0x13,0x03}, // %
    {0x0C,0x12,0x14,0x08,0x15,0x12,0x0D}, // &
    {0x0C,0x04,0x08,0x00,0x00,0x00,0x00}, // '
    {0x02,0x04,0x08,0x08,0x08,0x04,0x02}, // (
    {0x08,0x04,0x02,0x02,0x02,0x04,0x08}, // )
    {0x00,0x04,0x15,0x0E,0x15,0x04,0x00}, // *
    {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}, // +
    {0x00,0x00,0x00,0x00,0x0C,0x04,0x08}, // ,
    {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}, // -
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}, // .
    {0x00,0x01,0x02,0x04,0x08,0x10,0x00}, // /
    {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, // 0
    {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, // 1
    {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}, // 2
    {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}, // 3
    {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, // 4
    {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, // 5
    {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, // 6
    {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, // 7
    {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, // 8
    {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, // 9
    {0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00}, // :
    {0x00,0x0C,0x0C,0x00,0x0C,0x04,0x08}, // ;
    {0x02,0x04,0x08,0x10,0x08,0x04,0x02}, // <
    {0x00,0x00,0x1F,0x00,0x1F,0x00,0x00}, // =
    {0x08,0x04,0x02,0x01,0x02,0x04,0x08}, // >
    {0x0E,0x11,0x01,0x02,0x04,0x00,0x04}, // ?
    {0x0E,0x11,0x01,0x0D,0x15,0x15,0x0E}, // @
    {0x0E,0x11,0x11,0x11,0x1F,0x11,0x11}, // A
    {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}, // B
    {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, // C
    {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}, // D
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, // E
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}, // F
    {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, // G
    {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}, // H
    {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, // I
    {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}, // J
    {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, // K
    {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}, // L
    {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, // M
    {0x11,0x11,0x19,0x15,0x13,0x11,0x11}, // N
    {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, // O
    {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}, // P
    {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, // Q
    {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}, // R
    {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, // S
    {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}, // T
    {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, // U
    {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}, // V
    {0x11,0x11,0x11,0x15,0x15,0x15,0x0A}, // W
    {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}, // X
    {0x11,0x11,0x11,0x0A,0x04,0x04,0x04}, // Y
    {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}, // Z
    {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E}, // [
    {0x00,0x10,0x08,0x04,0x02,0x01,0x00}, // backslash
    {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}, // ]
    {0x04,0x0A,0x11,0x00,0x00,0x00,0x00}, // ^
    {0x00,0x00,0x00,0x00,0x00,0x00,0x1F}, // _
};

const unsigned char* glyphFor(char c) {
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    if (c < 32 || c > 95) c = '?';
    return kFont5x7[c - 32];
}

unsigned compileShader(GLenum type, const char* src) {
    const GLuint sh = glCreateShader(type);
    glShaderSource(sh, 1, &src, nullptr);
    glCompileShader(sh);
    GLint ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetShaderInfoLog(sh, sizeof(log), nullptr, log);
        std::fprintf(stderr, "Shader compile error: %s\n", log);
        return 0;
    }
    return sh;
}

unsigned linkProgram(const char* vs, const char* fs) {
    const GLuint v = compileShader(GL_VERTEX_SHADER, vs);
    const GLuint f = compileShader(GL_FRAGMENT_SHADER, fs);
    if (v == 0 || f == 0) return 0;
    const GLuint prog = glCreateProgram();
    glAttachShader(prog, v);
    glAttachShader(prog, f);
    glLinkProgram(prog);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetProgramInfoLog(prog, sizeof(log), nullptr, log);
        std::fprintf(stderr, "Program link error: %s\n", log);
        return 0;
    }
    return prog;
}

void pushLine(std::vector<float>& v, const glm::vec3& a, const glm::vec3& b) {
    v.insert(v.end(), { a.x, a.y, a.z, b.x, b.y, b.z });
}

void appendCircle(std::vector<float>& v, const glm::vec3& center, float r, int segs) {
    for (int i = 0; i < segs; ++i) {
        const float a0 = 2.0f * kPi * static_cast<float>(i) / segs;
        const float a1 = 2.0f * kPi * static_cast<float>(i + 1) / segs;
        pushLine(v, center + glm::vec3(r * std::cos(a0), r * std::sin(a0), 0.0f),
                    center + glm::vec3(r * std::cos(a1), r * std::sin(a1), 0.0f));
    }
}

void appendCylinder(std::vector<float>& v, const glm::vec2& c, float r, float z0, float z1) {
    constexpr int kSegs = 14;
    appendCircle(v, { c.x, c.y, z0 }, r, kSegs);
    appendCircle(v, { c.x, c.y, z1 }, r, kSegs);
    for (int i = 0; i < 6; ++i) {
        const float a = 2.0f * kPi * static_cast<float>(i) / 6.0f;
        const glm::vec3 off(r * std::cos(a), r * std::sin(a), 0.0f);
        pushLine(v, glm::vec3(c.x, c.y, z0) + off, glm::vec3(c.x, c.y, z1) + off);
    }
}

void appendCone(std::vector<float>& v, const glm::vec2& c, float baseZ, float r, float height) {
    constexpr int kSegs = 12;
    appendCircle(v, { c.x, c.y, baseZ }, r, kSegs);
    const glm::vec3 apex(c.x, c.y, baseZ + height);
    for (int i = 0; i < 6; ++i) {
        const float a = 2.0f * kPi * static_cast<float>(i) / 6.0f;
        pushLine(v, glm::vec3(c.x + r * std::cos(a), c.y + r * std::sin(a), baseZ), apex);
    }
}

void appendBox(std::vector<float>& v, const glm::vec3& center, const glm::vec3& half) {
    const glm::vec3 mn = center - half, mx = center + half;
    const glm::vec3 p[8] = {
        { mn.x, mn.y, mn.z }, { mx.x, mn.y, mn.z }, { mx.x, mx.y, mn.z }, { mn.x, mx.y, mn.z },
        { mn.x, mn.y, mx.z }, { mx.x, mn.y, mx.z }, { mx.x, mx.y, mx.z }, { mn.x, mx.y, mx.z },
    };
    const int e[12][2] = { {0,1},{1,2},{2,3},{3,0}, {4,5},{5,6},{6,7},{7,4}, {0,4},{1,5},{2,6},{3,7} };
    for (auto& edge : e) pushLine(v, p[edge[0]], p[edge[1]]);
}

void appendDiamond(std::vector<float>& v, const glm::vec3& c, float r) {
    const glm::vec3 px(r, 0, 0), py(0, r, 0), pz(0, 0, r);
    const glm::vec3 pts[6] = { c + px, c - px, c + py, c - py, c + pz, c - pz };
    const int e[12][2] = { {0,2},{2,1},{1,3},{3,0}, {0,4},{2,4},{1,4},{3,4}, {0,5},{2,5},{1,5},{3,5} };
    for (auto& edge : e) pushLine(v, pts[edge[0]], pts[edge[1]]);
}

} // namespace

bool Renderer::init(const Scene& scene) {
    lineProgram_ = linkProgram(kLineVS, kLineFS);
    glowProgram_ = linkProgram(kGlowVS, kGlowFS);
    overlayProgram_ = linkProgram(kOverlayVS, kOverlayFS);
    if (lineProgram_ == 0 || glowProgram_ == 0 || overlayProgram_ == 0) return false;
    uOverlayScreen_ = glGetUniformLocation(overlayProgram_, "uScreen");

    // ---- Overlay: dynamic quad buffer, (x y) + (r g b a) per vertex ----
    glGenVertexArrays(1, &overlayVAO_);
    glBindVertexArray(overlayVAO_);
    glGenBuffers(1, &overlayVBO_);
    glBindBuffer(GL_ARRAY_BUFFER, overlayVBO_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE_, 6 * sizeof(float), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE_, 6 * sizeof(float),
                          reinterpret_cast<const void*>(2 * sizeof(float)));
    glBindVertexArray(0);

    uLineMVP_ = glGetUniformLocation(lineProgram_, "uMVP");
    uLineColor_ = glGetUniformLocation(lineProgram_, "uColor");
    uLineBright_ = glGetUniformLocation(lineProgram_, "uBrightness");
    uLinePlayer_ = glGetUniformLocation(lineProgram_, "uPlayerPos");
    uLineFade_ = glGetUniformLocation(lineProgram_, "uFadeRadius");
    uLineFlashPos_ = glGetUniformLocation(lineProgram_, "uFlashPos");
    uLineFlashAmount_ = glGetUniformLocation(lineProgram_, "uFlashAmount");
    uLineFlashRadius_ = glGetUniformLocation(lineProgram_, "uFlashRadius");
    uLineOffset_ = glGetUniformLocation(lineProgram_, "uOffset");
    uLineScale_ = glGetUniformLocation(lineProgram_, "uScale");
    uGlowMVP_ = glGetUniformLocation(glowProgram_, "uMVP");
    uGlowOffset_ = glGetUniformLocation(glowProgram_, "uOffset");
    uGlowColor_ = glGetUniformLocation(glowProgram_, "uColor");
    uGlowIntensity_ = glGetUniformLocation(glowProgram_, "uIntensity");

    // ---- Line geometry: VAO/VBO created once, data uploaded (and re-uploaded
    //      on dev-mode scene edits) by uploadSceneGeometry ----
    glGenVertexArrays(1, &lineVAO_);
    glBindVertexArray(lineVAO_);
    glGenBuffers(1, &lineVBO_);
    glBindBuffer(GL_ARRAY_BUFFER, lineVBO_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE_, 3 * sizeof(float), nullptr);
    uploadSceneGeometry(scene);

    // ---- Glow geometry (triangles, position + per-vertex alpha) ----
    std::vector<float> glow;  // x y z a
    auto pushGlowVert = [&](float x, float y, float z, float a) {
        glow.insert(glow.end(), { x, y, z, a });
    };
    // Player disc: fan around origin (offset via uniform), radius 1 m
    discFirst_ = 0;
    {
        constexpr int kSegs = 24;
        for (int i = 0; i < kSegs; ++i) {
            const float a0 = 2.0f * kPi * static_cast<float>(i) / kSegs;
            const float a1 = 2.0f * kPi * static_cast<float>(i + 1) / kSegs;
            pushGlowVert(0.0f, 0.0f, 0.01f, 1.0f);
            pushGlowVert(std::cos(a0), std::sin(a0), 0.01f, 0.0f);
            pushGlowVert(std::cos(a1), std::sin(a1), 0.01f, 0.0f);
        }
        discCount_ = static_cast<int>(glow.size() / 4);
    }
    // Creek band: strip with bright centerline fading to the edges
    creekFirst_ = static_cast<int>(glow.size() / 4);
    {
        const float h = Scene::kHalfExtent;
        const float yc = Scene::kCreekY;
        const float yw = Scene::kCreekHalfWidth;
        // two quads: [yc-yw .. yc] and [yc .. yc+yw], center alpha 1
        const float z = 0.005f;
        auto quad = [&](float y0, float a0, float y1, float a1) {
            pushGlowVert(-h, y0, z, a0); pushGlowVert(h, y0, z, a0); pushGlowVert(h, y1, z, a1);
            pushGlowVert(-h, y0, z, a0); pushGlowVert(h, y1, z, a1); pushGlowVert(-h, y1, z, a1);
        };
        quad(yc - yw, 0.0f, yc, 1.0f);
        quad(yc, 1.0f, yc + yw, 0.0f);
        creekCount_ = static_cast<int>(glow.size() / 4) - creekFirst_;
    }

    glGenVertexArrays(1, &glowVAO_);
    glBindVertexArray(glowVAO_);
    glGenBuffers(1, &glowVBO_);
    glBindBuffer(GL_ARRAY_BUFFER, glowVBO_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(glow.size() * sizeof(float)),
                 glow.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE_, 4 * sizeof(float), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 1, GL_FLOAT, GL_FALSE_, 4 * sizeof(float),
                          reinterpret_cast<const void*>(3 * sizeof(float)));

    // ---- Painted-floor mesh (same layout as glow: pos3 + alpha) ----
    glGenVertexArrays(1, &floorVAO_);
    glBindVertexArray(floorVAO_);
    glGenBuffers(1, &floorVBO_);
    glBindBuffer(GL_ARRAY_BUFFER, floorVBO_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE_, 4 * sizeof(float), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 1, GL_FLOAT, GL_FALSE_, 4 * sizeof(float),
                          reinterpret_cast<const void*>(3 * sizeof(float)));
    uploadFloorGeometry(scene);

    glBindVertexArray(0);
    return true;
}

glm::vec3 Renderer::floorColor(int mat) {
    static const glm::vec3 kPalette[8] = {
        { 0.30f, 0.65f, 0.35f },  // 0 grass (only used for UI swatches)
        { 0.60f, 0.65f, 0.78f },  // 1 stone
        { 0.90f, 0.72f, 0.30f },  // sand/wood gold
        { 0.70f, 0.40f, 0.90f },  // purple
        { 0.30f, 0.88f, 0.80f },  // teal
        { 0.95f, 0.42f, 0.42f },  // red
        { 0.42f, 0.60f, 1.00f },  // blue
        { 0.80f, 0.90f, 0.40f },  // lime
    };
    return kPalette[((mat % 8) + 8) % 8];
}

void Renderer::uploadFloorGeometry(const Scene& scene) {
    // One quad per run of same-material cells per row; material 0 (the base
    // ground) stays unpainted -- the grid lines carry it. Sorted into one
    // draw range per material (the glow shader colors per draw call).
    std::vector<float> verts;  // x y z a
    floorRanges_.clear();
    const float z = 0.003f;    // below the creek band (0.005), above the grid
    auto pushQuad = [&](float x0, float y0, float x1, float y1) {
        const float q[6][2] = {
            { x0, y0 }, { x1, y0 }, { x1, y1 },
            { x0, y0 }, { x1, y1 }, { x0, y1 },
        };
        for (const auto& p : q)
            verts.insert(verts.end(), { p[0], p[1], z, 1.0f });
    };
    int maxMat = 0;
    for (const uint8_t c : scene.floor) maxMat = std::max(maxMat, static_cast<int>(c));
    for (int mat = 1; mat <= maxMat; ++mat) {
        FloorRange range;
        range.first = static_cast<int>(verts.size() / 4);
        range.material = mat;
        for (int j = 0; j < Scene::kGridN; ++j) {
            const float y0 = -Scene::kHalfExtent + static_cast<float>(j) * Scene::kCellSize;
            int i = 0;
            while (i < Scene::kGridN) {
                if (scene.cell(i, j) != mat) { ++i; continue; }
                int run = 1;
                while (i + run < Scene::kGridN && scene.cell(i + run, j) == mat) ++run;
                const float x0 = -Scene::kHalfExtent + static_cast<float>(i) * Scene::kCellSize;
                pushQuad(x0, y0, x0 + static_cast<float>(run) * Scene::kCellSize,
                         y0 + Scene::kCellSize);
                i += run;
            }
        }
        range.count = static_cast<int>(verts.size() / 4) - range.first;
        if (range.count > 0) floorRanges_.push_back(range);
    }

    glBindVertexArray(floorVAO_);
    glBindBuffer(GL_ARRAY_BUFFER, floorVBO_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(verts.size() * sizeof(float)),
                 verts.data(), GL_STATIC_DRAW);
    glBindVertexArray(0);
}

void Renderer::rebuildFloor(const Scene& scene) {
    uploadFloorGeometry(scene);
}

void Renderer::uploadSceneGeometry(const Scene& scene) {
    std::vector<float> verts;
    auto beginRange = [&]() { return static_cast<int>(verts.size() / 3); };
    ranges_.clear();

    for (size_t i = 0; i < scene.trees.size(); ++i) {
        const Tree& t = scene.trees[i];
        DrawRange r;
        r.first = beginRange();
        appendCylinder(verts, t.pos, t.trunkRadius, 0.0f, t.trunkHeight);
        appendCone(verts, t.pos, t.trunkHeight, t.canopyRadius, t.canopyHeight);
        r.count = beginRange() - r.first;
        r.color = { 0.35f, 1.0f, 0.45f };  // trees flash green
        r.treeIndex = static_cast<int>(i);
        ranges_.push_back(r);
    }
    for (size_t i = 0; i < scene.boulders.size(); ++i) {
        const Boulder& b = scene.boulders[i];
        DrawRange r;
        r.first = beginRange();
        appendBox(verts, b.center, b.half);
        r.count = beginRange() - r.first;
        r.color = { 1.0f, 0.55f, 0.3f };  // boulders flash orange
        r.boulderIndex = static_cast<int>(i);
        ranges_.push_back(r);
    }
    {
        // Creek edge lines + emitter markers, static dim range
        DrawRange r;
        r.first = beginRange();
        const float h = Scene::kHalfExtent;
        pushLine(verts, { -h, Scene::kCreekY - Scene::kCreekHalfWidth, 0.01f },
                        { h, Scene::kCreekY - Scene::kCreekHalfWidth, 0.01f });
        pushLine(verts, { -h, Scene::kCreekY + Scene::kCreekHalfWidth, 0.01f },
                        { h, Scene::kCreekY + Scene::kCreekHalfWidth, 0.01f });
        for (const Emitter& e : scene.emitters)
            appendDiamond(verts, e.pos, 0.15f);
        r.count = beginRange() - r.first;
        r.color = { 0.5f, 0.75f, 1.0f };
        ranges_.push_back(r);
    }
    // Ground grid (distance-faded in the shader)
    gridFirst_ = beginRange();
    {
        const float h = Scene::kHalfExtent;
        for (int i = -static_cast<int>(h); i <= static_cast<int>(h); ++i) {
            const float f = static_cast<float>(i);
            pushLine(verts, { f, -h, 0.0f }, { f, h, 0.0f });
            pushLine(verts, { -h, f, 0.0f }, { h, f, 0.0f });
        }
    }
    gridCount_ = beginRange() - gridFirst_;

    // Dev preview unit shapes at the origin, positioned at draw time via
    // uOffset: default-dimension tree, default boulder, emitter diamond.
    previewFirst_[0] = beginRange();
    {
        const Tree t{};  // default dims
        appendCylinder(verts, { 0.0f, 0.0f }, t.trunkRadius, 0.0f, t.trunkHeight);
        appendCone(verts, { 0.0f, 0.0f }, t.trunkHeight, t.canopyRadius, t.canopyHeight);
    }
    previewCount_[0] = beginRange() - previewFirst_[0];
    previewFirst_[1] = beginRange();
    appendBox(verts, { 0.0f, 0.0f, 0.45f }, { 0.55f, 0.5f, 0.45f });
    previewCount_[1] = beginRange() - previewFirst_[1];
    previewFirst_[2] = beginRange();
    appendDiamond(verts, { 0.0f, 0.0f, 0.0f }, 0.2f);
    previewCount_[2] = beginRange() - previewFirst_[2];
    // Unit ground circle (paint brush ring; z = 0 so uScale leaves it on the
    // ground -- the draw offset lifts it slightly)
    previewFirst_[3] = beginRange();
    appendCircle(verts, { 0.0f, 0.0f, 0.0f }, 1.0f, 48);
    previewCount_[3] = beginRange() - previewFirst_[3];

    glBindVertexArray(lineVAO_);
    glBindBuffer(GL_ARRAY_BUFFER, lineVBO_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(verts.size() * sizeof(float)),
                 verts.data(), GL_STATIC_DRAW);
    glBindVertexArray(0);
}

void Renderer::rebuildScene(const Scene& scene) {
    uploadSceneGeometry(scene);
    uploadFloorGeometry(scene);
}

void Renderer::shutdown() {
    if (lineVBO_) glDeleteBuffers(1, &lineVBO_);
    if (glowVBO_) glDeleteBuffers(1, &glowVBO_);
    if (floorVBO_) glDeleteBuffers(1, &floorVBO_);
    if (overlayVBO_) glDeleteBuffers(1, &overlayVBO_);
    if (lineVAO_) glDeleteVertexArrays(1, &lineVAO_);
    if (glowVAO_) glDeleteVertexArrays(1, &glowVAO_);
    if (floorVAO_) glDeleteVertexArrays(1, &floorVAO_);
    if (overlayVAO_) glDeleteVertexArrays(1, &overlayVAO_);
    if (lineProgram_) glDeleteProgram(lineProgram_);
    if (glowProgram_) glDeleteProgram(glowProgram_);
    if (overlayProgram_) glDeleteProgram(overlayProgram_);
}

void Renderer::drawOverlay(const std::vector<OverlayRect>& rects,
                           const std::vector<OverlayText>& texts,
                           int fbWidth, int fbHeight) {
    if (rects.empty() && texts.empty()) return;

    overlayVerts_.clear();
    auto pushQuad = [this](float x, float y, float w, float h, const glm::vec4& c) {
        const float v[6][2] = {
            { x, y }, { x + w, y }, { x + w, y + h },
            { x, y }, { x + w, y + h }, { x, y + h },
        };
        for (const auto& p : v)
            overlayVerts_.insert(overlayVerts_.end(), { p[0], p[1], c.r, c.g, c.b, c.a });
    };

    for (const OverlayRect& r : rects)
        pushQuad(r.x, r.y, r.w, r.h, r.color);

    for (const OverlayText& t : texts) {
        float cx = t.x;
        for (char ch : t.text) {
            const unsigned char* g = glyphFor(ch);
            for (int row = 0; row < 7; ++row)
                for (int col = 0; col < 5; ++col)
                    if (g[row] & (0x10 >> col))
                        pushQuad(cx + static_cast<float>(col) * t.scale,
                                 t.y + static_cast<float>(row) * t.scale,
                                 t.scale, t.scale, t.color);
            cx += 6.0f * t.scale;
        }
    }

    // Standard alpha blending: dark panels must dim the scene behind them
    // (the world pass uses additive, where black is a no-op).
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    glUseProgram(overlayProgram_);
    glUniform2f(uOverlayScreen_, static_cast<float>(fbWidth), static_cast<float>(fbHeight));
    glBindVertexArray(overlayVAO_);
    glBindBuffer(GL_ARRAY_BUFFER, overlayVBO_);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(overlayVerts_.size() * sizeof(float)),
                 overlayVerts_.data(), GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(overlayVerts_.size() / 6));

    glBindVertexArray(0);
    glDisable(GL_BLEND);
}

void Renderer::draw(const Scene& scene, const glm::vec3& eyePos, float yaw, float pitch,
                    int fbWidth, int fbHeight, float timeSeconds,
                    float groundGlowBoost, VisualMode mode,
                    const DevPreview* preview) {
    const bool fullBright = (mode == VisualMode::FullBright);
    const bool blackout = (mode == VisualMode::Blackout);
    glViewport(0, 0, fbWidth, fbHeight);
    glClearColor(0.0196f, 0.0196f, 0.0313f, 1.0f);  // #050508
    glClear(GL_COLOR_BUFFER_BIT);

    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);  // additive: draw order independent

    // World is X-right / Y-forward / Z-up; lookAt with up = +Z is the single
    // fixed rotation into GL's Y-up clip space.
    const float cp = std::cos(pitch);
    const glm::vec3 fwd{ -std::sin(yaw) * cp, std::cos(yaw) * cp, std::sin(pitch) };
    const glm::mat4 view = glm::lookAt(eyePos, eyePos + fwd, glm::vec3(0, 0, 1));
    const glm::mat4 proj = glm::perspective(glm::radians(70.0f),
        static_cast<float>(fbWidth) / static_cast<float>(std::max(fbHeight, 1)), 0.05f, 200.0f);
    const glm::mat4 mvp = proj * view;

    constexpr float kBaseBright = 0.08f;

    glUseProgram(lineProgram_);
    glUniformMatrix4fv(uLineMVP_, 1, GL_FALSE_, glm::value_ptr(mvp));
    glUniform3f(uLinePlayer_, eyePos.x, eyePos.y, 0.0f);
    glUniform1f(uLineFlashRadius_, 1.1f);
    glUniform3f(uLineOffset_, 0.0f, 0.0f, 0.0f);
    glUniform1f(uLineScale_, 1.0f);
    glBindVertexArray(lineVAO_);

    // Grid: very dim, distance-faded (stays visible in every mode -- it is
    // the proprioceptive ground reference, not an object outline). Blackout
    // hides everything else, so there the grid carries the whole sense of
    // ground: brighter and unfaded (visible in all directions).
    glUniform1f(uLineFade_, blackout ? 0.0f : 18.0f);
    glUniform1f(uLineFlashAmount_, 0.0f);
    glUniform3f(uLineColor_, 0.45f, 0.5f, 0.6f);
    glUniform1f(uLineBright_, fullBright ? 0.6f : blackout ? 0.14f : 0.05f);
    glDrawArrays(GL_LINES, gridFirst_, gridCount_);

    // Objects: base wireframe per mode + localized bump flash around the
    // contact point (the touched surface patch lights, not the whole object)
    glUniform1f(uLineFade_, 0.0f);
    const float objBase = blackout ? 0.0f : kBaseBright;
    for (const DrawRange& r : ranges_) {
        float flash = 0.0f;
        glm::vec3 flashPos{0.0f};
        if (r.treeIndex >= 0) {
            const Tree& t = scene.trees[static_cast<size_t>(r.treeIndex)];
            flash = t.flash;
            flashPos = t.flashPos;
        } else if (r.boulderIndex >= 0) {
            const Boulder& b = scene.boulders[static_cast<size_t>(r.boulderIndex)];
            flash = b.flash;
            flashPos = b.flashPos;
        } else if (blackout) {
            continue;  // creek edges / emitter markers hidden in blackout
        }
        glUniform3f(uLineColor_, r.color.x, r.color.y, r.color.z);
        glUniform1f(uLineBright_, fullBright ? 1.0f : objBase);
        glUniform1f(uLineFlashAmount_, fullBright ? 0.0f : flash);
        glUniform3f(uLineFlashPos_, flashPos.x, flashPos.y, flashPos.z);
        glDrawArrays(GL_LINES, r.first, r.count);
    }

    // Bugs: small diamonds that move every frame, drawn via the unit diamond
    // shape + uOffset (no geometry rebuild). Hidden in blackout like the
    // emitter markers; faint wing-beat shimmer from a fast brightness pulse.
    if (!blackout && !scene.bugs.empty()) {
        glUniform1f(uLineFlashAmount_, 0.0f);
        glUniform3f(uLineColor_, 1.0f, 0.55f, 0.85f);
        for (size_t i = 0; i < scene.bugs.size(); ++i) {
            const float shimmer = 0.12f + 0.06f * std::sin(
                timeSeconds * 9.0f + static_cast<float>(i) * 2.1f);
            glUniform1f(uLineBright_, fullBright ? 1.0f : shimmer);
            const glm::vec3& bp = scene.bugs[i].pos;
            glUniform3f(uLineOffset_, bp.x, bp.y, bp.z);
            glDrawArrays(GL_LINES, previewFirst_[2], previewCount_[2]);
        }
        glUniform3f(uLineOffset_, 0.0f, 0.0f, 0.0f);
    }

    // Dev placement ghost / paint brush ring: pulsing wireframe at the aim
    // point, visible in every mode (it is a dev tool, not part of the
    // proprioceptive look).
    if (preview != nullptr && preview->shape >= 0 && preview->shape < 4) {
        const float pulse = 0.35f + 0.25f * std::sin(timeSeconds * 6.0f);
        const glm::vec3 colors[4] = {
            { 0.35f, 1.0f, 0.45f },   // tree green
            { 1.0f, 0.55f, 0.3f },    // boulder orange
            { 0.6f, 0.8f, 1.0f },     // emitter blue
            { 1.0f, 1.0f, 1.0f },     // brush ring (usually overridden)
        };
        const glm::vec3 c = preview->hasColor ? preview->color : colors[preview->shape];
        glUniform1f(uLineFlashAmount_, 0.0f);
        glUniform3f(uLineColor_, c.x, c.y, c.z);
        glUniform1f(uLineBright_, pulse);
        glUniform3f(uLineOffset_, preview->pos.x, preview->pos.y, preview->pos.z);
        glUniform1f(uLineScale_, preview->shape == 3 ? preview->scale : 1.0f);
        glDrawArrays(GL_LINES, previewFirst_[preview->shape], previewCount_[preview->shape]);
        glUniform3f(uLineOffset_, 0.0f, 0.0f, 0.0f);
        glUniform1f(uLineScale_, 1.0f);
    }

    // Glow pass
    glUseProgram(glowProgram_);
    glUniformMatrix4fv(uGlowMVP_, 1, GL_FALSE_, glm::value_ptr(mvp));

    // Painted floor cells: one faint tinted pass per material. Hidden in
    // blackout (the floor is meant to be read by footstep sound there).
    if (!blackout && !floorRanges_.empty()) {
        glBindVertexArray(floorVAO_);
        glUniform3f(uGlowOffset_, 0.0f, 0.0f, 0.0f);
        for (const FloorRange& r : floorRanges_) {
            const glm::vec3 c = floorColor(r.material);
            glUniform3f(uGlowColor_, c.x, c.y, c.z);
            glUniform1f(uGlowIntensity_, fullBright ? 0.22f : 0.045f);
            glDrawArrays(GL_TRIANGLES, r.first, r.count);
        }
    }

    glBindVertexArray(glowVAO_);

    // Creek band: faint slow pulse. Hidden in blackout (like the creek edge
    // lines above) -- the water is meant to be found by ear there.
    if (!blackout) {
        const float pulse = 0.020f + 0.012f * (0.5f + 0.5f * std::sin(timeSeconds * 0.9f));
        glUniform3f(uGlowOffset_, 0.0f, 0.0f, 0.0f);
        glUniform3f(uGlowColor_, 0.3f, 0.6f, 1.0f);
        glUniform1f(uGlowIntensity_, fullBright ? 0.15f : pulse);
        glDrawArrays(GL_TRIANGLES, creekFirst_, creekCount_);
    }

    // Ground glow disc under the player (brightened briefly by footsteps)
    glUniform3f(uGlowOffset_, eyePos.x, eyePos.y, 0.0f);
    glUniform3f(uGlowColor_, 0.55f, 0.65f, 0.8f);
    glUniform1f(uGlowIntensity_, 0.08f + 0.25f * groundGlowBoost);
    glDrawArrays(GL_TRIANGLES, discFirst_, discCount_);

    glBindVertexArray(0);
    glDisable(GL_BLEND);
}
