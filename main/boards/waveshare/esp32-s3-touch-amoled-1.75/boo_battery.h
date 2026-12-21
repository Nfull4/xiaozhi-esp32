#ifndef BOO_BATTERY_H
#define BOO_BATTERY_H

#include <lvgl.h>

#include <algorithm>

// Battery symbol with the charge written inside. Needs LVGL only.
class BooBattery {
public:
    static constexpr int kWidth = 66;
    static constexpr int kHeight = 30;

    lv_obj_t* Create(lv_obj_t* parent) {
        root_ = Plain(parent, kWidth + 6, kHeight);
        lv_obj_t* tip = Plain(root_, 4, 12);
        lv_obj_set_style_bg_opa(tip, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(tip, lv_color_hex(kOutline), 0);
        lv_obj_set_style_radius(tip, 2, 0);
        lv_obj_align(tip, LV_ALIGN_RIGHT_MID, 0, 0);
        lv_obj_t* body = Plain(root_, kWidth, kHeight);
        lv_obj_set_style_bg_opa(body, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(body, lv_color_hex(0x16202B), 0);
        lv_obj_set_style_border_width(body, 2, 0);
        lv_obj_set_style_border_color(body, lv_color_hex(kOutline), 0);
        lv_obj_set_style_radius(body, 9, 0);
        lv_obj_align(body, LV_ALIGN_LEFT_MID, 0, 0);
        fill_ = Plain(body, 0, kHeight - 8);
        lv_obj_set_style_bg_opa(fill_, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(fill_, 5, 0);
        lv_obj_align(fill_, LV_ALIGN_LEFT_MID, 2, 0);
        label_ = lv_label_create(body);
        lv_label_set_text(label_, "");
        lv_obj_set_style_text_color(label_, lv_color_white(), 0);
        lv_obj_center(label_);
        lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);  // Until the first value
        return root_;
    }

    void Set(int level, bool charging) {
        if (root_ == nullptr) {
            return;
        }
        level = std::clamp(level, 0, 100);
        // Dark enough for white digits on top
        const uint32_t color = charging      ? 0x1F63B5
                               : level <= 15 ? 0xB3261E
                               : level <= 35 ? 0x9A5400
                                             : 0x1F7A3A;
        lv_obj_set_width(fill_, std::max(6, (kWidth - 8) * level / 100));
        lv_obj_set_style_bg_color(fill_, lv_color_hex(color), 0);
        lv_label_set_text_fmt(label_, "%d%%", level);
        lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
    }

private:
    static constexpr uint32_t kOutline = 0xAEBBC8;

    static lv_obj_t* Plain(lv_obj_t* parent, int width, int height) {
        lv_obj_t* obj = lv_obj_create(parent);
        lv_obj_remove_style_all(obj);
        lv_obj_set_size(obj, width, height);
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
        return obj;
    }

    lv_obj_t* root_ = nullptr;
    lv_obj_t* fill_ = nullptr;
    lv_obj_t* label_ = nullptr;
};

#endif  // BOO_BATTERY_H
