#ifndef BOO_SHAKE_H
#define BOO_SHAKE_H

#include <cmath>
#include <cstdint>

// Recognizes shaking by hand: several strong strokes back and forth in a short time. Walking,
// a knock on the table or turning the device do not count. Pure logic, tested on the host.
class BooShakeDetector {
public:
    static constexpr float kStrokeMg = 1500;   // strength of a stroke without gravity
    static constexpr int kStrokes = 5;
    static constexpr int64_t kWindowMs = 1600;  // all strokes have to fit in here
    static constexpr int64_t kPauseMs = 4000;   // after a reaction

    // x, y, z in mg, about every 33 ms. Returns true once per shaking.
    bool Update(int x, int y, int z, int64_t now_ms, int64_t pause_ms = kPauseMs) {
        const float a[3] = {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
        if (!started_) {
            started_ = true;
            for (int i = 0; i < 3; i++) {
                gravity_[i] = a[i];
            }
            return false;
        }
        float d[3];
        float square = 0;
        float dot = 0;
        for (int i = 0; i < 3; i++) {
            gravity_[i] += (a[i] - gravity_[i]) * 0.1f;
            d[i] = a[i] - gravity_[i];
            square += d[i] * d[i];
            dot += d[i] * last_[i];
        }
        if (square < kStrokeMg * kStrokeMg || now_ms < pause_until_ms_) {
            return false;
        }
        if (count_ > 0 && now_ms - times_[(count_ - 1) % kStrokes] > kWindowMs) {
            count_ = 0;
        }
        if (count_ > 0 && dot >= 0) {
            return false;  // Still the same stroke
        }
        for (int i = 0; i < 3; i++) {
            last_[i] = d[i];
        }
        times_[count_ % kStrokes] = now_ms;
        count_++;
        // The slot written next holds the oldest of the last kStrokes strokes
        if (count_ < kStrokes || now_ms - times_[count_ % kStrokes] > kWindowMs) {
            return false;
        }
        count_ = 0;
        pause_until_ms_ = now_ms + pause_ms;
        return true;
    }

private:
    bool started_ = false;
    float gravity_[3] = {};
    float last_[3] = {};
    int64_t times_[kStrokes] = {};
    unsigned count_ = 0;
    int64_t pause_until_ms_ = 0;
};

#endif  // BOO_SHAKE_H
