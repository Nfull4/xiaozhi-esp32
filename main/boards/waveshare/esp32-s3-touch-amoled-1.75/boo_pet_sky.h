#ifndef BOO_PET_SKY_H
#define BOO_PET_SKY_H

#include <algorithm>
#include <cmath>
#include <cstdint>

// The background of the pet mode: sunshine from 8 to 19 o'clock, night afterwards, an hour of dawn and
// dusk in between. Draws one RGB565 picture for the whole round screen.
namespace BooPetSky {
constexpr int kSize = 466;
constexpr int kSpace = 4;  // This scene has no day

inline float Smooth(float v) {
    v = std::clamp(v, 0.0f, 1.0f);
    return v * v * (3 - 2 * v);
}
// 0 night, 1 day
inline float Daylight(float hour) { return hour < 13 ? Smooth(hour - 7) : Smooth(20 - hour); }

// Changes when a new picture is worth it: every minute at dawn and dusk, otherwise every ten
inline int Step(int scene, float hour) {
    const int minute = static_cast<int>(hour * 60);
    const float d = Daylight(hour);
    return scene * 10000 + (scene == kSpace ? 0 : d > 0 && d < 1 ? minute : minute / 10 * 10);
}

struct Color {
    float r, g, b;
};
inline Color Mix(const Color& a, const Color& b, float t) {
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
}

// Sun and moon stay beside the figure most of the time and pass quickly behind it
inline void Path(float part, float& x, float& y) {
    const float s = std::clamp(part, 0.0f, 1.0f) * 2 - 1;
    const float a = (s < 0 ? -1 : 1) * std::pow(std::fabs(s), 0.4f) * 1.45f;
    x = 233 + 158 * std::sin(a);
    y = 262 - 178 * std::cos(a);
}

class Painter {
public:
    explicit Painter(uint16_t* pixels) : pixels_(pixels) {}

    // Spreads the rounding, otherwise the sky would show stripes
    static uint16_t Pack(const Color& c, int x, int y) {
        static constexpr uint8_t kBayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
        const float d = (kBayer[(y & 3) * 4 + (x & 3)] + 0.5f) / 16;
        const int r = std::min(31, static_cast<int>(c.r * 31 / 255 + d));
        const int g = std::min(63, static_cast<int>(c.g * 63 / 255 + d));
        const int b = std::min(31, static_cast<int>(c.b * 31 / 255 + d));
        return static_cast<uint16_t>(r << 11 | g << 5 | b);
    }
    void Blend(int x, int y, const Color& c, float a) {
        uint16_t& p = pixels_[y * kSize + x];
        const Color old = {(p >> 11) * 255 / 31.0f, (p >> 5 & 63) * 255 / 63.0f, (p & 31) * 255 / 31.0f};
        p = Pack(Mix(old, c, a), x, y);
    }
    // Soft: how many pixels the edge fades over. Flat ones are clouds.
    void Disc(float cx, float cy, float radius, const Color& c, float opacity, float soft = 1.5f, float flat = 1) {
        if (opacity <= 0.01f) return;
        const int x0 = std::max(0, static_cast<int>(cx - radius)), x1 = std::min(kSize - 1, static_cast<int>(cx + radius) + 1);
        const int y0 = std::max(0, static_cast<int>(cy - radius / flat)), y1 = std::min(kSize - 1, static_cast<int>(cy + radius / flat) + 1);
        for (int y = y0; y <= y1; y++) {
            const float dy = (y - cy) * flat;
            for (int x = x0; x <= x1; x++) {
                const float d = std::sqrt((x - cx) * (x - cx) + dy * dy);
                if (d < radius) Blend(x, y, c, opacity * std::min(1.0f, (radius - d) / soft));
            }
        }
    }
    void Cloud(float x, float y, float size, const Color& c, float opacity) {
        // One height for all parts, so that they do not lie on each other visibly
        const int w = static_cast<int>(46 * size), h = static_cast<int>(24 * size);
        for (int py = -h; py <= h / 2; py++) {
            for (int px = -w; px <= w; px++) {
                const int sx = static_cast<int>(x) + px, sy = static_cast<int>(y) + py;
                if (sx < 0 || sy < 0 || sx >= kSize || sy >= kSize) continue;
                float cover = 0;
                static constexpr float kPuffs[][3] = {{-26, 0, 14}, {-6, -8, 17}, {17, -4, 15}, {31, 2, 11}};
                for (const auto& p : kPuffs) {
                    const float dx = px / size - p[0], dy = py / size - p[1];
                    cover = std::max(cover, std::min(1.0f, (p[2] - std::sqrt(dx * dx + dy * dy)) / 3));
                }
                cover = std::min(cover, std::clamp((9 - py / size) / 3, 0.0f, 1.0f));  // Flat below
                if (cover > 0) Blend(sx, sy, c, opacity * cover);
            }
        }
    }

private:
    uint16_t* pixels_;
};

inline void Draw(uint16_t* pixels, int scene, float hour) {
    const bool space = scene == kSpace;
    const float day = space ? 0 : Daylight(hour);
    const float glow = 4 * day * (1 - day);  // Strongest in the middle of dawn and dusk
    const Color night_top = space ? Color{4, 4, 16} : Color{5, 9, 30}, night_low = space ? Color{24, 12, 52} : Color{26, 36, 82};
    const Color day_top = {38, 112, 190}, day_low = scene == 3 ? Color{168, 200, 222} : Color{134, 194, 226};
    const Color top = Mix(Mix(night_top, day_top, day), {92, 62, 128}, 0.55f * glow);
    const Color low = Mix(Mix(night_low, day_low, day), {250, 138, 72}, 0.80f * glow);
    // Near and far ground by day, the night takes most of the light
    static constexpr Color kGround[][2] = {{{74, 146, 92}, {104, 172, 128}},
                                           {{86, 160, 62}, {126, 186, 88}},
                                           {{224, 196, 140}, {46, 134, 178}},
                                           {{222, 234, 244}, {186, 208, 228}},
                                           {{112, 108, 128}, {84, 80, 104}}};
    const auto lit = [&](Color c) {
        const float l = space ? 0.62f : 0.20f + 0.72f * day;
        c = {c.r * l * (0.72f + 0.28f * day), c.g * l * (0.82f + 0.18f * day), c.b * l};
        return Mix(c, {230, 120, 70}, 0.16f * glow);
    };
    const Color near = lit(kGround[scene][0]), far = lit(kGround[scene][1]);
    Painter paint(pixels);
    constexpr int kHorizon = 318;
    for (int y = 0; y < kSize; y++) {
        const float t = std::min(1.0f, y / static_cast<float>(kHorizon));
        const Color sky = Mix(top, low, t * t * 0.6f + t * 0.4f);
        for (int x = 0; x < kSize; x++) pixels[y * kSize + x] = Painter::Pack(sky, x, y);
    }
    // Stars, always at the same places
    uint32_t seed = 77;
    const auto random = [&seed](int n) {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<int>((seed >> 12) % static_cast<uint32_t>(n));
    };
    for (int i = 0; i < (space ? 90 : 55); i++) {
        const int x = 10 + random(446), y = 10 + random(300);
        const float size = 1.1f + random(12) / 10.0f, light = 0.35f + random(60) / 100.0f;
        paint.Disc(x, y, size, {255, 250, 225}, light * (1 - day) * (1 - day), 1);
    }
    float x, y;
    if (!space && hour > 6.9f && hour < 20.1f) {
        Path((hour - 7) / 13, x, y);
        const float up = std::max(day, 0.35f);
        paint.Disc(x, y, 74, {255, 226, 140}, 0.34f * up, 60);
        paint.Disc(x, y, 27, Mix({255, 150, 70}, {255, 214, 70}, day), up, 2);
        paint.Disc(x - 3, y - 3, 20, {255, 236, 140}, 0.55f * day, 14);
    }
    if (!space && day < 1) {
        Path((hour >= 19 ? hour - 19 : hour + 5) / 13, x, y);
        paint.Disc(x, y, 60, {190, 205, 255}, 0.16f * (1 - day), 50);
        paint.Disc(x, y, 23, {236, 232, 206}, 1 - day, 2);
        for (const auto& c : {Color{-7, -5, 6}, Color{8, 5, 4}, Color{-3, 10, 3}, Color{6, -9, 3}}) {
            paint.Disc(x + c.r, y + c.g, c.b, {204, 200, 178}, 0.8f * (1 - day), 2);
        }
    }
    if (space) {  // A planet with a ring
        paint.Disc(372, 96, 26, {214, 142, 92}, 1, 2);
        paint.Disc(365, 89, 17, {240, 182, 124}, 0.6f, 16);
        for (int i = 0; i < 200; i++) {
            const float a = i * 6.2832f / 200, rx = 42 * std::cos(a), ry = 10 * std::sin(a);
            if (ry > -3 || std::fabs(rx) > 26) paint.Disc(372 + rx * 0.96f - ry * 0.27f, 96 + rx * 0.27f + ry, 2, {232, 206, 170}, 0.7f, 1.2f);
        }
    } else {
        const Color cloud = Mix(Mix({52, 60, 98}, {246, 250, 252}, day), {255, 178, 140}, 0.5f * glow);
        const float opacity = 0.35f + 0.5f * day;
        paint.Cloud(92, 212, 0.9f, cloud, opacity);
        paint.Cloud(386, 188, 0.8f, cloud, opacity);
        paint.Cloud(150, 92, 0.7f, cloud, opacity * 0.8f);
        paint.Cloud(318, 82, 0.6f, cloud, opacity * 0.7f);
    }
    // The ground: a far and a near hill, at the beach the sea and the sand
    for (int px = 0; px < kSize; px++) {
        const bool sea = scene == 2;
        const float h1 = sea ? 306 : kHorizon - 10 + 13 * std::sin(px / 62.0f + 0.6f);
        const float h2 = sea ? 338 + 5 * std::sin(px / 34.0f) : kHorizon + 24 + 10 * std::sin(px / 88.0f + 3.4f);
        for (int py = static_cast<int>(h1); py < kSize; py++) {
            const float a1 = std::clamp(py - h1, 0.0f, 1.0f), a2 = std::clamp((py - h2) / (sea ? 3 : 1.5f), 0.0f, 1.0f);
            const float shade = 1 - 0.42f * (py - h1) / (kSize - h1);  // Darker below, where the buttons are
            const Color c = Mix(far, near, a2);
            const Color shown = {c.r * shade, c.g * shade, c.b * shade};
            a1 >= 1 ? void(pixels[py * kSize + px] = Painter::Pack(shown, px, py)) : paint.Blend(px, py, shown, a1);
        }
    }
    if (space) {
        for (const auto& c : {Color{120, 352, 15}, Color{352, 346, 19}, Color{300, 372, 9}, Color{176, 372, 11}}) {
            paint.Disc(c.r, c.g, c.b, {44, 42, 56}, 0.7f, 3, 2.4f);
        }
    }
}
}  // namespace BooPetSky

#endif  // BOO_PET_SKY_H
