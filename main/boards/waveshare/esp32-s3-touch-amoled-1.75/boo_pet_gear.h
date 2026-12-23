// The drawings of the things to wear and how they fit the figures
#ifndef BOO_PET_GEAR_H
#define BOO_PET_GEAR_H

#include <lvgl.h>
#include <src/misc/cache/instance/lv_image_cache.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>

#include "boo_pet_items.h"

namespace BooPetGear {
struct Drawing {
    const uint8_t* colors;  // 256 times red, green, blue, opacity
    const uint8_t* pixels;  // Packed, see Unpack
    uint8_t left, top, width, height;  // Of the drawn part in a square of 128
};
constexpr int kDrawingCount = BooPetItems::kCount;
extern const Drawing kDrawings[kDrawingCount];

// Where things belong, in the figure's own pixels
struct Body {
    int width;  // Of the picture, tells the figures apart
    int height;
    float head_x, head_top, head_w, ear_y;
    float eye_x, eye_y, eye_d;  // d: distance between the eyes
    float neck_x, neck_y, chest_x, chest_y, chest_w;
    float hand_x, hand_y, hand_w;
    float tilt;  // Of the head in degrees
};

inline const Body& BodyFor(int width) {
    static constexpr Body kBodies[] = {
        {190, 336, 94, 14, 98, 78, 73, 84, 50, 108, 132, 106, 172, 78, 62, 186, 92, -8},
        {181, 336, 101, 14, 132, 112, 98, 106, 44, 98, 170, 98, 207, 100, 132, 222, 84, 0},
        {210, 336, 107, 8, 80, 58, 115, 52, 31, 104, 100, 110, 158, 104, 150, 232, 80, 4},
        {252, 336, 113, 10, 104, 98, 118, 87, 36, 124, 161, 122, 236, 150, 186, 250, 84, -5},
        {275, 312, 148, 46, 138, 118, 148, 120, 64, 148, 180, 148, 226, 128, 224, 214, 92, 0},
        {299, 336, 170, 12, 130, 84, 171, 85, 58, 160, 140, 153, 196, 142, 240, 236, 96, 12},
        {300, 240, 150, 44, 210, 120, 150, 122, 132, 150, 200, 150, 212, 104, 232, 206, 84, 0}};
    const Body* best = &kBodies[0];
    for (const Body& b : kBodies) {
        if (std::abs(b.width - width) < std::abs(best->width - width)) {
            best = &b;
        }
    }
    return *best;
}

// Middle and size (of the whole 128 square) on the figure
struct Fit {
    float x, y, w, h, tilt;
};

inline Fit FitOn(const Body& b, int item) {
    using namespace BooPetItems;
    const float w = b.head_w;
    const float glasses = b.eye_d * 128 / 54;
    switch (kItems[item].sits) {
        case kOnEars: {  // Headphones: the band over the head, the cups on the ears
            const float h = (b.ear_y - b.head_top + 6) * 128 / 76;
            return {b.head_x, b.head_top - 6 + h * 52 / 128, w * 1.2f, h, b.tilt};
        }
        case kCap: return {b.head_x, b.head_top + 0.12f * w, w * 1.12f, w * 1.0f, b.tilt};
        case kParty: return {b.head_x, b.head_top - 0.10f * w, w * 0.72f, w * 0.72f, b.tilt + 6};
        case kHelmet: return {(b.head_x + b.eye_x) / 2, b.eye_y - 0.10f * w, w * 1.38f, w * 1.38f, b.tilt / 2};
        case kCrown: return {b.head_x, b.head_top + 0.02f * w, w * 0.8f, w * 0.7f, b.tilt};
        case kHat: return {b.head_x, b.head_top - 0.07f * w, w * 0.92f, w * 0.68f, b.tilt};
        case kBrim: return {b.head_x, b.head_top - 0.02f * w, w * 1.3f, w * 1.0f, b.tilt};
        case kWreath: return {b.head_x, b.head_top - 0.02f * w, w * 1.0f, w * 0.8f, b.tilt};
        case kHalo: return {b.head_x, b.head_top - 0.12f * w, w * 0.85f, w * 0.8f, b.tilt};
        case kGlasses: return {b.eye_x, b.eye_y, glasses, glasses, b.tilt};
        case kDiving: return {b.eye_x, b.eye_y - 0.01f * glasses, glasses, glasses, b.tilt};
        case kNose: return {b.eye_x, b.eye_y + 0.42f * b.eye_d, b.eye_d * 0.6f, b.eye_d * 0.6f, 0};
        case kBeard: return {b.eye_x, b.eye_y + 0.62f * b.eye_d, b.eye_d * 1.25f, b.eye_d * 1.1f, b.tilt};
        case kScarf: return {b.neck_x, b.neck_y + 0.18f * b.chest_w, b.chest_w * 1.1f, b.chest_w * 1.0f, 0};
        case kBow: return {b.neck_x, b.neck_y + 0.02f * b.chest_w, b.chest_w * 0.6f, b.chest_w * 0.6f, 0};
        case kChain: return {b.neck_x, b.neck_y + 0.30f * b.chest_w, b.chest_w * 0.85f, b.chest_w * 0.8f, 0};
        case kMedal: return {b.chest_x, b.chest_y - 0.02f * b.chest_w, b.chest_w * 0.7f, b.chest_w * 0.7f, 0};
        case kSuit: return {b.chest_x, b.chest_y, b.chest_w * 1.36f, b.chest_w * 1.3f, 0};
        case kHeld: return {b.hand_x, b.hand_y, b.hand_w, b.hand_w, 0};
        // The lower end is in the hand
        case kOverHand: return {b.hand_x, b.hand_y - 0.42f * b.hand_w, b.hand_w * 1.1f, b.hand_w * 1.1f, 0};
        default: return {0, 0, 74, 74, 0};  // Companions stand beside
    }
}

// A drawing in its final size, kept in memory. Drawing it scaled every time would be slow.
class Picture {
public:
    ~Picture() { Free(); }
    Picture() = default;
    Picture(const Picture&) = delete;
    Picture& operator=(const Picture&) = delete;

    const lv_image_dsc_t* dsc() const { return &dsc_; }
    bool ready() const { return data_ != nullptr; }
    // Middle of the picture relative to the middle of the square, in pixels
    float dx() const { return dx_; }
    float dy() const { return dy_; }

    // 0 to 127: one more than that many pixels follow, from 128: the next one n - 126 times
    static uint8_t* Unpack(const Drawing& d) {
        const int size = d.width * d.height;
        auto* out = static_cast<uint8_t*>(std::malloc(size));
        const uint8_t* p = d.pixels;
        for (int i = 0; out != nullptr && i < size;) {
            const int n = *p++;
            const int count = std::min(n < 128 ? n + 1 : n - 126, size - i);
            for (int k = 0; k < count; k++) out[i++] = n < 128 ? *p++ : *p;
            if (n >= 128) ++p;
        }
        return out;
    }

    bool Render(int item, float width, float height, float tilt) {
        if (item < 0 || item >= kDrawingCount) {
            Free();
            return false;
        }
        return Render(kDrawings[item], width, height, tilt);
    }

    bool Render(const Drawing& d, float width, float height, float tilt) {
        Free();
        const float sx = std::clamp(width, 16.0f, 330.0f) / 128, sy = std::clamp(height, 16.0f, 330.0f) / 128;
        const float c = std::cos(tilt * 3.14159265f / 180), s = std::sin(tilt * 3.14159265f / 180);
        float x0 = 1e6f, y0 = 1e6f, x1 = -1e6f, y1 = -1e6f;
        for (int i = 0; i < 4; i++) {
            const float px = (d.left + (i & 1 ? d.width : 0) - 64) * sx;
            const float py = (d.top + (i & 2 ? d.height : 0) - 64) * sy;
            const float qx = px * c - py * s, qy = px * s + py * c;
            x0 = std::min(x0, qx), x1 = std::max(x1, qx);
            y0 = std::min(y0, qy), y1 = std::max(y1, qy);
        }
        const int left = static_cast<int>(std::floor(x0)), top = static_cast<int>(std::floor(y0));
        const int w = static_cast<int>(std::ceil(x1)) - left, h = static_cast<int>(std::ceil(y1)) - top;
        data_ = static_cast<uint8_t*>(std::malloc(static_cast<size_t>(w) * h * 3));
        uint8_t* const pixels = data_ != nullptr ? Unpack(d) : nullptr;
        if (pixels == nullptr) {
            std::free(data_);
            data_ = nullptr;
            return false;
        }
        auto* color = reinterpret_cast<uint16_t*>(data_);
        uint8_t* opa = data_ + static_cast<size_t>(w) * h * 2;
        // Average of 3x3 points when it gets smaller, 2x2 otherwise
        const int n = std::min(sx, sy) < 0.6f ? 3 : 2;
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                int r = 0, g = 0, b = 0, a = 0;
                for (int k = 0; k < n * n; k++) {
                    const float qx = left + x + (k % n + 0.5f) / n, qy = top + y + (k / n + 0.5f) / n;
                    const int u = static_cast<int>(std::floor((qx * c + qy * s) / sx + 64)) - d.left;
                    const int v = static_cast<int>(std::floor((qy * c - qx * s) / sy + 64)) - d.top;
                    if (u < 0 || v < 0 || u >= d.width || v >= d.height) {
                        continue;
                    }
                    const uint8_t* p = d.colors + 4 * pixels[v * d.width + u];
                    r += p[0] * p[3], g += p[1] * p[3], b += p[2] * p[3], a += p[3];
                }
                const int i = y * w + x;
                color[i] = a == 0 ? 0 : static_cast<uint16_t>(((r / a >> 3) << 11) | ((g / a >> 2) << 5) | (b / a >> 3));
                opa[i] = static_cast<uint8_t>(a / (n * n));
            }
        }
        std::free(pixels);
        dsc_ = {};
        dsc_.header.magic = LV_IMAGE_HEADER_MAGIC;
        dsc_.header.cf = LV_COLOR_FORMAT_RGB565A8;
        dsc_.header.w = w;
        dsc_.header.h = h;
        dsc_.header.stride = w * 2;
        dsc_.data_size = static_cast<uint32_t>(w) * h * 3;
        dsc_.data = data_;
        dx_ = left + w / 2.0f;
        dy_ = top + h / 2.0f;
        return true;
    }

    // Nothing may show the picture any more
    void Free() {
        if (data_ != nullptr) {
            lv_image_cache_drop(&dsc_);
            std::free(data_);
            data_ = nullptr;
        }
    }

private:
    lv_image_dsc_t dsc_ = {};
    uint8_t* data_ = nullptr;
    float dx_ = 0, dy_ = 0;
};
}  // namespace BooPetGear

#endif  // BOO_PET_GEAR_H
