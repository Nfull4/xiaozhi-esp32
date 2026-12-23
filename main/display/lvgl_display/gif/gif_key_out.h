#ifndef GIF_KEY_OUT_H
#define GIF_KEY_OUT_H

#include <cstdint>

// The figures are drawn on black. Makes the black around them transparent, so that something can be
// shown behind: starting at the edges, once downwards and once upwards. Black inside the figure
// stays, except for larger pure black gaps (between the legs of a robot for example). The canvas is
// ARGB8888, pixels that were not drawn anew keep their state.
class GifKeyOut {
public:
    static void Run(uint8_t* canvas, int width, int height) {
        auto* pixels = reinterpret_cast<uint32_t*>(canvas);
        for (int y = 0; y < height; y++) {
            uint32_t* row = pixels + y * width;
            Spread(row, 0, width);
            Spread(row, width - 1, width);
            Row(row, y > 0 ? row - width : nullptr, width);
            Gaps(row, width);
        }
        for (int y = height - 2; y >= 0; y--) {
            uint32_t* row = pixels + y * width;
            Row(row, row + width, width);
        }
        for (int y = 0; y < height; y++) {
            Soften(pixels + y * width, y > 0 ? pixels + (y - 1) * width : nullptr,
                   y + 1 < height ? pixels + (y + 1) * width : nullptr, width);
        }
    }

private:
    static constexpr uint32_t kDark = 22;  // Up to here it is background
    static constexpr int kGap = 7;         // Pure black for so many pixels in a row

    static bool Open(uint32_t p) { return p >> 24 == 0; }
    static bool Dark(uint32_t p) {
        return (p & 0xFF) <= kDark && (p >> 8 & 0xFF) <= kDark && (p >> 16 & 0xFF) <= kDark;
    }
    static void Spread(uint32_t* row, int x, int width) {
        if (Open(row[x]) || !Dark(row[x])) return;
        for (int i = x; i >= 0 && !Open(row[i]) && Dark(row[i]); i--) {
            if (i != x) row[i] &= 0xFFFFFF;
        }
        for (int i = x; i < width && !Open(row[i]) && Dark(row[i]); i++) row[i] &= 0xFFFFFF;
    }
    static void Row(uint32_t* row, const uint32_t* next, int width) {
        if (next == nullptr) return;
        for (int x = 0; x < width; x++) {
            if (Open(next[x]) && !Open(row[x])) Spread(row, x, width);
        }
    }
    static void Gaps(uint32_t* row, int width) {
        for (int x = kGap; x < width; x += kGap) {  // Every long gap contains one of these
            const auto pure = [](uint32_t p) { return p >> 24 != 0 && (p & 0xFCFCFC) == 0; };
            if (!pure(row[x])) continue;
            int left = x, right = x;
            while (left > 0 && pure(row[left - 1])) --left;
            while (right + 1 < width && pure(row[right + 1])) ++right;
            if (right - left + 1 >= 2 * kGap) Spread(row, x, width);
        }
    }
    // What is left of the black at the edge
    static void Soften(uint32_t* row, const uint32_t* above, const uint32_t* below, int width) {
        for (int x = 0; x < width; x++) {
            const uint32_t p = row[x];
            if (p >> 24 != 255) continue;
            if ((x > 0 && Open(row[x - 1])) || (x + 1 < width && Open(row[x + 1])) ||
                (above != nullptr && Open(above[x])) || (below != nullptr && Open(below[x]))) {
                uint32_t b = p & 0xFF;
                if ((p >> 8 & 0xFF) > b) b = p >> 8 & 0xFF;
                if ((p >> 16 & 0xFF) > b) b = p >> 16 & 0xFF;
                if (b < 90) row[x] = (p & 0xFFFFFF) | (b * 254 / 90 + 1) << 24;
            }
        }
    }
};

#endif  // GIF_KEY_OUT_H
