#ifndef BOO_FIGURES_H
#define BOO_FIGURES_H

#include <lvgl.h>

#include <cstdio>
#include <functional>
#include <string>

#include "boo_pet.h"
#include "boo_pet_gear.h"
#include "boo_pet_icons.h"

namespace BooFigures {
extern const BooPetGear::Drawing kPortraits[BooPet::kFigures];
}

// Chooses another figure on the device, opened by a long press. Lies over everything else, runs on
// both screens. Needs LVGL only. Call everything with the display lock held.
class BooFigurePicker {
public:
    struct Info {
        int level = 1;
        bool here = false;  // Its pictures are on the device, no network needed
    };
    using Ask = std::function<Info(int figure)>;

    // chosen: with the lock held as well
    void Create(lv_obj_t* screen, std::function<void(int)> chosen) {
        screen_ = screen;
        chosen_ = std::move(chosen);
    }
    bool visible() const { return root_ != nullptr; }

    void Open(int current, bool online, Ask ask) {
        Close();
        current_ = current;
        online_ = online;
        ask_ = std::move(ask);
        root_ = lv_obj_create(screen_);
        lv_obj_remove_style_all(root_);
        lv_obj_set_size(root_, 466, 466);
        lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_bg_color(root_, lv_color_hex(0x101820), 0);
        lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
        Text(root_, "Figur wechseln", 58, 0x9FB4C6);
        picture_ = lv_image_create(root_);
        name_ = Text(root_, "", 282, 0xFFFFFF);
        info_ = Text(root_, "", 312, 0x9FB4C6);
        for (int i = 0; i < 2; i++) {
            lv_obj_t* arrow = lv_image_create(root_);
            lv_image_set_src(arrow, &BooPetIcons::kIcons[BooPetIcons::kZurueck]);
            lv_image_set_rotation(arrow, i * 1800);
            lv_obj_set_pos(arrow, i == 0 ? 34 : 368, 153);
        }
        Pill(150, "Abbrechen", 0x26323E);
        change_ = Pill(316, "Wechseln", 0x2A6A3E);
        timer_ = lv_timer_create([](lv_timer_t* t) { static_cast<BooFigurePicker*>(lv_timer_get_user_data(t))->Close(); }, 20000, this);
        Show(current < 0 ? 0 : current);
    }

    void Close() {
        if (root_ == nullptr) {
            return;
        }
        lv_timer_delete(timer_);
        timer_ = nullptr;
        lv_obj_delete(root_);
        root_ = nullptr;
        portrait_.Free();
    }

    void OnSwipe(bool left) { Show(shown_ + (left ? 1 : -1)); }

    void OnTap(int x, int y) {
        if (root_ == nullptr) {
            return;
        }
        if (y > 340) {
            if (x < 233) {
                Close();
                return;
            }
            if (shown_ == current_) {
                Close();
            } else if (ask_(shown_).here || online_) {
                const int figure = shown_;
                Close();
                chosen_(figure);
            } else {
                lv_label_set_text(info_, "Dafür brauche ich WLAN!");
                lv_obj_set_style_text_color(info_, lv_color_hex(0xFFB060), 0);
            }
            return;
        }
        Show(shown_ + (x < 233 ? -1 : 1));
    }

private:
    lv_obj_t* Text(lv_obj_t* parent, const char* text, int y, uint32_t color) {
        lv_obj_t* label = lv_label_create(parent);
        lv_obj_set_width(label, 340);
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
        lv_label_set_text(label, text);
        lv_obj_align(label, LV_ALIGN_TOP_MID, 0, y);
        return label;
    }
    lv_obj_t* Pill(int x, const char* text, uint32_t color) {
        lv_obj_t* pill = lv_obj_create(root_);
        lv_obj_remove_style_all(pill);
        lv_obj_set_size(pill, 146, 54);
        lv_obj_set_pos(pill, x - 73, 354);
        lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(pill, lv_color_hex(color), 0);
        lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
        lv_obj_t* label = lv_label_create(pill);
        lv_obj_set_style_text_color(label, lv_color_white(), 0);
        lv_label_set_text(label, text);
        lv_obj_center(label);
        return pill;
    }
    void Show(int figure) {
        if (root_ == nullptr) {
            return;
        }
        lv_timer_reset(timer_);
        shown_ = (figure + BooPet::kFigures) % BooPet::kFigures;
        lv_image_set_src(picture_, &BooPetIcons::kIcons[BooPetIcons::kStern]);  // Lets go of the old one
        if (portrait_.Render(BooFigures::kPortraits[shown_], 168, 168, 0)) {
            lv_image_set_src(picture_, portrait_.dsc());
        }
        lv_obj_align(picture_, LV_ALIGN_TOP_MID, 0, 100);
        lv_label_set_text(name_, BooPet::kFigureNames[shown_]);
        const Info info = ask_(shown_);
        const bool current = shown_ == current_;
        lv_label_set_text_fmt(info_, "Stufe %d, %s", info.level,
                              current ? "gerade da" : info.here ? "sofort bereit" : online_ ? "lädt etwa 1 Minute" : "braucht WLAN");
        lv_obj_set_style_text_color(info_, lv_color_hex(0x9FB4C6), 0);
        lv_obj_set_style_opa(change_, current || (!info.here && !online_) ? 90 : 255, 0);
    }

    lv_obj_t *screen_ = nullptr, *root_ = nullptr, *picture_ = nullptr, *name_ = nullptr, *info_ = nullptr, *change_ = nullptr;
    lv_timer_t* timer_ = nullptr;
    std::function<void(int)> chosen_;
    Ask ask_;
    BooPetGear::Picture portrait_;
    int current_ = -1, shown_ = 0;
    bool online_ = false;
};

#endif  // BOO_FIGURES_H
