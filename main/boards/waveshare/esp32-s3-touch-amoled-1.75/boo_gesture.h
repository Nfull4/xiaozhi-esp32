#ifndef BOO_GESTURE_H
#define BOO_GESTURE_H

#include <lvgl.h>

#include <algorithm>
#include <cmath>

// Body language that works with every robot picture: the figure staggers, jumps or shivers and
// stars circle around its head. Needs LVGL only. Call everything with the display lock held.
class BooGesture {
public:
    enum Kind { kStagger, kJump, kShiver };

    void Create(lv_obj_t* screen, lv_obj_t* box, lv_obj_t* image) {
        box_ = box;
        image_ = image;
        // Five-pointed star, drawn as a closed line
        static lv_point_precise_t points[11];
        for (int i = 0; i < 11; i++) {
            const double r = i % 2 == 0 ? 11 : 4.8;
            const double angle = -M_PI / 2 + i * M_PI / 5;
            points[i].x = static_cast<lv_value_precise_t>(std::lround(13 + r * std::cos(angle)));
            points[i].y = static_cast<lv_value_precise_t>(std::lround(13 + r * std::sin(angle)));
        }
        for (auto& star : stars_) {
            star = lv_line_create(screen);
            lv_line_set_points(star, points, 11);
            lv_obj_set_size(star, 28, 28);
            lv_obj_set_style_line_width(star, 4, 0);
            lv_obj_set_style_line_rounded(star, true, 0);
            lv_obj_set_style_line_color(star, lv_color_hex(0xFFD23F), 0);
            lv_obj_align(star, LV_ALIGN_CENTER, 0, 0);
            lv_obj_add_flag(star, LV_OBJ_FLAG_HIDDEN);
        }
    }

    // Rotation of the robot at rest, in tenths of a degree
    void SetBaseRotation(int rotation) {
        base_rotation_ = rotation;
        if (image_ != nullptr) {
            lv_image_set_rotation(image_, base_rotation_);
        }
    }

    void Play(Kind kind) {
        if (box_ == nullptr || image_ == nullptr) {
            return;
        }
        lv_anim_delete(this, OnStep);
        kind_ = kind;
        for (auto star : stars_) {
            lv_obj_remove_flag(star, LV_OBJ_FLAG_HIDDEN);
        }
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, this);
        lv_anim_set_exec_cb(&a, OnStep);
        lv_anim_set_values(&a, 0, kDurationMs);
        lv_anim_set_duration(&a, kDurationMs);
        lv_anim_start(&a);
    }

    // Ends a running movement at once, the figure stands still afterwards
    void Stop() {
        if (lv_anim_get(this, OnStep) != nullptr) {
            lv_anim_delete(this, OnStep);
            Step(kDurationMs);
        }
    }

    static constexpr int kDurationMs = 5000;

private:
    static constexpr int kMoveMs = 2600;  // The stars stay longer than the movement

    static void OnStep(void* self, int32_t ms) { static_cast<BooGesture*>(self)->Step(ms); }

    void Step(int ms) {
        const bool done = ms >= kDurationMs;
        const double t = ms / 1000.0;
        const double fade = std::max(0.0, 1.0 - static_cast<double>(ms) / kMoveMs);
        double turn = 0;  // degrees
        double x = 0;
        double y = 0;
        switch (kind_) {
            case kStagger:
                turn = 16 * fade * std::sin(2 * M_PI * 1.6 * t);
                x = 26 * fade * std::sin(2 * M_PI * 0.8 * t);
                break;
            case kJump:
                y = -34 * fade * std::fabs(std::sin(2 * M_PI * 1.2 * t));
                turn = 6 * fade * std::sin(2 * M_PI * 2.4 * t);
                break;
            case kShiver:
                x = 9 * fade * std::sin(2 * M_PI * 7 * t);
                break;
        }
        lv_image_set_rotation(image_, base_rotation_ + static_cast<int>(std::lround(turn * 10)));
        lv_obj_set_style_translate_x(box_, static_cast<int>(std::lround(x)), 0);
        lv_obj_set_style_translate_y(box_, kBoxY + static_cast<int>(std::lround(y)), 0);
        for (int i = 0; i < kStars; i++) {
            if (done) {
                lv_obj_add_flag(stars_[i], LV_OBJ_FLAG_HIDDEN);
                continue;
            }
            const double angle = 2 * M_PI * (t * 0.7 + static_cast<double>(i) / kStars);
            const double depth = std::sin(angle);  // 1 in front of the head, -1 behind it
            lv_obj_align(stars_[i], LV_ALIGN_CENTER,
                         static_cast<int>(std::lround(x + 112 * std::cos(angle))),
                         static_cast<int>(std::lround(y - 120 + 16 * depth)));
            const int opa = static_cast<int>(170 + 85 * depth);
            lv_obj_set_style_line_opa(
                stars_[i], ms > kDurationMs - 500 ? opa * (kDurationMs - ms) / 500 : opa, 0);
        }
    }

public:
    static constexpr int kBoxY = 24;  // The robot stands below the status line

private:
    static constexpr int kStars = 5;
    lv_obj_t* box_ = nullptr;
    lv_obj_t* image_ = nullptr;
    lv_obj_t* stars_[kStars] = {};
    int base_rotation_ = 0;
    Kind kind_ = kStagger;
};

#endif  // BOO_GESTURE_H
