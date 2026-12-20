#ifndef BOO_ORIENTATION_H
#define BOO_ORIENTATION_H

#include <cmath>

// Turns the measured tilt into a display rotation. Pure logic, so it can be tested on the host.
namespace BooOrientation {

enum Mode { kOff = 0, kQuarter = 1, kEighth = 2 };

struct Result {
    int display;  // 0, 90, 180 or 270, counter-clockwise
    int extra;    // -45, 0 or 45: what the robot turns on top of the display
};

inline int Wrap360(int angle) {
    angle %= 360;
    return angle < 0 ? angle + 360 : angle;
}

// Signed distance from b to a, -180..179
inline int Diff(int a, int b) {
    return Wrap360(a - b + 180) - 180;
}

class Tracker {
public:
    static constexpr int kHysteresis = 12;  // degrees past the halfway point before switching
    static constexpr int kStableSamples = 6;  // 6 x 100 ms

    // tilt: device angle in degrees (already calibrated), or a negative value when lying flat
    // Returns true when the target changed
    bool Update(int tilt, int mode) {
        if (mode == kOff) {
            return Set(0);
        }
        if (tilt < 0) {
            candidate_count_ = 0;  // flat: keep what is shown
            return false;
        }
        const int step = mode == kEighth ? 45 : 90;
        if (target_ % step != 0) {
            // The mode changed from 45 to 90 degree steps
            return Set(Nearest(tilt, step));
        }
        if (std::abs(Diff(tilt, target_)) <= step / 2 + kHysteresis) {
            candidate_count_ = 0;
            return false;
        }
        const int candidate = Nearest(tilt, step);
        if (candidate != candidate_) {
            candidate_ = candidate;
            candidate_count_ = 0;
        }
        if (++candidate_count_ < kStableSamples) {
            return false;
        }
        candidate_count_ = 0;
        return Set(candidate);
    }

    int target() const { return target_; }

    // The display can only turn in quarter steps; the rest goes to the robot
    Result Split() const {
        if (target_ % 90 == 0) {
            return {target_, 0};
        }
        // Prefer the quarter the display already shows, so the text does not jump
        int base = target_ - 45;
        if (Wrap360(target_ + 45) == display_) {
            base = target_ + 45;
        }
        display_ = Wrap360(base);
        return {display_, Diff(target_, display_)};
    }

private:
    static int Nearest(int tilt, int step) {
        return Wrap360(static_cast<int>(std::lround(tilt / static_cast<double>(step))) * step);
    }

    bool Set(int target) {
        candidate_count_ = 0;
        if (target == target_) {
            return false;
        }
        target_ = target;
        if (target_ % 90 == 0) {
            display_ = target_;
        }
        return true;
    }

    int target_ = 0;
    mutable int display_ = 0;
    int candidate_ = -1;
    int candidate_count_ = 0;
};

// Angle of gravity in the display plane. x and y in mg; negative result when lying flat.
inline int TiltFromAccel(int x, int y, int offset, int direction) {
    if (std::hypot(x, y) < 550) {
        return -1;
    }
    const int raw = static_cast<int>(std::lround(std::atan2(x, y) * 180.0 / M_PI));
    return Wrap360(direction * (raw - offset));
}

inline int RawFromAccel(int x, int y) {
    return Wrap360(static_cast<int>(std::lround(std::atan2(x, y) * 180.0 / M_PI)));
}

}  // namespace BooOrientation

#endif  // BOO_ORIENTATION_H
