#ifndef BOO_PET_VIEW_H
#define BOO_PET_VIEW_H

#include <lvgl.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>

#include "boo_pet.h"
#include "boo_pet_gear.h"
#include "boo_pet_icons.h"
#include "boo_pet_sky.h"

// The pet mode's screen: the normal figure with its needs on the round edge, seven buttons along
// the bottom, thought bubble, moods and little scenes. Needs LVGL only, runs in the host preview
// as well. Call everything with the display lock held.
class BooPetView {
public:
    enum class Sound { kTap, kHappy, kEat, kSad, kLevel, kGrowl, kSnort, kGrumble, kShout };
    struct Callbacks {
        std::function<void(Sound)> sound;
        std::function<void()> changed;             // The state should be saved soon
        std::function<void(const char*)> face;     // For figures with several faces
        std::function<void()> bars;                // The bars were shown or hidden
        std::function<void(bool)> sky;             // Something is behind the figure now, or black again
    };

    BooPetView(BooPet& pet, Callbacks callbacks) : pet_(pet), cb_(std::move(callbacks)) {}
    ~BooPetView() { std::free(sky_pixels_); }
    BooPetView(const BooPetView&) = delete;
    BooPetView& operator=(const BooPetView&) = delete;

    // box holds the figure, image is the picture inside
    void Create(lv_obj_t* screen, lv_obj_t* box, lv_obj_t* image) {
        screen_ = screen;
        box_ = box;
        image_ = image;
        // Reminder on the normal screen: a small thought bubble when something is needed
        badge_ = Circle(screen, 58, 0x16202B);
        lv_obj_set_style_border_width(badge_, 2, 0);
        lv_obj_set_style_border_color(badge_, lv_color_hex(0xE8B45A), 0);
        lv_obj_align(badge_, LV_ALIGN_CENTER, 150, -112);
        badge_icon_ = Icon(badge_, BooPetIcons::kHerz, 150);
        lv_obj_center(badge_icon_);
        Hide(badge_, true);
    }

    bool active() const { return active_; }                 // The pet mode is on
    bool visible() const { return active_ && !suspended_; }  // and nothing covers it

    void SetActive(bool on) {
        if (screen_ == nullptr || active_ == on) {
            return;
        }
        active_ = on;
        suspended_ = false;
        on ? Enter() : Leave();
    }

    // A conversation, a reminder or an update needs the screen
    void Suspend(bool on) {
        if (!active_ || suspended_ == on) {
            return;
        }
        suspended_ = on;
        on ? Leave() : Enter();
    }

    // Dimmed: nobody looks, so keep still and save power
    void SetDimmed(bool on) {
        dimmed_ = on;
        if (on && visible()) {
            ClearParticles();
        }
    }

    void SetBaseRotation(int tenths) {
        if (base_rotation_ != tenths) {
            base_rotation_ = tenths;
            if (visible()) MeasureOverhang();
        }
    }

    void ShowBadge(bool allowed) {
        const bool show = allowed && !active_ && badge_ != nullptr && pet_.Needs();
        if (badge_ != nullptr) {
            if (show) {
                SetIcon(badge_icon_, MoodIcon(Mood()));
            }
            Hide(badge_, !show);
        }
    }

    // A tap at this place of the round screen
    void OnTap(int x, int y) {
        if (!visible()) {
            return;
        }
        idle_ms_ = 0;
        wait_ms_ = 0;
        if (scene_ == Scene::kStars) {
            CatchStar(x, y);
            return;
        }
        if (scene_ == Scene::kTraining) {
            Rep();
            return;
        }
        if (scene_ == Scene::kBall) {
            HitBall(x, y);
            return;
        }
        if (scene_ == Scene::kMemory) {
            TapPad(x, y);
            return;
        }
        if (scene_ != Scene::kNone) {
            return;  // Let the little scene play
        }
        const uint32_t now = lv_tick_get();
        const bool twice = tapped_ && now - tap_ms_ < 550 && std::hypot(x - tap_x_, y - tap_y_) < 90;
        tapped_ = false;
        const int button = ButtonAt(x, y);
        if (button >= 0) {
            Press(button);
            return;
        }
        if (menu_ != Menu::kMain) {
            OpenMenu(Menu::kMain);
            return;
        }
        if (twice) {
            SetBars(!bars_);
            Toast(bars_ ? "Leiste ist wieder da." : "Leiste aus. Zweimal tippen holt sie zurück.", 2400);
            Play(Sound::kTap);
            if (cb_.bars) cb_.bars();
            return;
        }
        tapped_ = true;
        tap_ms_ = now;
        tap_x_ = x;
        tap_y_ = y;
        if ((pet_.state().piles > 0 || pet_.state().puddle) && y > 300 && y < 372 && ((x > 60 && x < 200) || (pet_.state().puddle && x > 250 && x < 390))) {
            Do(pet_.Wash());
            return;
        }
        if (std::abs(x - 233) < 130 && y > 40 && y < 380) {
            touch_x_ = x;
            touch_y_ = y;
            Do(pet_.Stroke());
        }
    }

    // The needs and the level around the edge, a double tap hides them
    bool bars() const { return bars_; }
    void SetBars(bool on) {
        bars_ = on;
        if (root_ != nullptr) {
            ShowBars(!playing());
        }
    }

    // The sky of this time of day, otherwise black
    bool sky() const { return sky_on_; }
    void SetSky(bool on) {
        if (sky_on_ != on) {
            sky_on_ = on;
            if (visible()) {
                UpdateSky(true);
                BuildScenery();
            }
        }
    }

    // Shaking counts as an exercise, otherwise it makes the figure dizzy
    bool OnShake() {
        if (!visible()) {
            return false;
        }
        idle_ms_ = 0;
        // This one does not train when it is shaken, it gets cross. Only a training that was started
        // on purpose counts the shakes.
        if (pet_.figure() == BooPet::kAngry && scene_ != Scene::kTraining) {
            if (scene_ != Scene::kNone && rage_ms_ <= 0) {
                return true;  // Let the little scene play
            }
            const uint32_t now = lv_tick_get();
            shakes_ = now - shake_ms_ > 12000 ? 1 : shakes_ + 1;
            shake_ms_ = now;
            if (rage_ms_ > 0 || shakes_ >= 3) {
                Rage();
                return true;
            }
            Toast(shakes_ == 1 ? "Hey! Nicht schütteln!" : "Ich warne dich!", 2400);
            shake_head_ms_ = 900;
            Play(shakes_ == 1 ? Sound::kGrumble : Sound::kGrowl);
            return true;
        }
        if (pet_.figure() == BooPet::kShy && scene_ == Scene::kNone && !pet_.state().sleeping) {
            static constexpr const char* kWords[] = {"Huch! Hast du mich erschreckt!", "Hilfe, alles wackelt!", "Ist es vorbei?"};
            Toast(kWords[Rnd(0, 2)], 2400);
            scare_ms_ = 2600;
            shake_head_ms_ = 1300;
            for (int i = 0; i < 3; i++) Emit(BooPetIcons::kTraene, 180 + 53 * i, 95, Rnd(-40, 40), -50, 70, 800, i * 80, 220);
            Play(Sound::kSad);
            Refresh();
            return true;
        }
        if (scene_ == Scene::kTraining) {
            rep_ms_ = 0;
            score_ += 2;  // Shaking is hard work, it counts as three
            Rep();
        } else if (scene_ == Scene::kNone) {
            StartTraining();
        }
        return true;
    }

    // What it looks like: anger about the shaking comes first
    BooPet::Mood Mood() const { return rage_ms_ > 0 ? BooPet::Mood::kAngry : pet_.mood(); }

    // Shows what a care action does, whoever asked for it (screen, phone app or voice)
    // icon: what is eaten or drunk
    void Do(const BooPet::Result& r, int icon = BooPetIcons::kApfel) {
        if (cb_.changed) {
            cb_.changed();
        }
        if (!visible()) {
            return;
        }
        idle_ms_ = 0;
        OpenMenu(Menu::kMain);
        const char* text = r.text.c_str();
        if (r.act != BooPet::Act::kNone && r.act != BooPet::Act::kEat && r.act != BooPet::Act::kDrink &&
            r.act != BooPet::Act::kToilet && r.act != BooPet::Act::kWash &&
            r.act != BooPet::Act::kMedicine) {
            Toast(text, 2600);
        }
        after_text_ = r.text;
        wait_ms_ = 0;
        if (r.ok() && r.act != BooPet::Act::kStroke && r.act != BooPet::Act::kDiscover) ignored_ = 0;
        if (r.found >= 0) {
            find_ = r.found;
            find_text_ = r.found_text;
        }
        level_up_ = level_up_ || r.level_up;
        switch (r.act) {
            case BooPet::Act::kRefuse:
                shake_head_ms_ = 700;
                Play(Sound::kSad);
                break;
            case BooPet::Act::kEat:
                Start(Scene::kEating, 2700);
                SetIcon(prop_, icon);
                Play(Sound::kEat);
                break;
            case BooPet::Act::kDrink:
                Start(Scene::kDrinking, 2700);
                SetIcon(prop_, icon);
                Play(Sound::kEat);
                break;
            case BooPet::Act::kToilet:
                Start(Scene::kToilet, 4200);
                SetIcon(prop_, BooPetIcons::kKlo);
                break;
            case BooPet::Act::kWash:
                Start(Scene::kWashing, 3400);
                SetIcon(prop_, BooPetIcons::kDusche);
                break;
            case BooPet::Act::kMedicine:
                Start(Scene::kMedicine, 1900);
                SetIcon(prop_, BooPetIcons::kPille);
                break;
            case BooPet::Act::kStroke:
                if (Pouting()) {  // Forgives, but not at once
                    ignored_ = ignored_ > 3 ? 3 : 0;
                    Toast(ignored_ > 0 ? "Hm. Ein bisschen mehr musst du schon tun." : "Na gut, ich verzeihe dir!", 2600);
                    if (ignored_ > 0) {
                        Play(Sound::kSad);
                        break;
                    }
                }
                ignored_ = 0;
                if (rage_ms_ > 0) {
                    rage_ms_ -= 7000;
                    Toast(rage_ms_ > 0 ? "Grrr!" : "Na gut. Wieder Freunde.", 2200);
                    shake_head_ms_ = rage_ms_ > 0 ? 400 : 0;
                    Play(rage_ms_ > 0 ? Sound::kSnort : Sound::kHappy);
                    growl_ms_ = 3500;
                    break;
                }
                hop_ms_ = 500;
                for (int i = 0; i < 4; i++) {
                    Emit(BooPetIcons::kHerz, touch_x_ + Rnd(-24, 24), touch_y_ + Rnd(-10, 10),
                         Rnd(-20, 20), -Rnd(55, 95), 90 + Rnd(0, 50), 1300, i * 90);
                }
                Play(Sound::kHappy);
                break;
            case BooPet::Act::kDiscover:
                hop_ms_ = 500;
                break;
            case BooPet::Act::kWakeUp:
                Burst(BooPetIcons::kSonne, 3);
                Play(Sound::kHappy);
                break;
            case BooPet::Act::kPlay:
            case BooPet::Act::kTrain:
                hop_ms_ = 1800;
                Burst(BooPetIcons::kStern, 6);
                Play(Sound::kHappy);
                break;
            default:
                break;
        }
        touch_x_ = 233;
        touch_y_ = 170;
        Refresh();
        Surprise();
    }

    // Short text in the pet's own words or a notification that would be hidden otherwise
    void Say(const char* text, int ms) {
        if (visible()) {
            Toast(text, ms);
        }
    }

    // Something was put on or taken off
    void GearChanged() {
        if (visible()) {
            BuildGear();
        }
    }

    void SceneryChanged() {
        if (visible()) {
            UpdateSky(true);
            BuildScenery();
        }
    }

    // Regularly from the LVGL task
    void Tick(uint32_t ms) {
        if (!visible()) {
            return;
        }
        if (dimmed_ && scene_ == Scene::kNone) {
            refresh_ms_ += ms;
            if (refresh_ms_ > 10000) {
                refresh_ms_ = 0;
                Refresh();
                UpdateSky(false);
            }
            return;
        }
        t_ += ms;
        StepRage(static_cast<int>(ms));
        StepAttention(static_cast<int>(ms));
        scare_ms_ = std::max(0, scare_ms_ - static_cast<int>(ms));
        idle_ms_ += ms;
        refresh_ms_ += ms;
        if (refresh_ms_ >= 1000) {
            refresh_ms_ = 0;
            Refresh();
            UpdateSky(false);
            if (scene_ == Scene::kNone && menu_ == Menu::kMain && idle_ms_ > 4000 && toast_ms_ <= 0 &&
                pet_.MayDiscover()) {
                Do(pet_.Discover());
            }
        }
        if (menu_ != Menu::kMain && idle_ms_ > 8000) {
            OpenMenu(Menu::kMain);
        }
        if (toast_ms_ > 0 && (toast_ms_ -= ms) <= 0) {
            Hide(toast_, true);
        }
        StepScene(ms);
        StepBody(ms);
        StepMood(ms);
        StepParticles(ms);
        StepScenery();
    }

    int scene_id() const { return static_cast<int>(scene_); }
    bool playing() const { return Timed() || scene_ == Scene::kBall || scene_ == Scene::kMemory; }
    bool training() const { return visible() && scene_ == Scene::kTraining; }
    bool busy() const { return scene_ != Scene::kNone; }
    void StartStars() {
        if (!visible() || busy()) return;
        const auto r = pet_.MayPlay();
        if (!r.ok()) {
            Do(r);
            return;
        }
        Start(Scene::kStars, 20000);
        score_ = 0;
        target_ms_ = 0;
        SetIcon(prop_, BooPetIcons::kStern);
        Toast("Fang die Sterne!", 1500);
    }
    void StartTraining() {
        if (!visible() || scene_ != Scene::kNone) return;
        const auto r = pet_.MayPlay();
        if (!r.ok()) {
            Do(r);
            return;
        }
        Start(Scene::kTraining, 12000);
        score_ = 0;
        rep_ms_ = 0;
        SetIcon(prop_, BooPetIcons::kHantel);
        Toast("Tipp oder schüttle mich!", 2200);
    }

    static int IconOf(BooPet::Food food) { return kFoodIcons[static_cast<int>(food) + 1]; }
    static int IconOf(BooPet::Drink drink) { return kDrinkIcons[static_cast<int>(drink) + 1]; }
    void SetSmall(bool small) { small_ = small; }
    // For tests
    int ButtonCount() const { return button_count_; }
    bool InMain() const { return menu_ == Menu::kMain; }
    int BallX() const { return static_cast<int>(ball_x_); }
    int BallY() const { return static_cast<int>(ball_y_); }

    // Keep the ball in the air
    void StartBall() {
        if (!MayStart()) return;
        Start(Scene::kBall, 1 << 30);
        score_ = 0;
        SetIcon(prop_, BooPetIcons::kBall);
        lv_image_set_scale(prop_, 400);
        ball_x_ = 233, ball_y_ = 90, ball_vx_ = Rnd(-30, 30), ball_vy_ = -60;
        Toast("Tipp den Ball hoch!", 1800);
    }
    // Four pictures light up in a row, tap them in the same order
    void StartMemory() {
        if (!MayStart()) return;
        Start(Scene::kMemory, 1 << 30);
        score_ = 0;
        order_length_ = 0;
        NextRound();
        for (auto* pad : pad_) Hide(pad, false);
        Toast("Merk dir die Reihenfolge!", 1800);
    }

private:
    enum class Scene {
        kNone, kEating, kToilet, kWashing, kMedicine, kStars, kTraining, kRps, kFind, kDrinking, kBall, kMemory
    };
    enum class Menu { kMain, kMeal, kFood, kDrink, kToilet, kGames, kRps, kBag };
    bool Timed() const { return scene_ == Scene::kStars || scene_ == Scene::kTraining; }
    bool MayStart() {
        if (!visible() || busy()) return false;
        const auto r = pet_.MayPlay();
        if (!r.ok()) Do(r);
        return r.ok();
    }

    static constexpr int kFoodIcons[] = {BooPetIcons::kZurueck, BooPetIcons::kApfel, BooPetIcons::kNudeln, BooPetIcons::kKuchen,
                                         BooPetIcons::kKarotte, BooPetIcons::kPizza, BooPetIcons::kBurger};
    static constexpr int kDrinkIcons[] = {BooPetIcons::kZurueck, BooPetIcons::kWasser, BooPetIcons::kSaft, BooPetIcons::kKakao,
                                          BooPetIcons::kKaffee, BooPetIcons::kEnergy, BooPetIcons::kBier};
    static constexpr uint32_t kYellow = 0xD9A400, kBrown = 0x8A5430;
    static constexpr int kToiletMeter = 2, kPad = 116, kOrder = 16;
    static constexpr int kButtons = 7;
    static constexpr int kMeters = 6;
    static constexpr int kCountDots = 30;
    static constexpr int kParticles = 14;
    static constexpr int kDecor = 7;
    static constexpr int kFigureY = -20;  // The figure stands higher than on the normal screen
    static constexpr double kPi = 3.14159265358979;

    struct Particle {
        lv_obj_t* obj = nullptr;
        float x = 0, y = 0, vx = 0, vy = 0;
        int life = 0, left = 0, delay = 0;
        bool letter = false;
    };

    // ------------------------------------------------------------------ small helpers
    static void Hide(lv_obj_t* o, bool hide) {
        if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) != hide) {
            hide ? lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN) : lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
        }
    }
    static lv_obj_t* Circle(lv_obj_t* parent, int size, uint32_t color) {
        lv_obj_t* o = lv_obj_create(parent);
        lv_obj_remove_style_all(o);
        lv_obj_set_size(o, size, size);
        lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
        lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
        return o;
    }
    static lv_obj_t* Icon(lv_obj_t* parent, int icon, int scale) {
        lv_obj_t* o = lv_image_create(parent);
        lv_image_set_src(o, &BooPetIcons::kIcons[icon]);
        lv_image_set_scale(o, scale);
        return o;
    }
    static void SetIcon(lv_obj_t* o, int icon) {
        if (lv_image_get_src(o) != &BooPetIcons::kIcons[icon]) {
            lv_image_set_src(o, &BooPetIcons::kIcons[icon]);
        }
    }
    // Icons are 64 wide, positions mean their middle
    static void Place(lv_obj_t* o, double x, double y) {
        lv_obj_set_pos(o, static_cast<int>(std::lround(x)) - 32, static_cast<int>(std::lround(y)) - 32);
    }
    int Rnd(int from, int to) {
        seed_ = seed_ * 1103515245u + 12345u;
        return from + static_cast<int>((seed_ >> 16) % static_cast<uint32_t>(to - from + 1));
    }
    void Play(Sound s) {
        if (cb_.sound && pet_.state().sound) {
            cb_.sound(s);
        }
    }

    // ------------------------------------------------------------------ building and leaving
    void Build() {
        back_ = lv_obj_create(screen_);
        lv_obj_remove_style_all(back_);
        lv_obj_set_size(back_, 466, 466);
        lv_obj_remove_flag(back_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_move_to_index(back_, lv_obj_get_index(box_));  // Behind the figure
        sky_ = lv_image_create(back_);
        Hide(sky_, true);
        for (auto& d : decor_) {
            d = Icon(back_, BooPetIcons::kStern, 100);
            Hide(d, true);
        }

        root_ = lv_obj_create(screen_);
        lv_obj_remove_style_all(root_);
        lv_obj_set_size(root_, 466, 466);
        lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);

        static constexpr struct { uint32_t color; int icon; } kMeter[kMeters] = {
            {0xFF9838, BooPetIcons::kEssen}, {0x4FB4DC, BooPetIcons::kSeife},
            {0xFFE24A, BooPetIcons::kKlo},   {0xFFD23F, BooPetIcons::kMond},
            {0x7DDC63, BooPetIcons::kBall},  {0xFF4F7B, BooPetIcons::kHerz}};
        for (int i = 0; i < kMeters; i++) {
            // Left side from the bottom up, then the right side from the top down
            const int from = i < 3 ? 167 + 27 * i : (295 + 27 * (i - 3)) % 360;
            // A window around the piece of the ring. Without it LVGL works through the whole circle
            // whenever the figure in the middle moves, and that takes most of the time.
            double left = 466, top = 466, right = 0, bottom = 0;
            for (int g = from; g <= from + 24; g += 4) {
                const double px = 233 + 225 * std::cos(g * kPi / 180), py = 233 + 225 * std::sin(g * kPi / 180);
                left = std::min(left, px), right = std::max(right, px);
                top = std::min(top, py), bottom = std::max(bottom, py);
            }
            const int wx = static_cast<int>(left) - 10, wy = static_cast<int>(top) - 10;
            lv_obj_t* window = lv_obj_create(root_);
            lv_obj_remove_style_all(window);
            lv_obj_remove_flag(window, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_set_pos(window, wx, wy);
            lv_obj_set_size(window, static_cast<int>(right) + 11 - wx, static_cast<int>(bottom) + 11 - wy);
            lv_obj_t* a = lv_arc_create(window);
            lv_obj_remove_style_all(a);
            lv_obj_set_size(a, 458, 458);
            lv_obj_set_pos(a, 4 - wx, 4 - wy);
            lv_arc_set_bg_angles(a, from, (from + 24) % 360);
            lv_arc_set_range(a, 0, 100);
            // Both sides fill upwards
            lv_arc_set_mode(a, i < 3 ? LV_ARC_MODE_NORMAL : LV_ARC_MODE_REVERSE);
            for (int part : {static_cast<int>(LV_PART_MAIN), static_cast<int>(LV_PART_INDICATOR)}) {
                lv_obj_set_style_arc_width(a, 9, part);
                lv_obj_set_style_arc_rounded(a, true, part);
                lv_obj_set_style_arc_opa(a, LV_OPA_COVER, part);
            }
            lv_obj_set_style_arc_color(a, lv_color_hex(0x232E3A), LV_PART_MAIN);
            lv_obj_set_style_arc_color(a, lv_color_hex(kMeter[i].color), LV_PART_INDICATOR);
            meter_color_[i] = kMeter[i].color;
            meter_[i] = a;
            meter_icon_[i] = Icon(root_, kMeter[i].icon, 96);
            const double mid = (from + 12) * kPi / 180;
            Place(meter_icon_[i], 233 + 203 * std::cos(mid), 233 + 203 * std::sin(mid));
        }

        // The level at the top: a thin line that fills until the next one, and its number
        lv_obj_t* window = lv_obj_create(root_);
        lv_obj_remove_style_all(window);
        lv_obj_remove_flag(window, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_pos(window, 148, 0);
        lv_obj_set_size(window, 170, 34);
        level_ = lv_arc_create(window);
        lv_obj_remove_style_all(level_);
        lv_obj_set_size(level_, 458, 458);
        lv_obj_set_pos(level_, 4 - 148, 4);
        lv_arc_set_bg_angles(level_, 251, 289);
        lv_arc_set_range(level_, 0, 100);
        for (int part : {static_cast<int>(LV_PART_MAIN), static_cast<int>(LV_PART_INDICATOR)}) {
            lv_obj_set_style_arc_width(level_, 7, part);
            lv_obj_set_style_arc_rounded(level_, true, part);
            lv_obj_set_style_arc_opa(level_, LV_OPA_COVER, part);
        }
        lv_obj_set_style_arc_color(level_, lv_color_hex(0x232E3A), LV_PART_MAIN);
        lv_obj_set_style_arc_color(level_, lv_color_hex(0xE8B45A), LV_PART_INDICATOR);
        level_badge_ = Circle(root_, 32, 0x3A2A10);
        lv_obj_set_style_border_width(level_badge_, 2, 0);
        lv_obj_set_style_border_color(level_badge_, lv_color_hex(0xE8B45A), 0);
        lv_obj_set_pos(level_badge_, 137, 29);
        level_number_ = lv_label_create(level_badge_);
        lv_obj_set_style_text_color(level_number_, lv_color_hex(0xFFE2A0), 0);
        lv_label_set_text(level_number_, "1");
        lv_obj_center(level_number_);

        for (int i = 0; i < BooPet::kMaxPiles; i++) {
            pile_[i] = Icon(root_, BooPetIcons::kHaufen, 170 + 20 * (i % 2));
            Place(pile_[i], 104 + 40 * i, 326 + 8 * (i % 2));
            Hide(pile_[i], true);
        }

        puddle_ = Icon(root_, BooPetIcons::kPfuetze, 250);
        Place(puddle_, 318, 334);
        Hide(puddle_, true);

        for (int i = 0; i < 2; i++) {
            bubble_dot_[i] = Circle(root_, 9 + 6 * i, 0xEAF0F5);
        }
        bubble_ = Circle(root_, 72, 0xEAF0F5);
        bubble_icon_ = Icon(bubble_, BooPetIcons::kHerz, 188);
        lv_obj_center(bubble_icon_);

        lv_obj_add_event_cb(box_, [](lv_event_t* e) {
            lv_event_set_ext_draw_size(e, static_cast<BooPetView*>(lv_event_get_user_data(e))->overhang_);
        }, LV_EVENT_REFR_EXT_DRAW_SIZE, this);
        found_ = lv_image_create(root_);
        Hide(found_, true);
        for (int i = 0; i < 4; i++) {
            static constexpr struct { int x, y, icon; uint32_t color; } kPads[] = {
                {233, 84, BooPetIcons::kStern, 0x4A3A10}, {382, 233, BooPetIcons::kHerz, 0x4A1828},
                {233, 382, BooPetIcons::kMond, 0x1E2A5A}, {84, 233, BooPetIcons::kBlume, 0x1E4A24}};
            pad_[i] = Circle(root_, kPad, kPads[i].color);
            lv_obj_set_pos(pad_[i], kPads[i].x - kPad / 2, kPads[i].y - kPad / 2);
            lv_obj_set_style_border_color(pad_[i], lv_color_hex(0xFFFFFF), 0);
            pad_icon_[i] = Icon(pad_[i], kPads[i].icon, 256);
            lv_obj_center(pad_icon_[i]);
            pad_x_[i] = kPads[i].x;
            pad_y_[i] = kPads[i].y;
            Hide(pad_[i], true);
        }
        prop_ = Icon(root_, BooPetIcons::kApfel, 256);
        Hide(prop_, true);
        for (auto& p : particles_) {
            p.obj = Icon(root_, BooPetIcons::kHerz, 100);
            Hide(p.obj, true);
        }

        // The time left in a game, as dots: a closed ring would lie over the whole picture
        count_ = lv_obj_create(root_);
        lv_obj_remove_style_all(count_);
        lv_obj_set_size(count_, 466, 466);
        lv_obj_remove_flag(count_, LV_OBJ_FLAG_SCROLLABLE);
        for (int i = 0; i < kCountDots; i++) {
            count_dot_[i] = Circle(count_, 13, 0xE8B45A);
            const double angle = (i + 0.5) * 2 * kPi / kCountDots - kPi / 2;
            lv_obj_set_pos(count_dot_[i], static_cast<int>(std::lround(226.5 + 223 * std::cos(angle))),
                           static_cast<int>(std::lround(226.5 + 223 * std::sin(angle))));
        }
        Hide(count_, true);

        for (int i = 0; i < kButtons; i++) {
            button_[i] = Circle(root_, 58, 0x1B2632);
            lv_obj_set_style_border_width(button_[i], 2, 0);
            lv_obj_set_style_border_color(button_[i], lv_color_hex(0x3A4858), 0);
            button_icon_[i] = Icon(button_[i], BooPetIcons::kEssen, 150);
            lv_obj_center(button_icon_[i]);
        }

        toast_ = lv_label_create(root_);
        lv_obj_set_style_bg_color(toast_, lv_color_hex(0x16202B), 0);
        lv_obj_set_style_bg_opa(toast_, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(toast_, 2, 0);
        lv_obj_set_style_border_color(toast_, lv_color_hex(0x3DA5F4), 0);
        lv_obj_set_style_radius(toast_, 20, 0);
        lv_obj_set_style_pad_hor(toast_, 16, 0);
        lv_obj_set_style_pad_ver(toast_, 8, 0);
        lv_obj_set_style_text_color(toast_, lv_color_white(), 0);
        lv_obj_set_style_text_align(toast_, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(toast_, LV_LABEL_LONG_WRAP);
        Hide(toast_, true);
    }

    void Enter() {
        if (root_ == nullptr) {
            Build();
        }
        Hide(badge_, true);
        Hide(root_, false);
        Hide(back_, false);
        level_up_ = false;
        t_ = 0;
        ClearParticles();
        find_ = -1;  // It is in the bag already
        shown_tint_ = 0;
        UpdateSky(true);
        BuildGear();
        Finish();
        BuildScenery();
        Refresh();
        Toast(pet_.Text(), 2600);
        StepBody(0);
    }

    void Leave() {
        if (root_ == nullptr) {
            return;
        }
        if (playing()) {
            scene_ = Scene::kNone;  // Broken off, does not count
        }
        ClearParticles();
        Finish();  // Gives the pictures of the menu and of a find back
        ClearGear();
        Hide(root_, true);
        Hide(back_, true);
        Hide(toast_, true);
        toast_ms_ = 0;
        ShowTint(0);
        FreeSky();
        lv_obj_set_style_opa(box_, LV_OPA_COVER, 0);
        lv_obj_set_style_translate_x(box_, 0, 0);
        lv_image_set_rotation(image_, base_rotation_);
    }

    // ------------------------------------------------------------------ needs and buttons
    static int MoodIcon(BooPet::Mood m) {
        switch (m) {
            case BooPet::Mood::kSleeping:
            case BooPet::Mood::kTired: return BooPetIcons::kMond;
            case BooPet::Mood::kSick: return BooPetIcons::kFieber;
            case BooPet::Mood::kOverfed: return BooPetIcons::kBauchweh;
            case BooPet::Mood::kToilet: return BooPetIcons::kKlo;
            case BooPet::Mood::kHungry: return BooPetIcons::kNudeln;
            case BooPet::Mood::kDirty: return BooPetIcons::kSeife;
            case BooPet::Mood::kLonely: return BooPetIcons::kHerzbruch;
            case BooPet::Mood::kBored: return BooPetIcons::kBall;
            case BooPet::Mood::kAngry: return BooPetIcons::kDampf;
            default: return BooPetIcons::kHerz;
        }
    }

    void Refresh() {
        const auto& s = pet_.state();
        const int values[kMeters] = {static_cast<int>(s.food), static_cast<int>(s.clean),
                                     static_cast<int>(pet_.Urge()), static_cast<int>(s.energy),
                                     static_cast<int>(s.fun), static_cast<int>(s.love)};
        for (int i = 0; i < kMeters; i++) {
            const int v = std::clamp(values[i], 3, 100);
            if (lv_arc_get_value(meter_[i]) != v) {
                lv_arc_set_value(meter_[i], v);
            }
            // The toilet one fills up, so there full is bad
            const bool alarm = i == kToiletMeter ? v >= 75 : v < 25;
            lv_obj_set_style_arc_color(meter_[i], lv_color_hex(alarm ? 0xFF4040 : meter_color_[i]),
                                       LV_PART_INDICATOR);
        }
        if (lv_arc_get_value(level_) != pet_.progress()) {
            lv_arc_set_value(level_, pet_.progress());
        }
        if (shown_level_ != pet_.level()) {
            shown_level_ = pet_.level();
            lv_label_set_text_fmt(level_number_, "%d", shown_level_);
        }
        for (int i = 0; i < BooPet::kMaxPiles; i++) {
            Hide(pile_[i], i >= s.piles || playing());
        }
        Hide(puddle_, !s.puddle || playing());
        const auto m = Mood();
        if (cb_.face) {
            cb_.face(scare_ms_ > 0 ? "surprised" : Pouting() ? "sad" : BooPet::MoodFace(m));
        }
        SetIcon(bubble_icon_, MoodIcon(m));
        const bool quiet = scene_ != Scene::kNone;
        const bool bubble = (pet_.Needs() || rage_ms_ > 0) && !quiet;
        Hide(bubble_, !bubble);
        for (auto* d : bubble_dot_) Hide(d, !bubble);
        // Frame the button that helps
        if (menu_ == Menu::kMain) {
            int help = -1;
            switch (m) {
                case BooPet::Mood::kHungry: help = 0; break;
                case BooPet::Mood::kBored: help = 1; break;
                case BooPet::Mood::kToilet: help = 3; break;
                case BooPet::Mood::kDirty: help = 4; break;
                case BooPet::Mood::kTired:
                case BooPet::Mood::kSleeping: help = 5; break;
                case BooPet::Mood::kSick:
                case BooPet::Mood::kOverfed: help = 6; break;
                default: break;
            }
            for (int i = 0; i < kButtons; i++) {
                lv_obj_set_style_border_color(button_[i], lv_color_hex(i == help ? 0xE8B45A : 0x3A4858), 0);
                lv_obj_set_style_border_width(button_[i], i == help ? 4 : 2, 0);
            }
            SetIcon(button_icon_[5], s.sleeping ? BooPetIcons::kSonne : BooPetIcons::kMond);
            Fill(button_[3], pet_.Urge(), s.bladder >= s.toilet ? kYellow : kBrown);
        } else if (menu_ == Menu::kToilet) {
            Fill(button_[1], s.bladder, kYellow);
            Fill(button_[2], s.toilet, kBrown);
        }
    }

    // A button that fills from below like a bladder, 0 to 100
    static void Fill(lv_obj_t* button, float percent, uint32_t color) {
        const int stop = static_cast<int>(255 * (1 - std::clamp(percent, 0.0f, 100.0f) / 100));
        lv_obj_set_style_bg_grad_dir(button, percent < 4 ? LV_GRAD_DIR_NONE : LV_GRAD_DIR_VER, 0);
        lv_obj_set_style_bg_grad_color(button, lv_color_hex(color), 0);
        lv_obj_set_style_bg_main_stop(button, stop, 0);
        lv_obj_set_style_bg_grad_stop(button, stop, 0);
    }

    void OpenMenu(Menu menu) {
        menu_ = menu;
        idle_ms_ = 0;
        static constexpr int kMain[] = {BooPetIcons::kEssen, BooPetIcons::kBall, BooPetIcons::kRucksack,
                                        BooPetIcons::kKlo,   BooPetIcons::kSeife, BooPetIcons::kMond,
                                        BooPetIcons::kPille};
        static constexpr int kMeal[] = {BooPetIcons::kZurueck, BooPetIcons::kEssen, BooPetIcons::kTrinken};
        static constexpr int kToilet[] = {BooPetIcons::kZurueck, BooPetIcons::kTropfen, BooPetIcons::kHaufen};
        static constexpr int kGames[] = {BooPetIcons::kZurueck, BooPetIcons::kStern, BooPetIcons::kSchere, BooPetIcons::kHantel,
                                         BooPetIcons::kBall, BooPetIcons::kMerken};
        static constexpr int kRps[] = {BooPetIcons::kZurueck, BooPetIcons::kStein, BooPetIcons::kSchere,
                                       BooPetIcons::kPapier};
        static constexpr int kBag[] = {BooPetIcons::kZurueck, BooPetIcons::kFragezeichen, BooPetIcons::kFragezeichen,
                                       BooPetIcons::kFragezeichen, BooPetIcons::kFragezeichen, BooPetIcons::kFragezeichen};
        const int* icons = kMain;
        button_count_ = 7;
        switch (menu) {
            case Menu::kMain: break;
            case Menu::kMeal: icons = kMeal, button_count_ = 3; break;
            case Menu::kFood: icons = kFoodIcons; break;
            case Menu::kDrink: icons = kDrinkIcons; break;
            case Menu::kToilet: icons = kToilet, button_count_ = 3; break;
            case Menu::kGames: icons = kGames, button_count_ = 6; break;
            case Menu::kBag: icons = kBag, button_count_ = 6; break;
            case Menu::kRps: icons = kRps, button_count_ = 4; break;
        }
        const bool large = menu != Menu::kMain;
        for (int i = 0; i < kButtons; i++) {
            const bool used = i < button_count_ && scene_ == Scene::kNone;
            Hide(button_[i], !used);
            if (i >= button_count_) {
                SetIcon(button_icon_[i], BooPetIcons::kStern);  // Lets go of a thing's picture
                continue;
            }
            const bool many = button_count_ > 6;  // Large ones need the room of two small ones
            const int size = !large ? 58 : many ? 64 : 70;
            const double angle = (i - (button_count_ - 1) / 2.0) * (!large ? 21 : many ? 23 : 27) * kPi / 180;
            button_x_[i] = static_cast<int>(233 + 174 * std::sin(angle));
            button_y_[i] = static_cast<int>(233 + 174 * std::cos(angle));
            lv_obj_set_size(button_[i], size, size);
            lv_obj_set_pos(button_[i], button_x_[i] - size / 2, button_y_[i] - size / 2);
            SetIcon(button_icon_[i], icons[i]);
            lv_image_set_scale(button_icon_[i], !large ? 150 : many ? 176 : 190);
            Fill(button_[i], 0, kYellow);
            lv_obj_set_style_opa(button_icon_[i], LV_OPA_COVER, 0);
            if (large) {
                lv_obj_set_style_border_color(button_[i], lv_color_hex(0x4FB4DC), 0);
                lv_obj_set_style_border_width(button_[i], 2, 0);
            }
        }
        for (auto& thumb : thumbs_) thumb.Free();
        if (menu == Menu::kMain || menu == Menu::kToilet) {
            Refresh();
        } else if (menu == Menu::kBag) {
            for (int slot = 0; slot < BooPetItems::kSlots; slot++) {
                ShowThumb(slot);
            }
        }
    }

    // What is worn at this place, on its button in the bag
    void ShowThumb(int slot) {
        const int worn = pet_.state().worn[slot];
        const int item = worn >= 0 ? worn : pet_.FirstOwned(slot);
        lv_obj_t* icon = button_icon_[slot + 1];
        SetIcon(icon, BooPetIcons::kFragezeichen);  // Lets go of the old picture
        if (item >= 0 && thumbs_[slot].Render(item, 54, 54, 0)) {
            lv_image_set_src(icon, thumbs_[slot].dsc());
            lv_image_set_scale(icon, 256);
        }
        lv_obj_set_style_opa(icon, worn >= 0 ? 255 : 90, 0);
        lv_obj_set_style_border_color(button_[slot + 1], lv_color_hex(worn >= 0 ? 0xE8B45A : 0x3A4858), 0);
    }

    int ButtonAt(int x, int y) const {
        int best = -1;
        int distance = 40 * 40;
        for (int i = 0; i < button_count_; i++) {
            const int dx = x - button_x_[i];
            const int dy = y - button_y_[i];
            if (dx * dx + dy * dy < distance) {
                distance = dx * dx + dy * dy;
                best = i;
            }
        }
        return best;
    }

    void Press(int i) {
        Play(Sound::kTap);
        if (menu_ == Menu::kMeal) {
            return OpenMenu(i == 0 ? Menu::kMain : i == 1 ? Menu::kFood : Menu::kDrink);
        }
        if (menu_ == Menu::kFood) {
            if (i == 0) return OpenMenu(Menu::kMeal);
            return Do(pet_.Feed(static_cast<BooPet::Food>(i - 1)), kFoodIcons[i]);
        }
        if (menu_ == Menu::kDrink) {
            if (i == 0) return OpenMenu(Menu::kMeal);
            return Do(pet_.DrinkUp(static_cast<BooPet::Drink>(i - 1)), kDrinkIcons[i]);
        }
        if (menu_ == Menu::kToilet) {
            if (i == 0) return OpenMenu(Menu::kMain);
            small_ = i == 1;
            return Do(pet_.Toilet(small_ ? BooPet::kSmall : BooPet::kBig));
        }
        if (menu_ == Menu::kGames) {
            if (i == 0) return OpenMenu(Menu::kMain);
            if (i == 1) {
                OpenMenu(Menu::kMain);
                return StartStars();
            }
            if (i >= 3) {
                OpenMenu(Menu::kMain);
                return i == 3 ? StartTraining() : i == 4 ? StartBall() : StartMemory();
            }
            Toast("Stein, Schere oder Papier?", 6000);
            return OpenMenu(Menu::kRps);
        }
        if (menu_ == Menu::kRps) {
            if (i == 0) return OpenMenu(Menu::kMain);
            return PlayRps(i - 1);
        }
        if (menu_ == Menu::kBag) {
            if (i == 0) return OpenMenu(Menu::kMain);
            const int slot = i - 1;
            if (pet_.FirstOwned(slot) < 0) {
                return Toast("Hier fehlt noch etwas. Pflegen und Spielen bringt Funde!", 3200);
            }
            pet_.NextWorn(slot);
            const int item = pet_.state().worn[slot];
            char text[64];
            if (item >= 0) {
                snprintf(text, sizeof(text), "%s, Stufe %d", BooPetItems::kItems[item].name, pet_.state().items[item]);
            } else {
                snprintf(text, sizeof(text), "%s: nichts", BooPetItems::kSlotNames[slot]);
            }
            Toast(text, 1800);
            hop_ms_ = 260;
            BuildGear(slot);
            if (cb_.changed) cb_.changed();
            idle_ms_ = 0;
            return ShowThumb(slot);
        }
        switch (i) {
            case 0:
                if (pet_.state().sleeping || pet_.state().sick || pet_.state().belly >= 60) {
                    return Do(pet_.Feed(BooPet::Food::kApple));  // Says why not
                }
                return OpenMenu(Menu::kMeal);
            case 1: {
                const auto r = pet_.MayPlay();
                return r.ok() ? OpenMenu(Menu::kGames) : Do(r);
            }
            case 2: return OpenMenu(Menu::kBag);
            case 3:
                if (pet_.state().sleeping) return Do(pet_.Toilet());  // Says why not
                return OpenMenu(Menu::kToilet);
            case 4: return Do(pet_.Wash());
            case 5: return Do(pet_.ToggleSleep());
            default: return Do(pet_.Medicine());
        }
    }

    // ------------------------------------------------------------------ scenes
    void Start(Scene scene, int ms) {
        scene_ = scene;
        scene_ms_ = 0;
        scene_total_ = ms;
        scene_step_ = 0;
        scene_x_ = 0;  // The scene before may have been broken off
        lv_obj_set_style_opa(box_, LV_OPA_COVER, 0);
        Hide(prop_, true);
        Hide(found_, true);
        found_picture_.Free();
        OpenMenu(Menu::kMain);
        Refresh();
        lv_image_set_scale(prop_, 256);
        lv_image_set_rotation(prop_, 0);
        Hide(count_, !Timed());
        ShowBars(!playing());
    }

    // The dots go out clockwise from the top
    void ShowCount(int t) {
        const int gone = std::clamp(t * kCountDots / std::max(1, scene_total_), 0, kCountDots);
        if (gone == count_shown_) {
            return;
        }
        count_shown_ = gone;
        for (int i = 0; i < kCountDots; i++) {
            lv_obj_set_style_bg_color(count_dot_[i], lv_color_hex(i < gone ? 0x232E3A : 0xE8B45A), 0);
        }
    }

    void ShowBars(bool allowed) {
        const bool hide = !allowed || !bars_;
        for (int i = 0; i < kMeters; i++) {
            Hide(meter_[i], hide);
            Hide(meter_icon_[i], hide);
        }
        Hide(level_, hide);
        Hide(level_badge_, hide);
    }

    void Finish() {
        scene_ = Scene::kNone;
        scene_x_ = 0;
        Hide(prop_, true);
        Hide(count_, true);
        for (auto* pad : pad_) Hide(pad, true);
        ShowBars(true);
        lv_obj_set_style_opa(box_, LV_OPA_COVER, 0);
        Hide(found_, true);
        found_picture_.Free();
        OpenMenu(Menu::kMain);
    }

    void StepScene(int ms) {
        if (scene_ == Scene::kNone) {
            return;
        }
        scene_ms_ += ms;
        const int t = scene_ms_;
        const bool over = t >= scene_total_;
        switch (scene_) {
            case Scene::kEating: {
                Hide(prop_, false);
                const double go = std::min(1.0, t / 600.0);
                const double ease = 1 - (1 - go) * (1 - go);
                Place(prop_, 110 + 123 * ease, 360 - 185 * ease - 40 * std::sin(kPi * go));
                const int bite = t < 700 ? 0 : std::min(3, 1 + (t - 700) / 480);
                if (bite > scene_step_) {
                    scene_step_ = bite;
                    lv_image_set_scale(prop_, std::max(1, 256 - 85 * bite));
                    hop_ms_ = 260;
                    for (int i = 0; i < 3; i++) {
                        Emit(BooPetIcons::kStern, 233 + Rnd(-18, 18), 178, Rnd(-60, 60), -Rnd(20, 60),
                             30 + Rnd(0, 20), 600, 0, 260);
                    }
                }
                if (bite >= 3) Hide(prop_, true);
                if (over) {
                    const bool much = Mood() == BooPet::Mood::kOverfed;
                    Burst(much ? BooPetIcons::kBauchweh : BooPetIcons::kHerz, much ? 3 : 5);
                    Ending(much ? Sound::kSad : Sound::kHappy);
                }
                break;
            }
            case Scene::kDrinking: {
                Hide(prop_, t > 2350);
                const double go = std::min(1.0, t / 600.0);
                Place(prop_, 330 - 72 * go, 360 - 170 * go - 30 * std::sin(kPi * go));
                lv_image_set_rotation(prop_, t < 700 ? 0 : -static_cast<int>(std::min(750, (t - 700) / 2)));
                if (t > 800 && t < 2200 && t / 350 != scene_step_) {
                    scene_step_ = t / 350;
                    hop_ms_ = 130;
                    Emit(BooPetIcons::kTraene, 233 + Rnd(-14, 14), 182, Rnd(-30, 30), 30, 36, 600, 0, 220);
                }
                if (over) {
                    Burst(BooPetIcons::kHerz, 4);
                    Ending(Sound::kHappy);
                }
                break;
            }
            case Scene::kBall:
                StepBall(ms);
                break;
            case Scene::kMemory:
                StepMemory(ms);
                break;
            case Scene::kToilet: {
                // The figure goes out of the picture and comes back, nobody watches
                double x = 0;
                if (t < 800) x = 330.0 * t / 800 * t / 800;
                else if (t < 3400) x = 400;
                else x = 330.0 * (1 - (t - 3400) / 800.0);
                scene_x_ = static_cast<int>(x);
                lv_obj_set_style_opa(box_, x > 320 ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
                Hide(prop_, t < 700 || t > 3400);
                lv_image_set_scale(prop_, 420);
                Place(prop_, 233, 215 + (t > 2400 && t < 3100 ? 3 * std::sin(t / 18.0) : 0));
                if (t > 900 && t < 2400 && t / 500 != scene_step_) {
                    scene_step_ = t / 500;
                    small_ ? Emit(BooPetIcons::kTropfen, 233 + Rnd(-12, 12), 130, 0, 90, 90, 800)
                           : Emit(BooPetIcons::kNote, 233 + Rnd(-60, 60), 150, Rnd(-15, 15), -45, 130, 1200);
                }
                if (t > 2400 && t < 3100 && t / 110 != scene_step_) {
                    scene_step_ = t / 110;
                    Emit(BooPetIcons::kTraene, 233 + Rnd(-40, 40), 215, Rnd(-70, 70), -Rnd(60, 110), 70, 650, 0, 340);
                }
                if (over) {
                    scene_x_ = 0;
                    lv_obj_set_style_opa(box_, LV_OPA_COVER, 0);
                    Burst(BooPetIcons::kStern, 4);
                    Ending(Sound::kHappy);
                }
                break;
            }
            case Scene::kFind: {
                // A present falls down, shakes and opens
                if (t < 1300) {
                    Hide(prop_, false);
                    lv_image_set_scale(prop_, 400);
                    const double fall = std::min(1.0, t / 450.0);
                    Place(prop_, 233, 60 + 170 * fall * fall);
                    lv_image_set_rotation(prop_, t < 550 ? 0 : static_cast<int>(90 * std::sin(t / 45.0)));
                    break;
                }
                if (scene_step_ == 0) {
                    scene_step_ = 1;
                    Hide(prop_, true);
                    if (found_picture_.Render(find_, 150, 150, 0)) {
                        lv_image_set_src(found_, found_picture_.dsc());
                        Hide(found_, false);
                    }
                    find_ = -1;  // Seen, even if something interrupts it now
                    Burst(BooPetIcons::kStern, 9);
                    Toast(find_text_.c_str(), 3200);
                    Play(Sound::kLevel);
                }
                if (!lv_obj_has_flag(found_, LV_OBJ_FLAG_HIDDEN)) {
                    lv_obj_set_pos(found_, 233 - found_picture_.dsc()->header.w / 2,
                                   static_cast<int>(200 - 14 * std::fabs(std::sin((t - 1300) / 260.0))) -
                                       found_picture_.dsc()->header.h / 2);
                }
                if (over) {
                    Finish();
                    BuildGear();
                    hop_ms_ = 700;
                    LevelUp();
                }
                break;
            }
            case Scene::kWashing:
                Hide(prop_, false);
                lv_image_set_scale(prop_, 380);
                Place(prop_, 233 + 70 * std::sin(t / 420.0), 78);
                if (t < 2700 && t / 90 != scene_step_) {
                    scene_step_ = t / 90;
                    if (scene_step_ % 2 == 0) {
                        Emit(BooPetIcons::kTraene, 233 + 70 * std::sin(t / 420.0) + Rnd(-22, 40), 118,
                             Rnd(-10, 10), 190, 60, 900);
                    } else {
                        Emit(BooPetIcons::kBlase, 233 + Rnd(-110, 110), Rnd(230, 350), Rnd(-14, 14),
                             -Rnd(35, 75), 90 + Rnd(0, 130), 1500);
                    }
                }
                if (over) {
                    Burst(BooPetIcons::kStern, 6);
                    Ending(Sound::kHappy);
                }
                break;
            case Scene::kMedicine: {
                Hide(prop_, false);
                const double go = std::min(1.0, t / 900.0);
                Place(prop_, 355 - 122 * go, 365 - 190 * go - 60 * std::sin(kPi * go));
                lv_image_set_rotation(prop_, static_cast<int>(3600 * go));
                if (t > 900) Hide(prop_, true);
                if (over) {
                    Burst(BooPetIcons::kHerz, 5);
                    Ending(Sound::kHappy);
                }
                break;
            }
            case Scene::kStars:
                ShowCount(t);
                if ((target_ms_ -= ms) <= 0) {
                    NewStar();
                }
                lv_image_set_scale(prop_, 270 + static_cast<int>(30 * std::sin(t / 90.0)));
                if (over) {
                    const int points = score_;
                    Finish();
                    Do(pet_.Played(points, true));
                }
                break;
            case Scene::kTraining: {
                ShowCount(t);
                rep_ms_ = std::max(0, rep_ms_ - ms);
                Hide(prop_, false);
                lv_image_set_scale(prop_, 440);
                Place(prop_, 233, 262 - 150 * std::sin(kPi * rep_ms_ / 320.0));
                if (over) {
                    const int reps = score_;
                    Finish();
                    Do(pet_.Trained(reps));
                }
                break;
            }
            case Scene::kRps:
                Hide(prop_, false);
                lv_image_set_scale(prop_, 420);
                Place(prop_, 233, 190 - (t < 1200 ? 24 * std::fabs(std::sin(t * kPi / 400)) : 0));
                if (t < 1200) {
                    static constexpr int kTurn[] = {BooPetIcons::kStein, BooPetIcons::kSchere, BooPetIcons::kPapier};
                    SetIcon(prop_, t / 200 % 2 ? BooPetIcons::kFragezeichen : kTurn[t / 400 % 3]);
                } else {
                    static constexpr int kMine[] = {BooPetIcons::kStein, BooPetIcons::kSchere, BooPetIcons::kPapier};
                    SetIcon(prop_, kMine[rps_mine_]);
                }
                if (over) {
                    // Stone beats scissors beats paper beats stone
                    const int d = (rps_mine_ - rps_yours_ + 3) % 3;
                    Finish();
                    Do(pet_.Played(d == 0 ? 2 : d == 1 ? 5 : 1, false));
                }
                break;
            default:
                break;
        }
    }

    void Ending(Sound sound) {
        Finish();
        Toast(after_text_.c_str(), 2600);
        Play(sound);
        Surprise();
    }

    // After an action: first the thing that was found, then the new level
    void Surprise() {
        if (scene_ != Scene::kNone) {
            return;
        }
        if (find_ < 0) {
            LevelUp();
            return;
        }
        Start(Scene::kFind, 4300);
        SetIcon(prop_, BooPetIcons::kGeschenk);
    }

    // ------------------------------------------------------------------ what it wears
    void ClearGear(int only = -1) {
        for (int i = 0; i < BooPetItems::kSlots; i++) {
            if (only >= 0 && i != only) continue;
            if (gear_[i] != nullptr) {
                lv_obj_delete(gear_[i]);
                gear_[i] = nullptr;
            }
            gear_picture_[i].Free();
        }
        if (only < 0 && overhang_ > 0) {
            overhang_ = 0;
            lv_obj_refresh_ext_draw_size(box_);
        }
    }

    // only: this place, the others stay as they are
    void BuildGear(int only = -1) {
        ClearGear(only);
        const int width = lv_image_get_src_width(image_), height = lv_image_get_src_height(image_);
        const auto& body = BooPetGear::BodyFor(width);
        // The figure may be shown smaller than it is
        const float scale = lv_image_get_scale(image_) / 256.0f * (width > 0 ? static_cast<float>(width) / body.width : 1);
        for (int slot = 0; slot < BooPetItems::kSlots; slot++) {
            const int item = pet_.state().worn[slot];
            if (item < 0 || (only >= 0 && slot != only)) {
                continue;
            }
            const bool pal = slot == BooPetItems::kPal;
            const auto fit = BooPetGear::FitOn(body, item);
            auto& picture = gear_picture_[slot];
            if (!picture.Render(item, fit.w * (pal ? 1 : scale), fit.h * (pal ? 1 : scale), fit.tilt)) {
                continue;
            }
            lv_obj_t* o = gear_[slot] = lv_image_create(pal ? root_ : box_);
            lv_image_set_src(o, picture.dsc());
            const int w = picture.dsc()->header.w, h = picture.dsc()->header.h;
            if (pal) {
                lv_obj_move_to_index(o, 0);
                pal_x_ = 378 - w / 2;
                pal_y_ = 240 - h / 2;
                lv_obj_set_pos(o, pal_x_, pal_y_);
                continue;
            }
            // Middle of the thing seen from the middle of the figure
            const float mx = (fit.x - body.width / 2.0f) * scale + picture.dx();
            const float my = (fit.y - (height > 0 ? body.height : 0) / 2.0f) * scale + picture.dy();
            lv_obj_add_flag(o, LV_OBJ_FLAG_FLOATING);  // Must not move the figure
            lv_obj_align(o, LV_ALIGN_CENTER, static_cast<int>(std::lround(mx)), static_cast<int>(std::lround(my)));
            lv_image_set_pivot(o, static_cast<int>(std::lround(w / 2.0f - mx)), static_cast<int>(std::lround(h / 2.0f - my)));
        }
        // From the head to the hand, the hand is in front
        for (int i = 0; i < BooPetItems::kPal; i++) {
            if (gear_[i] != nullptr) lv_obj_move_to_index(gear_[i], -1);
        }
        ShowTint(shown_tint_);
        MeasureOverhang();
        gear_turn_ = 0;
    }

    void MeasureOverhang() {
        // A hat reaches over the edge of the figure's box, which would cut it off
        overhang_ = base_rotation_ % 900 != 0 ? 130 : 0;  // Tilted, the corners stick out
        lv_obj_update_layout(box_);
        lv_area_t in, out;
        lv_obj_get_coords(box_, &in);
        for (int i = 0; i < BooPetItems::kPal; i++) {
            if (gear_[i] == nullptr) continue;
            lv_obj_get_coords(gear_[i], &out);
            overhang_ = std::max<int>({overhang_, in.x1 - out.x1, in.y1 - out.y1, out.x2 - in.x2, out.y2 - in.y2});
        }
        lv_obj_refresh_ext_draw_size(box_);
    }

    void StepGear(int turn) {
        if (turn != gear_turn_) {
            gear_turn_ = turn;
            for (int i = 0; i < BooPetItems::kPal; i++) {
                if (gear_[i] != nullptr) lv_image_set_rotation(gear_[i], turn);
            }
        }
        if (lv_obj_t* pal = gear_[BooPetItems::kPal]) {
            const double t = t_ / 1000.0;
            const int item = pet_.state().worn[BooPetItems::kPal];
            const bool sits = item >= 0 && BooPetItems::kItems[item].sits == BooPetItems::kSitting;
            lv_obj_set_pos(pal, pal_x_ + (sits ? 0 : static_cast<int>(std::lround(7 * std::sin(0.9 * t)))),
                           pal_y_ + (sits ? 24 - static_cast<int>(std::lround(3 * std::fabs(std::sin(1.6 * t))))
                                          : static_cast<int>(std::lround(8 * std::sin(1.7 * t)))));
        }
    }

    void LevelUp() {
        if (!level_up_ || scene_ != Scene::kNone) {
            return;
        }
        level_up_ = false;
        const int level = pet_.level();
        char text[64];
        bool unlocked = false, things = false;
        for (const auto& item : BooPetItems::kItems) things = things || item.level == level;
        for (int i = 0; i < BooPet::kScenes; i++) unlocked = unlocked || BooPet::SceneLevel(i) == level;
        snprintf(text, sizeof(text), unlocked ? "Stufe %d! Neue Umgebung in der App!"
                                              : things ? "Stufe %d! Jetzt gibt es neue Sachen!"
                                                       : "Stufe %d erreicht!", level);
        Toast(text, 4200);
        hop_ms_ = 2400;
        Burst(BooPetIcons::kKrone, 1);
        Burst(BooPetIcons::kStern, 8);
        Play(Sound::kLevel);
    }

    // ------------------------------------------------------------------ anger
    void Rage() {
        if (scene_ != Scene::kNone) {
            Finish();
        }
        const bool already = rage_ms_ > 0;
        rage_ms_ = 20000;
        shakes_ = 0;
        if (!already) {
            pet_.Anger();
            if (cb_.changed) cb_.changed();
        }
        static constexpr const char* kWords[] = {"Jetzt reicht's! Hör sofort auf!", "Lass das, sonst rappelt's!",
                                                 "Noch einmal, und ich rede kein Wort mehr mit dir!"};
        Toast(kWords[already ? Rnd(1, 2) : 0], 3200);
        shake_head_ms_ = 900;
        for (int i = 0; i < 6; i++) {
            Emit(BooPetIcons::kDampf, i % 2 ? 180 : 286, 80, i % 2 ? -Rnd(30, 80) : Rnd(30, 80), -Rnd(40, 80), 150, 1100, i * 110);
        }
        Play(Sound::kShout);
        growl_ms_ = 2600;
        Refresh();
    }
    // ------------------------------------------------------------------ attention
    bool Pouting() const { return pet_.figure() == BooPet::kNeedy && ignored_ >= 3 && !pet_.state().sleeping; }
    // Whoever does not look after this one gets reminded, and in the end it sulks
    void StepAttention(int ms) {
        if (pet_.figure() < 0 || pet_.state().sleeping || pet_.state().sick || rage_ms_ > 0) {
            wait_ms_ = ignored_ = 0;
            return;
        }
        if (scene_ != Scene::kNone || menu_ != Menu::kMain) {
            wait_ms_ = 0;
            return;
        }
        const bool needy = pet_.figure() == BooPet::kNeedy;
        if ((wait_ms_ += ms) < (needy ? patience_ms_ : 2 * patience_ms_) || toast_ms_ > 0) {
            return;
        }
        // The others just talk to themselves now and then
        static constexpr const char* kLines[2][4] = {
            {"Hallo? Ich bin auch noch da!", "Du beachtest mich gar nicht.", "Einmal streicheln, bitte!", "Schau mich mal an!"},
            {"Gut, dann schmolle ich eben.", "Hmpf. Ich rede nicht mehr mit dir.", "Ein Kompliment wäre jetzt nett.", "Ich warte immer noch …"}};
        const int stage = needy ? std::min(ignored_, 2) : 0;
        int line = Rnd(0, 2);
        if (line >= said_) ++line;  // Not the same one again
        said_ = line;
        Toast(stage == 0 ? pet_.character().idle[line] : kLines[stage - 1][line], 3400);
        if (stage == 0) {
            hop_ms_ = 520;
            static constexpr int kThoughts[BooPet::kFigures] = {
                BooPetIcons::kKaffee, BooPetIcons::kHantel, BooPetIcons::kSeife, BooPetIcons::kMond, BooPetIcons::kHerz,
                BooPetIcons::kFragezeichen, BooPetIcons::kBall, BooPetIcons::kZzz, BooPetIcons::kPizza, BooPetIcons::kKrone};
            Emit(kThoughts[pet_.figure()], 306, 112, 12, -34, 150, 1900);
        } else if (stage == 1) {
            shake_head_ms_ = 500;
        }
        Play(stage == 0 ? Sound::kTap : Sound::kSad);
        ignored_ = needy ? std::min(ignored_ + 1, 5) : 0;
        wait_ms_ = 0;
        patience_ms_ = 45000 + Rnd(0, 30) * 1000;
        Refresh();
    }

    // Growls, snorts and grumbles until it has calmed down
    void StepRage(int ms) {
        if (rage_ms_ <= 0) {
            return;
        }
        rage_ms_ -= ms;
        if (rage_ms_ <= 0) {
            rage_ms_ = 0;
            if (scene_ == Scene::kNone) {
                Toast("Hmpf. Ich hab mich wieder beruhigt.", 2600);
                Play(Sound::kSnort);
            }
            return;
        }
        if ((growl_ms_ -= ms) > 0 || scene_ != Scene::kNone) {
            return;
        }
        growl_ms_ = 2800 + Rnd(0, 1400);
        growl_ = (growl_ + Rnd(1, 2)) % 3;  // Never the same one twice in a row
        switch (growl_) {
            case 0:
                Play(Sound::kGrowl);
                shake_head_ms_ = 1100;
                break;
            case 1:
                Play(Sound::kSnort);
                for (int i = 0; i < 4; i++) {  // Out of both sides of the nose
                    Emit(BooPetIcons::kDampf, i % 2 ? 214 : 252, 150, i % 2 ? -90 : 90, 25, 90, 700, i / 2 * 330);
                }
                break;
            default:
                Play(Sound::kGrumble);
                hop_ms_ = 520;
                break;
        }
    }

    // ------------------------------------------------------------------ ball
    void StepBall(int ms) {
        const float dt = ms / 1000.0f;
        ball_vy_ += (150 + 9 * std::min(score_, 25)) * dt;  // Gets faster
        ball_x_ += ball_vx_ * dt;
        ball_y_ += ball_vy_ * dt;
        if (ball_x_ < 80 || ball_x_ > 386) {
            ball_x_ = std::clamp(ball_x_, 80.0f, 386.0f);
            ball_vx_ = -ball_vx_;
        }
        if (ball_y_ < 60) {
            ball_y_ = 60;
            ball_vy_ = std::fabs(ball_vy_) * 0.3f;
        }
        Hide(prop_, false);
        lv_image_set_rotation(prop_, (static_cast<int>(ball_x_ * 14) % 3600 + 3600) % 3600);
        Place(prop_, ball_x_, ball_y_);
        if (ball_y_ > 420) {
            const int hits = score_;
            char text[48];
            snprintf(text, sizeof(text), hits == 0 ? "Oh, daneben!" : "%d Mal hochgehalten!", hits);
            Finish();
            Do(pet_.Played(std::min(hits, 20), false, text));
        }
    }
    void HitBall(int x, int y) {
        if (std::hypot(x - ball_x_, y - ball_y_) > 95) {
            return;
        }
        ++score_;
        ball_vy_ = -static_cast<float>(230 + 5 * std::min(score_, 25));
        ball_vx_ = std::clamp((ball_x_ - x) * 2.2f + Rnd(-25, 25), -150.0f, 150.0f);
        hop_ms_ = 260;
        Count();
        Play(Sound::kTap);
    }

    // ------------------------------------------------------------------ remember the order
    void NextRound() {
        if (order_length_ < kOrder) {
            order_[order_length_++] = static_cast<uint8_t>(Rnd(0, 3));
        }
        order_at_ = 0;
        showing_ = true;
        pad_ms_ = -1500;
    }
    void Light(int pad) {
        for (int i = 0; i < 4; i++) {
            lv_obj_set_style_border_width(pad_[i], i == pad ? 6 : 0, 0);
            lv_obj_set_style_opa(pad_icon_[i], i == pad ? 255 : 110, 0);
        }
    }
    void StepMemory(int ms) {
        pad_ms_ += ms;
        if (showing_) {
            const int step = std::max(520, 800 - 30 * order_length_);
            const int at = pad_ms_ < 0 ? -1 : pad_ms_ / step;
            if (at >= order_length_) {
                showing_ = false;
                order_at_ = 0;
                pad_ms_ = 0;
                Light(-1);
                Toast("Jetzt du!", 1000);
                return;
            }
            // Dark in between, so that the same one twice can be seen
            Light(at >= 0 && pad_ms_ % step < step * 2 / 3 ? order_[at] : -1);
            if (at >= 0 && at != order_at_ - 1) {
                order_at_ = at + 1;
                Play(Sound::kTap);
            }
            return;
        }
        if (order_at_ < 0) {  // A round was right, a short pause
            if (pad_ms_ > 700) NextRound();
            return;
        }
        if (pad_ms_ > 350) Light(-1);
        if (pad_ms_ > 9000) EndMemory();
    }
    void TapPad(int x, int y) {
        if (showing_ || order_at_ < 0) {
            return;
        }
        for (int i = 0; i < 4; i++) {
            if (std::hypot(x - pad_x_[i], y - pad_y_[i]) > 75) continue;
            Light(i);
            pad_ms_ = 0;
            if (i != order_[order_at_]) {
                EndMemory();
                return;
            }
            Play(Sound::kTap);
            hop_ms_ = 200;
            if (++order_at_ >= order_length_) {
                ++score_;
                order_at_ = -1;
                Play(Sound::kHappy);
                Emit(BooPetIcons::kStern, 233, 150, 0, -40, 160, 900);
                if (order_length_ >= kOrder) EndMemory();
            }
            return;
        }
    }
    void EndMemory() {
        const int rounds = score_;
        char text[48];
        snprintf(text, sizeof(text), rounds == 0 ? "Hoppla, falsch!" : rounds == 1 ? "1 Runde gemerkt!" : "%d Runden gemerkt!", rounds);
        Finish();
        Do(pet_.Played(std::min(rounds * 2, 20), false, text));
    }

    void NewStar() {
        const double angle = Rnd(0, 359) * kPi / 180;
        const int radius = Rnd(40, 150);
        star_x_ = 233 + static_cast<int>(radius * std::cos(angle));
        star_y_ = 233 + static_cast<int>(radius * std::sin(angle));
        Place(prop_, star_x_, star_y_);
        Hide(prop_, false);
        target_ms_ = std::max(750, 1500 - 40 * score_);
    }

    void CatchStar(int x, int y) {
        if (scene_ms_ < 300 || std::hypot(x - star_x_, y - star_y_) > 58) {
            return;
        }
        ++score_;
        for (int i = 0; i < 3; i++) {
            Emit(BooPetIcons::kStern, star_x_, star_y_, Rnd(-110, 110), -Rnd(40, 130), 60 + Rnd(0, 40), 600);
        }
        Count();
        Play(Sound::kTap);
        hop_ms_ = 300;
        NewStar();
    }

    void Rep() {
        if (rep_ms_ > 170) {
            return;  // Every repetition needs its time
        }
        rep_ms_ = 320;
        ++score_;
        hop_ms_ = 280;
        if (score_ % 4 == 0) {
            Emit(BooPetIcons::kTraene, 300, 110, 45, -30, 70, 800, 0, 200);
        }
        Count();
    }

    void Count() {
        char text[12];
        snprintf(text, sizeof(text), "%d", score_);
        Toast(text, 1200);
    }

    void PlayRps(int yours) {
        rps_yours_ = yours;
        rps_mine_ = Rnd(0, 2);
        Hide(toast_, true);
        Start(Scene::kRps, 2600);
        SetIcon(prop_, BooPetIcons::kFragezeichen);
    }

    // ------------------------------------------------------------------ body and mood
    void StepBody(int ms) {
        const double t = t_ / 1000.0;
        double x = scene_x_;
        double y = 0;
        double turn = 0;
        const auto m = Mood();
        // Bad moods move in short bursts, so that the figure is not restless all the time
        const bool burst = static_cast<int>(t) % 5 < 2;
        if (scene_ == Scene::kNone) {
            switch (m) {
                case BooPet::Mood::kHappy: y = -7 * std::fabs(std::sin(3.2 * t)); break;
                case BooPet::Mood::kContent: y = 2.5 * std::sin(1.7 * t); break;
                case BooPet::Mood::kSleeping: y = 10 + 4 * std::sin(1.3 * t); turn = 5; break;
                case BooPet::Mood::kSick: y = 8; if (burst) x += 2.5 * std::sin(24 * t); break;
                case BooPet::Mood::kOverfed: y = 6 + 3 * std::sin(2 * t); break;
                case BooPet::Mood::kToilet: x += 8 * std::sin(11 * t); y = -3 * std::fabs(std::sin(11 * t)); break;
                case BooPet::Mood::kHungry: y = 4; if (burst) x += 4 * std::sin(9 * t); break;
                case BooPet::Mood::kTired: y = 8 + 6 * std::sin(0.9 * t); break;
                case BooPet::Mood::kDirty: if (burst) x += 5 * std::sin(7 * t); break;
                case BooPet::Mood::kLonely: y = 10 + 2 * std::sin(t); turn = 4; break;
                case BooPet::Mood::kBored: x += 10 * std::sin(0.8 * t); y = 5; break;
                case BooPet::Mood::kAngry: y = burst ? -6 * std::fabs(std::sin(10 * t)) : 0; break;
            }
        }
        if (hop_ms_ > 0) {
            hop_ms_ -= ms;
            y -= 16 * std::fabs(std::sin(hop_ms_ * kPi / 260));
        }
        if (shake_head_ms_ > 0) {
            shake_head_ms_ -= ms;
            x += 11 * std::sin(shake_head_ms_ * kPi / 90);
        }
        if (pet_.tipsy() > 20 && scene_ == Scene::kNone) {  // Sways after a beer
            x += 0.16 * pet_.tipsy() * std::sin(1.9 * t);
            turn += 0.07 * pet_.tipsy() * std::sin(1.4 * t);
        }
        if (pet_.kick() > 40 && scene_ == Scene::kNone) {
            x += 1.6 * std::sin(31 * t);
        }
        lv_obj_set_style_translate_x(box_, static_cast<int>(std::lround(x)), 0);
        lv_obj_set_style_translate_y(box_, kFigureY + static_cast<int>(std::lround(y)), 0);
        lv_image_set_rotation(image_, base_rotation_ + static_cast<int>(turn * 10));
        StepGear(base_rotation_ + static_cast<int>(turn * 10));
        // Tint
        int tint = 0;
        if (scene_ == Scene::kNone || scene_ == Scene::kMedicine) {
            tint = m == BooPet::Mood::kSleeping ? 1 : m == BooPet::Mood::kSick ? 2
                 : m == BooPet::Mood::kOverfed ? 3 : m == BooPet::Mood::kAngry ? 4
                 : m == BooPet::Mood::kLonely || m == BooPet::Mood::kBored ? 5
                 : m == BooPet::Mood::kDirty ? 6 : 0;
        }
        if (tint != shown_tint_) {
            ShowTint(tint);
        }
        if (!lv_obj_has_flag(bubble_, LV_OBJ_FLAG_HIDDEN)) {
            const int by = static_cast<int>(std::lround(4 * std::sin(2.2 * t)));
            lv_obj_set_pos(bubble_, 309, 94 + by);
            lv_obj_set_pos(bubble_dot_[1], 306, 162 + by / 2);
            lv_obj_set_pos(bubble_dot_[0], 295, 176 + by / 3);
        }
    }

    // Colours the figure and what it wears, but nothing around it
    void ShowTint(int tint) {
        static constexpr struct { uint32_t color; lv_opa_t opa; } kTint[] = {
            {0, 0}, {0x182050, 120}, {0x6FB050, 90}, {0x90C060, 70}, {0xD02818, 85}, {0x4860B0, 80}, {0x6A4A20, 95}};
        shown_tint_ = tint;
        const auto apply = [tint](lv_obj_t* o) {
            lv_obj_set_style_image_recolor(o, lv_color_hex(kTint[tint].color), 0);
            lv_obj_set_style_image_recolor_opa(o, kTint[tint].opa, 0);
        };
        apply(image_);
        for (int i = 0; i < BooPetItems::kPal; i++) {
            if (gear_[i] != nullptr) apply(gear_[i]);
        }
    }

    // ------------------------------------------------------------------ sky
    float Hour() const {
        const int64_t now = pet_.state().last;  // Local wall clock
        return now > 0 ? static_cast<float>(now % 86400) / 3600.0f : 12.0f;
    }
    // Celestial things are part of the sky, the twinkling stars come at night only
    bool ShowsDecor(int icon) const {
        if (sky_pixels_ == nullptr) return true;
        if (icon == BooPetIcons::kSonne || icon == BooPetIcons::kMond) return false;
        return icon != BooPetIcons::kStern || shown_scenery_ == BooPetSky::kSpace || BooPetSky::Daylight(Hour()) < 0.4f;
    }
    void UpdateSky(bool anew) {
        if (!sky_on_) {
            FreeSky();
            return;
        }
        const int scene = std::clamp(pet_.state().scene, 0, BooPet::kScenes - 1);
        const int step = BooPetSky::Step(scene, Hour());
        if (!anew && step == sky_step_) {
            return;
        }
        if (sky_pixels_ == nullptr) {
            constexpr size_t kBytes = BooPetSky::kSize * BooPetSky::kSize * 2;
            sky_pixels_ = static_cast<uint16_t*>(std::malloc(kBytes));
            if (sky_pixels_ == nullptr) {
                return;  // Stays black
            }
            sky_dsc_ = {};
            sky_dsc_.header.magic = LV_IMAGE_HEADER_MAGIC;
            sky_dsc_.header.cf = LV_COLOR_FORMAT_RGB565;
            sky_dsc_.header.w = sky_dsc_.header.h = BooPetSky::kSize;
            sky_dsc_.header.stride = BooPetSky::kSize * 2;
            sky_dsc_.data_size = kBytes;
            sky_dsc_.data = reinterpret_cast<const uint8_t*>(sky_pixels_);
            sky_step_ = -1;
        }
        if (step != sky_step_) {
            sky_step_ = step;
            BooPetSky::Draw(sky_pixels_, scene, Hour());
            lv_image_cache_drop(&sky_dsc_);
        }
        lv_image_set_src(sky_, &sky_dsc_);
        Hide(sky_, false);
        lv_obj_invalidate(sky_);
        if (cb_.sky) cb_.sky(true);
        for (int i = 0; i < kDecor; i++) {
            const void* src = lv_image_get_src(decor_[i]);
            const int icon = static_cast<int>(static_cast<const lv_image_dsc_t*>(src) - BooPetIcons::kIcons);
            Hide(decor_[i], !ShowsDecor(icon));
        }
    }
    void FreeSky() {
        if (sky_pixels_ == nullptr) {
            return;
        }
        Hide(sky_, true);
        lv_image_set_src(sky_, &BooPetIcons::kIcons[0]);  // Lets go of the picture
        lv_image_cache_drop(&sky_dsc_);
        std::free(sky_pixels_);
        sky_pixels_ = nullptr;
        if (cb_.sky) cb_.sky(false);
    }

    // Small signs around the figure now and then
    void StepMood(int ms) {
        if (scene_ != Scene::kNone || (mood_ms_ -= ms) > 0) {
            return;
        }
        mood_ms_ = 900;
        const auto m = Mood();
        switch (m) {
            case BooPet::Mood::kHappy:
                mood_ms_ = 2600;
                Emit(Rnd(0, 2) ? BooPetIcons::kHerz : BooPetIcons::kNote, 233 + Rnd(-120, 120), 150, Rnd(-12, 12), -38, 90, 1900);
                break;
            case BooPet::Mood::kSleeping:
                mood_ms_ = 1300;
                Letter(290, 110);
                break;
            case BooPet::Mood::kTired:
                mood_ms_ = 2600;
                Letter(290, 110);
                break;
            case BooPet::Mood::kSick:
            case BooPet::Mood::kHungry:
                Emit(BooPetIcons::kTraene, Rnd(0, 1) ? 170 : 296, 95, Rnd(-6, 6), 45, 60, 1100);
                mood_ms_ = 1500;
                break;
            case BooPet::Mood::kLonely:
                Emit(BooPetIcons::kTraene, Rnd(0, 1) ? 200 : 266, 135, 0, 70, 65, 1200);
                break;
            case BooPet::Mood::kDirty:
                Emit(BooPetIcons::kFliege, Rnd(110, 350), Rnd(90, 280), Rnd(-70, 70), Rnd(-30, 30), 95, 1500);
                break;
            case BooPet::Mood::kAngry:
                Emit(BooPetIcons::kDampf, Rnd(0, 1) ? 180 : 286, 70, Rnd(-10, 10), -55, 120, 900);
                break;
            case BooPet::Mood::kOverfed:
                mood_ms_ = 1800;
                Emit(BooPetIcons::kBauchweh, 233 + Rnd(-30, 30), 240, Rnd(-20, 20), -40, 80, 1400);
                break;
            case BooPet::Mood::kToilet:
                Emit(BooPetIcons::kTraene, Rnd(0, 1) ? 165 : 300, 90, Rnd(-40, 40), -40, 60, 700, 0, 200);
                break;
            default:
                mood_ms_ = 3000;
                break;
        }
    }

    // ------------------------------------------------------------------ particles
    void Emit(int icon, double x, double y, int vx, int vy, int scale, int life, int delay = 0, int gravity = 0) {
        for (auto& p : particles_) {
            if (p.left > 0 || p.delay > 0) {
                continue;
            }
            SetIcon(p.obj, icon);
            lv_image_set_scale(p.obj, scale);
            p.x = static_cast<float>(x);
            p.y = static_cast<float>(y);
            p.vx = static_cast<float>(vx);
            p.vy = static_cast<float>(vy);
            p.life = p.left = life;
            p.delay = delay;
            gravity_[&p - particles_] = gravity;
            Place(p.obj, x, y);
            lv_obj_set_style_opa(p.obj, LV_OPA_COVER, 0);
            Hide(p.obj, delay > 0);
            return;
        }
    }
    // The Z of a sleeping figure is a small moon drifting away
    void Letter(int x, int y) { Emit(BooPetIcons::kZzz, x, y, 14, -34, 90 + Rnd(0, 60), 2100); }

    void Burst(int icon, int n) {
        for (int i = 0; i < n; i++) {
            const double a = 2 * kPi * i / n + 0.4;
            if (n == 1) {
                Emit(icon, 233, 130, 0, -28, 330, 2600);
            } else {
                Emit(icon, 233 + 70 * std::cos(a), 190 + 70 * std::sin(a), static_cast<int>(90 * std::cos(a)),
                     static_cast<int>(90 * std::sin(a)) - 40, 120 + Rnd(0, 70), 1200 + Rnd(0, 400), i * 40, 60);
            }
        }
    }

    void StepParticles(int ms) {
        for (auto& p : particles_) {
            if (p.delay > 0) {
                p.delay -= ms;
                if (p.delay <= 0) {
                    p.delay = 0;
                    Hide(p.obj, false);
                }
                continue;
            }
            if (p.left <= 0) {
                continue;
            }
            p.left -= ms;
            if (p.left <= 0) {
                Hide(p.obj, true);
                continue;
            }
            const float dt = ms / 1000.0f;
            p.vy += gravity_[&p - particles_] * dt;
            p.x += p.vx * dt;
            p.y += p.vy * dt;
            Place(p.obj, p.x, p.y);
            if (p.left * 3 < p.life) {
                lv_obj_set_style_opa(p.obj, static_cast<lv_opa_t>(255 * p.left * 3 / p.life), 0);
            }
        }
    }

    void ClearParticles() {
        for (auto& p : particles_) {
            p.left = p.delay = 0;
            if (p.obj != nullptr) {
                Hide(p.obj, true);
            }
        }
    }

    // ------------------------------------------------------------------ surroundings
    void BuildScenery() {
        struct Item { int icon, x, y, scale; };
        // The figure's own picture is black around it, so everything stands beside it
        static constexpr Item kItems[BooPet::kScenes][kDecor] = {
            {{BooPetIcons::kMond, 105, 130, 190}, {BooPetIcons::kStern, 62, 205, 60}, {BooPetIcons::kStern, 130, 75, 45},
             {BooPetIcons::kStern, 345, 215, 50}, {BooPetIcons::kStern, 385, 180, 75}, {BooPetIcons::kStern, 84, 262, 40}, {BooPetIcons::kStern, 372, 262, 45}},
            {{BooPetIcons::kSonne, 105, 125, 210}, {BooPetIcons::kBlume, 78, 285, 190}, {BooPetIcons::kBlume, 122, 300, 130},
             {BooPetIcons::kBlume, 388, 285, 190}, {BooPetIcons::kBlume, 345, 302, 130}, {BooPetIcons::kFliege, 80, 215, 60}, {BooPetIcons::kFliege, 380, 210, 55}},
            {{BooPetIcons::kSonne, 105, 125, 220}, {BooPetIcons::kMuschel, 80, 290, 150}, {BooPetIcons::kBall, 385, 285, 190},
             {BooPetIcons::kMuschel, 122, 305, 100}, {BooPetIcons::kBlase, 72, 215, 70}, {BooPetIcons::kBlase, 390, 215, 90}, {BooPetIcons::kTraene, 345, 300, 70}},
            {{BooPetIcons::kSchnee, 90, 110, 110}, {BooPetIcons::kSchnee, 70, 200, 80}, {BooPetIcons::kSchnee, 115, 260, 130},
             {BooPetIcons::kSchnee, 350, 210, 70}, {BooPetIcons::kSchnee, 388, 240, 110}, {BooPetIcons::kSchnee, 130, 170, 60}, {BooPetIcons::kSchnee, 365, 290, 90}},
            {{BooPetIcons::kRakete, 100, 160, 230}, {BooPetIcons::kStern, 70, 250, 60}, {BooPetIcons::kMond, 385, 260, 150},
             {BooPetIcons::kStern, 130, 80, 50}, {BooPetIcons::kStern, 350, 200, 45}, {BooPetIcons::kStern, 398, 195, 65}, {BooPetIcons::kStern, 112, 290, 45}}};
        shown_scenery_ = std::clamp(pet_.state().scene, 0, BooPet::kScenes - 1);
        for (int i = 0; i < kDecor; i++) {
            Item item = kItems[shown_scenery_][i];
            if (sky_pixels_ != nullptr && shown_scenery_ == 1 && item.icon == BooPetIcons::kBlume) {
                item.y += 16;  // On the ground
            }
            if (sky_pixels_ != nullptr && shown_scenery_ == 2 && (item.icon == BooPetIcons::kMuschel || item.icon == BooPetIcons::kBall)) {
                item.x += item.x < 233 ? 40 : -34;
                item.y += 40;
            }
            SetIcon(decor_[i], item.icon);
            lv_image_set_scale(decor_[i], item.scale);
            lv_image_set_rotation(decor_[i], 0);
            lv_obj_set_style_opa(decor_[i], 200, 0);
            decor_x_[i] = item.x;
            decor_y_[i] = item.y;
            Place(decor_[i], item.x, item.y);
            Hide(decor_[i], !ShowsDecor(item.icon));
        }
    }

    // One piece per step is enough and keeps the redrawn area small
    void StepScenery() {
        const int i = decor_turn_ = (decor_turn_ + 1) % kDecor;
        const double t = t_ / 1000.0;
        switch (shown_scenery_) {
            case 3: {  // Falling snow
                const double y = std::fmod(decor_y_[i] + 22 * t, 250.0) + 70;
                Place(decor_[i], decor_x_[i] + 8 * std::sin(t + i), y);
                break;
            }
            case 0:
                if (i > 0) lv_obj_set_style_opa(decor_[i], static_cast<lv_opa_t>(150 + 90 * std::sin(1.5 * t + i * 2)), 0);
                break;
            case 4:
                if (i == 0) Place(decor_[0], decor_x_[0], decor_y_[0] + 9 * std::sin(1.3 * t));
                else if (i != 2) lv_obj_set_style_opa(decor_[i], static_cast<lv_opa_t>(150 + 90 * std::sin(1.5 * t + i * 2)), 0);
                break;
            default:
                if (i == 0) lv_image_set_rotation(decor_[0], static_cast<int>(t * 80) % 3600);
                else if (i < 5) lv_image_set_rotation(decor_[i], static_cast<int>(60 * std::sin(1.4 * t + i)));
                else Place(decor_[i], decor_x_[i] + 14 * std::sin(1.1 * t + i), decor_y_[i] + 9 * std::sin(1.9 * t + i));
                break;
        }
    }

    void Toast(const char* text, int ms) {
        if (text == nullptr || *text == 0) {
            return;
        }
        lv_label_set_text(toast_, text);
        lv_point_t size;
        lv_text_get_size(&size, text, lv_obj_get_style_text_font(toast_, LV_PART_MAIN), 0, 0,
                         LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        lv_obj_set_width(toast_, std::min<int>(size.x + 40, 250));
        lv_obj_align(toast_, LV_ALIGN_BOTTOM_MID, 0, -116);
        Hide(toast_, false);
        toast_ms_ = ms;
    }

    BooPet& pet_;
    Callbacks cb_;
    lv_obj_t *screen_ = nullptr, *box_ = nullptr, *image_ = nullptr;
    lv_obj_t *badge_ = nullptr, *badge_icon_ = nullptr;
    lv_obj_t *back_ = nullptr, *root_ = nullptr, *sky_ = nullptr;
    lv_obj_t *decor_[kDecor] = {}, *meter_[kMeters] = {}, *meter_icon_[kMeters] = {};
    lv_obj_t *pile_[BooPet::kMaxPiles] = {}, *bubble_ = nullptr, *bubble_icon_ = nullptr, *bubble_dot_[2] = {};
    lv_obj_t *prop_ = nullptr, *count_ = nullptr, *toast_ = nullptr;
    lv_obj_t *button_[kButtons] = {}, *button_icon_[kButtons] = {};
    lv_obj_t *level_ = nullptr, *level_badge_ = nullptr, *level_number_ = nullptr;
    int shown_level_ = 0, tap_x_ = 0, tap_y_ = 0;
    uint32_t tap_ms_ = 0;
    lv_obj_t *puddle_ = nullptr, *pad_[4] = {}, *pad_icon_[4] = {};
    int pad_x_[4] = {}, pad_y_[4] = {}, pad_ms_ = 0, order_length_ = 0, order_at_ = 0;
    uint8_t order_[kOrder] = {};
    bool showing_ = false, small_ = true;
    float ball_x_ = 0, ball_y_ = 0, ball_vx_ = 0, ball_vy_ = 0;
    int rage_ms_ = 0, shakes_ = 0, growl_ms_ = 0, growl_ = 0;
    int scare_ms_ = 0, wait_ms_ = 0, patience_ms_ = 40000, ignored_ = 0, said_ = 3;
    uint32_t shake_ms_ = 0;
    lv_image_dsc_t sky_dsc_ = {};
    uint16_t* sky_pixels_ = nullptr;
    int sky_step_ = -1;
    bool sky_on_ = true;
    bool bars_ = true, tapped_ = false;
    uint32_t meter_color_[kMeters] = {};
    lv_obj_t* count_dot_[kCountDots] = {};
    int count_shown_ = -1;
    int button_x_[kButtons] = {}, button_y_[kButtons] = {}, button_count_ = 0;
    int decor_x_[kDecor] = {}, decor_y_[kDecor] = {}, decor_turn_ = 0, shown_scenery_ = 0;
    Particle particles_[kParticles];
    int gravity_[kParticles] = {};
    bool active_ = false, suspended_ = false, dimmed_ = false, level_up_ = false;
    Menu menu_ = Menu::kMain;
    Scene scene_ = Scene::kNone;
    int scene_ms_ = 0, scene_total_ = 0, scene_step_ = 0, scene_x_ = 0;
    int score_ = 0, target_ms_ = 0, rep_ms_ = 0, star_x_ = 0, star_y_ = 0, rps_yours_ = 0, rps_mine_ = 0;
    int toast_ms_ = 0, hop_ms_ = 0, shake_head_ms_ = 0, mood_ms_ = 0;
    uint32_t t_ = 0, refresh_ms_ = 0, idle_ms_ = 0, seed_ = 4711;
    int base_rotation_ = 0, shown_tint_ = 0, touch_x_ = 233, touch_y_ = 170;
    std::string after_text_, find_text_;
    int find_ = -1;  // Waits to be shown
    lv_obj_t *found_ = nullptr, *gear_[BooPetItems::kSlots] = {};
    BooPetGear::Picture gear_picture_[BooPetItems::kSlots], thumbs_[BooPetItems::kSlots], found_picture_;
    int overhang_ = 0, gear_turn_ = 0, pal_x_ = 0, pal_y_ = 0;
};

#endif  // BOO_PET_VIEW_H
