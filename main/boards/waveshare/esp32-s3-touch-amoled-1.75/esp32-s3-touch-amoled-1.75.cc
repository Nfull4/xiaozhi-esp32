#include "wifi_board.h"
#include "display/lcd_display.h"
#include "esp_lcd_co5300.h"

#include "codecs/box_audio_codec.h"
#include "application.h"
#include "assets/lang_config.h"
#include "button.h"
#include "led/single_led.h"
#include "mcp_server.h"
#include "config.h"
#include "power_save_timer.h"
#include "axp2101.h"
#include "i2c_device.h"
#include "display/lvgl_display/lvgl_theme.h"

#include <esp_event.h>
#include <esp_flash.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_random.h>
#include <esp_sleep.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <esp_lcd_panel_vendor.h>
#include <algorithm>
#include <atomic>
#include <ctime>
#include <cstring>
#include <iterator>
#include <memory>
#include <mutex>
#include <string_view>
#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <driver/rtc_io.h>
#include "boo_alarm.h"
#include "boo_battery.h"
#include "boo_finger.h"
#include "boo_gesture.h"
#include "boo_pet_view.h"
#include "boo_figures.h"
#include "assets.h"
#include "boo_orientation.h"
#include "boo_remarks.h"
#include "boo_remote.h"
#include "boo_shake.h"
#include "boo_wake_mode.h"
#include <driver/spi_master.h>
#include "esp_io_expander_tca9554.h"
#include "settings.h"

#include <ssid_manager.h>
#include <wifi_manager.h>

#include <esp_lvgl_port.h>
#include <lvgl.h>

#define TAG "WaveshareEsp32s3TouchAMOLED1inch75"

class Pmic : public Axp2101 {
public:
    Pmic(i2c_master_bus_handle_t i2c_bus, uint8_t addr) : Axp2101(i2c_bus, addr) {
        WriteReg(0x22, 0b110); // PWRON > OFFLEVEL as POWEROFF Source enable
        WriteReg(0x27, 0x10);  // hold 4s to power off

        // Disable All DCs but DC1
        WriteReg(0x80, 0x01);
        // Disable All LDOs
        WriteReg(0x90, 0x00);
        WriteReg(0x91, 0x00);

        // Set DC1 to 3.3V
        WriteReg(0x82, (3300 - 1500) / 100);

        // Set ALDO1 to 3.3V
        WriteReg(0x92, (3300 - 500) / 100);

        // Enable ALDO1(MIC)
        WriteReg(0x90, 0x01);

        WriteReg(0x64, 0x02); // CV charger voltage setting to 4.1V

        WriteReg(0x61, 0x02); // set Main battery precharge current to 50mA
        WriteReg(0x62, 0x09); // set Main battery charger current to 300mA ( 0x08-200mA, 0x09-300mA, 0x0A-400mA )
        // Bit 4 enables charge termination. Without it the cell is held at 4.1V forever.
        WriteReg(0x63, 0x14); // stop charging once the current drops to 100mA

        // Battery display: make sure detection, voltage measurement and fuel gauge are on
        WriteReg(0x68, ReadReg(0x68) | 0x01); // battery detection
        WriteReg(0x30, ReadReg(0x30) | 0x01); // battery voltage ADC
        WriteReg(0x18, ReadReg(0x18) | 0x0A); // bit 3: fuel gauge, bit 1: cell charging
    }

    bool HasBattery() {
        TryReadReg(0x00, power_status_);
        return (power_status_ & 0x08) != 0;
    }

    bool HasUsbPower() {
        TryReadReg(0x00, power_status_);
        return (power_status_ & 0x20) != 0;
    }

    int GetBatteryMillivolts() {
        uint8_t high = 0;
        uint8_t low = 0;
        if (TryReadReg(0x34, high) && TryReadReg(0x35, low)) {
            battery_mv_ = ((high & 0x1F) << 8) | low;
        }
        return battery_mv_;
    }

    // The fuel gauge reports 0 until it has learned the cell. Estimate from the voltage then,
    // with the curve of a cell charged to 4.1 V.
    int GetLevel() {
        int level = GetBatteryLevel();
        if (level > 0 && level <= 100) {
            return level;
        }
        static constexpr struct {
            int mv;
            int percent;
        } kCurve[] = {{3300, 0},  {3500, 4},  {3650, 12}, {3730, 25},
                      {3790, 45}, {3870, 65}, {3980, 85}, {4080, 100}};
        const int mv = GetBatteryMillivolts();
        if (mv <= kCurve[0].mv) {
            return 0;
        }
        for (size_t i = 1; i < std::size(kCurve); i++) {
            if (mv < kCurve[i].mv) {
                const auto& a = kCurve[i - 1];
                const auto& b = kCurve[i];
                return a.percent + (mv - a.mv) * (b.percent - a.percent) / (b.mv - a.mv);
            }
        }
        return 100;
    }

private:
    uint8_t power_status_ = 0x08;
    int battery_mv_ = 0;
};

#define LCD_OPCODE_WRITE_CMD (0x02ULL)
#define LCD_OPCODE_READ_CMD (0x03ULL)
#define LCD_OPCODE_WRITE_COLOR (0x32ULL)

static const co5300_lcd_init_cmd_t vendor_specific_init[] = {
    // set display to qspi mode
    {0xFE, (uint8_t[]){0x20}, 1, 0},
    {0x19, (uint8_t[]){0x10}, 1, 0},
    {0x1C, (uint8_t[]){0xA0}, 1, 0},

    {0xFE, (uint8_t[]){0x00}, 1, 0},
    {0xC4, (uint8_t[]){0x80}, 1, 0},
    {0x3A, (uint8_t[]){0x55}, 1, 0},
    {0x35, (uint8_t[]){0x00}, 1, 0},
    {0x53, (uint8_t[]){0x20}, 1, 0},
    {0x51, (uint8_t[]){0xFF}, 1, 0},
    {0x63, (uint8_t[]){0xFF}, 1, 0},
    {0x2A, (uint8_t[]){0x00, 0x06, 0x01, 0xD7}, 4, 0},
    {0x2B, (uint8_t[]){0x00, 0x00, 0x01, 0xD1}, 4, 600},
    {0x11, NULL, 0, 600},
    {0x29, NULL, 0, 0},
};

// 在waveshare_amoled_1_75类之前添加新的显示类
class CustomLcdDisplay : public SpiLcdDisplay {
private:
    const LvglImage* shown_emotion_ = nullptr;
    BooGesture gesture_;
    BooBattery battery_;
    std::atomic<int> shown_battery_ = -1;  // level, plus 1000 while charging
    // Pet mode, everything under the display lock
    BooPet pet_;
    std::unique_ptr<BooPetView> pet_view_;
    BooFigurePicker picker_;
    std::function<void(int)> figure_chosen_;
    bool pet_self_ = false;  // The figure was changed here and the server does not know it yet
    lv_timer_t* pet_timer_ = nullptr;
    bool pet_dirty_ = false;
    bool pet_face_ = false;    // SetEmotion comes from the pet itself
    bool pet_paused_ = false;  // The screen is off
    std::atomic<bool> pet_training_{false};
    std::atomic<bool> pet_cross_{false};  // The figure on the pet screen gets angry when shaken
    int pet_left_figure_ = -1;  // Was shown before and is not saved yet
    bool pet_remind_ = true;   // Thought bubble on the normal screen
    std::string emotion_ = "neutral";  // What the normal screen wants to show
    std::string pet_text_;
    int64_t pet_saved_us_ = 0;
    int64_t pet_step_us_ = 0;
    int64_t pet_advanced_us_ = -60 * 1000000LL;
    int pet_slowest_ms_ = 0;  // Longest time between two pictures, for the status
    int pet_steps_ = 0;
    int use_mode_ = BooRemote::kBoth;
    int64_t pet_base_ = 0;  // Replaces the clock as long as nobody told the time
    float pet_average_ms_ = 0;

    // Pictures come in different sizes. Fill the space below the status line, never enlarge.
    void FitRobot() {
        constexpr int kSpace = 336;
        if (emoji_image_ == nullptr) {
            return;
        }
        const int size = std::max(lv_image_get_src_width(emoji_image_),
                                  lv_image_get_src_height(emoji_image_));
        lv_image_set_scale(emoji_image_, size > kSpace ? 256 * kSpace / size : 256);
    }

public:
    static void rounder_event_cb(lv_event_t* e) {
        lv_area_t* area = (lv_area_t* )lv_event_get_param(e);
        uint16_t x1 = area->x1;
        uint16_t x2 = area->x2;

        uint16_t y1 = area->y1;
        uint16_t y2 = area->y2;

        // round the start of coordinate down to the nearest 2M number
        area->x1 = (x1 >> 1) << 1;
        area->y1 = (y1 >> 1) << 1;
        // round the end of coordinate up to the nearest 2N+1 number
        area->x2 = ((x2 >> 1) << 1) + 1;
        area->y2 = ((y2 >> 1) << 1) + 1;
    }

    CustomLcdDisplay(esp_lcd_panel_io_handle_t io_handle,
                     esp_lcd_panel_handle_t panel_handle,
                     int width,
                     int height,
                     int offset_x,
                     int offset_y,
                     bool mirror_x,
                     bool mirror_y,
                     bool swap_xy)
        : SpiLcdDisplay(io_handle, panel_handle,
                        width, height, offset_x, offset_y, mirror_x, mirror_y, swap_xy, true) {
        // Note: UI customization should be done in SetupUI(), not in constructor
        // to ensure lvgl objects are created before accessing them
    }

    // Layout fuer das runde Display (466x466): alles liegt innerhalb des sichtbaren Kreises.
    // Oben schmale Symbolleiste, darunter der Status, unten eine undurchsichtige Sprechblase.
    void ApplyBubbleStyle() {
        if (bottom_bar_ == nullptr) {
            return;
        }
        const int bubble_w = 280;
        lv_obj_set_width(bottom_bar_, bubble_w);
        lv_obj_set_height(bottom_bar_, LV_SIZE_CONTENT);
        lv_obj_set_style_max_height(bottom_bar_, 176, 0);
        lv_obj_set_style_radius(bottom_bar_, 26, 0);
        lv_obj_set_style_bg_color(bottom_bar_, lv_color_hex(0x16202B), 0);
        lv_obj_set_style_bg_opa(bottom_bar_, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(bottom_bar_, 2, 0);
        lv_obj_set_style_border_color(bottom_bar_, lv_color_hex(0x3DA5F4), 0);
        lv_obj_set_style_border_opa(bottom_bar_, LV_OPA_COVER, 0);
        lv_obj_set_style_pad_left(bottom_bar_, 16, 0);
        lv_obj_set_style_pad_right(bottom_bar_, 16, 0);
        lv_obj_set_style_pad_top(bottom_bar_, 10, 0);
        lv_obj_set_style_pad_bottom(bottom_bar_, 10, 0);
        lv_obj_set_style_translate_y(bottom_bar_, -56, 0);
        if (chat_message_label_ != nullptr) {
            lv_obj_set_width(chat_message_label_, bubble_w - 36);
            lv_label_set_long_mode(chat_message_label_, LV_LABEL_LONG_WRAP);
            lv_obj_set_style_text_color(chat_message_label_, lv_color_white(), 0);
            lv_obj_set_style_text_align(chat_message_label_, LV_TEXT_ALIGN_CENTER, 0);
        }
    }

    // Lange Antworten laufen in der Sprechblase von selbst nach oben, passend zum Sprechtempo
    void StartBubbleScroll() {
        if (bottom_bar_ == nullptr || chat_message_label_ == nullptr) {
            return;
        }
        lv_anim_delete(bottom_bar_, nullptr);
        lv_obj_scroll_to_y(bottom_bar_, 0, LV_ANIM_OFF);
        lv_obj_update_layout(bottom_bar_);
        int32_t range = lv_obj_get_scroll_bottom(bottom_bar_);
        if (range <= 4) {
            return;
        }
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, bottom_bar_);
        lv_anim_set_exec_cb(&a, [](void* o, int32_t v) { lv_obj_scroll_to_y((lv_obj_t*)o, v, LV_ANIM_OFF); });
        lv_anim_set_values(&a, 0, range);
        // Sechs Zeilen sind sofort sichtbar: erst mitlesen lassen, dann im Sprechtempo schieben
        lv_anim_set_delay(&a, 3000);
        lv_anim_set_duration(&a, (uint32_t)(range * 1000 / 16 + 1));
        lv_anim_set_path_cb(&a, lv_anim_path_linear);
        lv_anim_start(&a);
    }

    void ApplyRoundLayout() {
        // Obere Leiste: nur WLAN- und Stumm-Symbol, schmal und mittig (Ecken sind abgeschnitten)
        if (top_bar_ != nullptr) {
            lv_obj_set_width(top_bar_, 180);
            lv_obj_set_flex_align(top_bar_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                                  LV_FLEX_ALIGN_CENTER);
            lv_obj_set_style_pad_column(top_bar_, 10, 0);
            lv_obj_set_style_bg_opa(top_bar_, LV_OPA_TRANSP, 0);
            lv_obj_set_style_pad_left(top_bar_, 8, 0);
            lv_obj_set_style_pad_right(top_bar_, 8, 0);
            lv_obj_set_style_pad_top(top_bar_, 16, 0);
            lv_obj_set_style_pad_bottom(top_bar_, 2, 0);
            lv_obj_align(top_bar_, LV_ALIGN_TOP_MID, 0, 0);
        }
        // Status-Text darunter, innerhalb der Kreisbreite
        if (status_bar_ != nullptr) {
            lv_obj_set_size(status_bar_, 300, 32);
            lv_obj_set_style_pad_all(status_bar_, 0, 0);
            lv_obj_align(status_bar_, LV_ALIGN_TOP_MID, 0, 52);
            if (status_label_ != nullptr) {
                lv_obj_set_width(status_label_, 270);
                lv_obj_align(status_label_, LV_ALIGN_CENTER, 0, 0);
            }
            if (notification_label_ != nullptr) {
                lv_obj_set_width(notification_label_, 270);
                lv_obj_align(notification_label_, LV_ALIGN_CENTER, 0, 0);
            }
        }
        // Warnung "Akku fast leer": schmaler, damit sie nicht an den runden Rand stoesst
        if (low_battery_popup_ != nullptr) {
            lv_obj_set_size(low_battery_popup_, 280, 72);
            lv_obj_align(low_battery_popup_, LV_ALIGN_BOTTOM_MID, 0, -64);
            lv_obj_set_style_radius(low_battery_popup_, 22, 0);
            if (low_battery_label_ != nullptr) {
                lv_obj_set_width(low_battery_label_, 244);
                lv_label_set_long_mode(low_battery_label_, LV_LABEL_LONG_WRAP);
                lv_obj_set_style_text_align(low_battery_label_, LV_TEXT_ALIGN_CENTER, 0);
                lv_obj_center(low_battery_label_);
            }
        }
    }

    virtual void SetTheme(Theme* theme) override {
        SpiLcdDisplay::SetTheme(theme);
        DisplayLockGuard lock(this);
        shown_emotion_ = nullptr;  // Das Theme kann andere Bilder mitbringen
        ApplyBubbleStyle();
        ApplyRoundLayout();
    }

    // Zustandswechsel setzen staendig dieselbe Emotion. Ohne diese Pruefung wird das GIF jedes
    // Mal neu geoeffnet und der Roboter springt sichtbar auf das erste Bild zurueck.
    virtual bool SetEmotion(const char* emotion) override {
        DisplayLockGuard lock(this);
        if (!pet_face_ && emotion != nullptr) {
            emotion_ = emotion;
            if (pet_view_ != nullptr && pet_view_->visible()) {
                return true;  // Shown when the pet mode ends
            }
        }
        auto theme = static_cast<LvglTheme*>(current_theme_);
        auto collection = theme != nullptr ? theme->emoji_collection() : nullptr;
        const LvglImage* image =
            collection != nullptr ? collection->GetEmojiImage(emotion) : nullptr;
        const bool running = gif_controller_ == nullptr || gif_controller_->IsPlaying();
        if (image != nullptr && image == shown_emotion_ && emotion_uses_image_ && running) {
            return true;
        }
        const bool shown = SpiLcdDisplay::SetEmotion(emotion);
        shown_emotion_ = (shown && emotion_uses_image_) ? image : nullptr;
        FitRobot();
        return shown;
    }

    // Nothing to draw while the screen is off
    void PauseMotion(bool pause) {
        DisplayLockGuard lock(this);
        pet_paused_ = pause;
        if (gif_controller_ == nullptr) {
            return;
        }
        if (pause) {
            gif_controller_->Pause();
        } else {
            gif_controller_->Resume();
        }
    }

    void SetBattery(int level, bool charging) {
        const int value = level + (charging ? 1000 : 0);
        if (shown_battery_.exchange(value) == value) {
            return;
        }
        DisplayLockGuard lock(this);
        battery_.Set(level, charging);
    }

    // display_ccw: whole picture in quarter steps; extra_ccw: robot only, -45, 0 or 45 degrees
    void SetOrientation(int display_ccw, int extra_ccw) {
        DisplayLockGuard lock(this);
        static constexpr lv_display_rotation_t kRotations[] = {
            LV_DISPLAY_ROTATION_0, LV_DISPLAY_ROTATION_90, LV_DISPLAY_ROTATION_180,
            LV_DISPLAY_ROTATION_270};
        const lv_display_rotation_t rotation = kRotations[(display_ccw / 90) & 3];
        if (lv_display_get_rotation(display_) != rotation) {
            lv_display_set_rotation(display_, rotation);
        }
        // LVGL turns images clockwise for positive values, in tenths of a degree
        gesture_.SetBaseRotation(-extra_ccw * 10);
        if (pet_view_ != nullptr) {
            pet_view_->SetBaseRotation(-extra_ccw * 10);
        }
    }

    // A touch reads the panel, which does not turn with the picture
    void PanelToPicture(int& x, int& y) {
        DisplayLockGuard lock(this);
        const int px = x;
        const int py = y;
        switch (lv_display_get_rotation(display_)) {
            case LV_DISPLAY_ROTATION_90: x = DISPLAY_WIDTH - 1 - py; y = px; break;
            case LV_DISPLAY_ROTATION_180: x = DISPLAY_WIDTH - 1 - px; y = DISPLAY_HEIGHT - 1 - py; break;
            case LV_DISPLAY_ROTATION_270: x = py; y = DISPLAY_HEIGHT - 1 - px; break;
            default: break;
        }
    }

    // ---------------------------------------------------------------- pet mode
    bool PetVisible() {
        DisplayLockGuard lock(this);
        return pet_view_ != nullptr && pet_view_->visible();
    }

    // Main task. Assistant only: no pet, and it does not get hungry meanwhile. Pet only: it
    // is always there.
    void SetUseMode(int mode) {
        DisplayLockGuard lock(this);
        if (pet_view_ == nullptr) {
            return;
        }
        AdvancePet();  // With the rules that applied so far
        use_mode_ = mode;
        pet_dirty_ = true;
        ShowPet(mode == BooRemote::kPetOnly);
    }

    void ShowPet(bool on) {
        DisplayLockGuard lock(this);
        if (pet_view_ == nullptr) {
            return;
        }
        if (on ? use_mode_ == BooRemote::kAssistantOnly : use_mode_ == BooRemote::kPetOnly) {
            return;
        }
        const bool idle = Application::GetInstance().GetDeviceState() == kDeviceStateIdle;
        if (on && idle) {
            SetChatMessage("system", "");  // An old message would keep the pet away
        }
        if (pet_view_->active() == on) {
            return;
        }
        AdvancePet();
        if (on) {
            gesture_.Stop();
        }
        pet_view_->SetActive(on);
        pet_steps_ = 0;
        pet_average_ms_ = 0;
        if (on && !idle) {
            pet_view_->Suspend(true);  // Comes as soon as the conversation is over
        }
        pet_slowest_ms_ = 0;
        pet_step_us_ = 0;
        ArrangePet();
    }

    // The Wi-Fi symbol is small and at the very top, so everything around it counts, except the
    // battery beside it
    bool OnNetworkIcon(int x, int y) {
        DisplayLockGuard lock(this);
        if (top_bar_ == nullptr || network_label_ == nullptr || lv_obj_has_flag(top_bar_, LV_OBJ_FLAG_HIDDEN)) {
            return false;
        }
        lv_area_t a;
        lv_obj_get_coords(network_label_, &a);
        return x >= a.x1 - 45 && x <= a.x2 + 12 && y <= a.y2 + 26;
    }

    void PetBars(bool on) {
        DisplayLockGuard lock(this);
        if (pet_view_ != nullptr && pet_view_->visible() && !pet_view_->playing() && pet_view_->bars() != on) {
            pet_view_->SetBars(on);
            pet_dirty_ = true;
            ShowTopBar();
        }
    }

    void PetTap(int x, int y) {
        DisplayLockGuard lock(this);
        if (pet_view_ != nullptr) {
            pet_view_->OnTap(x, y);
        }
    }

    void PetSay(const char* text, int ms) {
        DisplayLockGuard lock(this);
        if (pet_view_ != nullptr) {
            pet_view_->Say(text, ms);
        }
    }

    int pet_average_ms() const { return static_cast<int>(pet_average_ms_); }

    bool pet_training() const { return pet_training_; }
    bool pet_cross() const { return pet_cross_; }

    bool PetShake() {
        DisplayLockGuard lock(this);
        return pet_view_ != nullptr && pet_view_->OnShake();
    }

    // Care from the phone app or by voice. Returns what the figure says.
    std::string PetCare(const std::string& action, bool show) {
        DisplayLockGuard lock(this);
        if (pet_view_ == nullptr) {
            return "";
        }
        if (use_mode_ == BooRemote::kAssistantOnly) {
            return pet_text_ = "Mein Tamagotchi-Modus ist gerade aus.";
        }
        AdvancePet();
        if (show) {
            ShowPet(true);
            if (pet_view_->playing()) {
                return pet_text_ = "Moment, ich spiele gerade!";
            }
        }
        BooPet::Result r;
        int icon = BooPetIcons::kApfel;
        // In the order of BooPet::Food and BooPet::Drink
        static constexpr const char* kFoods[] = {"apfel", "nudeln", "kuchen", "karotte", "pizza", "burger"};
        static constexpr const char* kDrinks[] = {"wasser", "saft", "kakao", "kaffee", "energy", "bier"};
        const auto index = [&action](const auto& names) {
            const auto found = std::find(std::begin(names), std::end(names), action);
            return found == std::end(names) ? -1 : static_cast<int>(found - std::begin(names));
        };
        if (const int food = index(kFoods); food >= 0) {
            icon = BooPetView::IconOf(static_cast<BooPet::Food>(food));
            r = pet_.Feed(static_cast<BooPet::Food>(food));
        } else if (const int drink = index(kDrinks); drink >= 0) {
            icon = BooPetView::IconOf(static_cast<BooPet::Drink>(drink));
            r = pet_.DrinkUp(static_cast<BooPet::Drink>(drink));
        } else if (action == "klo" || action == "klein" || action == "gross") {
            const bool small = action == "klein" || (action == "klo" && pet_.state().bladder >= pet_.state().toilet);
            pet_view_->SetSmall(small);
            r = pet_.Toilet(small ? BooPet::kSmall : BooPet::kBig);
        } else if (action == "waschen") {
            r = pet_.Wash();
        } else if (action == "medizin") {
            r = pet_.Medicine();
        } else if (action == "streicheln") {
            r = pet_.Stroke();
        } else if (action == "schlafen") {
            r = pet_.ToggleSleep();
        } else if (action == "sterne" || action == "training" || action == "ball" || action == "merken") {
            r = pet_.MayPlay();
            if (r.ok()) {
                if (!pet_view_->visible()) {
                    return pet_text_ = "Wisch auf meinem Bildschirm nach rechts, dann spielen wir.";
                }
                if (pet_view_->busy()) {
                    return pet_text_ = "Moment, ich bin gleich so weit.";
                }
                if (action == "ball" || action == "merken") {
                    action == "ball" ? pet_view_->StartBall() : pet_view_->StartMemory();
                    return pet_text_ = action == "ball" ? "Los, halt den Ball auf meinem Bildschirm oben!"
                                                        : "Pass gut auf, was auf meinem Bildschirm leuchtet!";
                }
                action == "sterne" ? pet_view_->StartStars() : pet_view_->StartTraining();
                return pet_text_ = action == "sterne" ? "Los, fang die Sterne auf meinem Bildschirm!"
                                                      : "Los, tipp oder schüttle mich!";
            }
        } else {
            return "";
        }
        pet_text_ = r.text;
        if (r.found >= 0) {
            pet_text_ += " " + r.found_text;
        }
        pet_view_->Do(r, icon);
        pet_dirty_ = true;
        return pet_text_;
    }

    void ChangePet(const BooRemote::PetCommand& command) {
        DisplayLockGuard lock(this);
        if (command.wear >= 0 && pet_.ToggleWear(command.wear) && pet_view_ != nullptr) {
            pet_view_->GearChanged();
        }
        if (command.restart) {
            pet_.Restart(PetNow());
            pet_text_ = "Hallo, da bin ich!";
            if (pet_view_ != nullptr) {
                pet_view_->GearChanged();
            }
        }
        if (command.scene >= 0) {
            pet_.SetScene(command.scene);
        }
        if (command.sound >= 0) {
            pet_.SetSound(command.sound != 0);
        }
        if (command.remind >= 0) {
            pet_remind_ = command.remind != 0;
        }
        if (command.bars >= 0 && pet_view_ != nullptr) {
            pet_view_->SetBars(command.bars != 0);
            ShowTopBar();
        }
        if (command.sky >= 0 && pet_view_ != nullptr) {
            pet_view_->SetSky(command.sky != 0);
        }
        if (pet_view_ != nullptr) {
            pet_view_->SceneryChanged();
        }
        pet_dirty_ = true;
    }

    int PetFigure() {
        DisplayLockGuard lock(this);
        return pet_.figure();
    }

    // ---------------------------------------------------------------- choosing a figure
    void OnFigureChosen(std::function<void(int)> chosen) { figure_chosen_ = std::move(chosen); }
    bool PickerVisible() {
        DisplayLockGuard lock(this);
        return picker_.visible();
    }
    bool MayPick() {
        DisplayLockGuard lock(this);
        return pet_view_ != nullptr && !picker_.visible() && !(pet_view_->visible() && pet_view_->playing());
    }
    // spare: whose pictures are in the other half of the memory
    void OpenPicker(const std::string& spare, bool online) {
        DisplayLockGuard lock(this);
        picker_.Open(pet_.figure(), online, [this, spare](int figure) {
            return BooFigurePicker::Info{pet_.FigureLevel(figure), spare == BooPet::kFigureIds[figure]};
        });
    }
    void ClosePicker() {
        DisplayLockGuard lock(this);
        picker_.Close();
    }
    void PickerTouch(bool swipe, bool left, int x, int y) {
        DisplayLockGuard lock(this);
        if (picker_.visible()) {
            swipe ? picker_.OnSwipe(left) : picker_.OnTap(x, y);
        }
    }

    // Main task: another figure with its own level and things. Saved at once, because it comes
    // together with the restart that loads its pictures.
    // self: chosen on the device, the server has to learn it
    void SetPetFigure(const std::string& id, bool self = false) {
        {
            DisplayLockGuard lock(this);
            const int before = pet_.figure();
            if (pet_view_ == nullptr) {
                return;
            }
            const bool changed = pet_.SetFigure(BooPet::FigureIndex(id));
            if (!changed && (pet_self_ == self || BooPet::FigureIndex(id) != before)) {
                return;
            }
            pet_self_ = self;
            ESP_LOGI(TAG, "Pet figure %s, level %d", id.c_str(), pet_.level());
            pet_left_figure_ = changed ? before : -1;
            pet_view_->GearChanged();
            pet_view_->SceneryChanged();
        }
        SavePet();
    }

    std::string PetJson() {
        DisplayLockGuard lock(this);
        AdvancePet();
        std::string json = pet_.Json(PetNow());
        json += ",\"offen\":" + std::string(pet_view_ != nullptr && pet_view_->active() ? "true" : "false") +
                ",\"erinnern\":" + (pet_remind_ ? "true" : "false") +
                ",\"selbst\":" + (pet_self_ ? "true" : "false") + ",\"himmel\":" + (pet_view_ == nullptr || pet_view_->sky() ? "true" : "false") +
                ",\"leiste\":" + (pet_view_ == nullptr || pet_view_->bars() ? "true" : "false") +
                ",\"takt_ms\":" + std::to_string(static_cast<int>(pet_average_ms_)) + ",\"bild_ms\":" + std::to_string(pet_slowest_ms_) + ",\"antwort\":\"" + pet_text_ + "\"}";
        return json;
    }

    // Main task only, writes to the settings memory
    void SavePet() {
        std::string state, left;
        bool remind = true, bars = true, sky = true, self = false;
        int figure = -1, left_figure = -1;
        {
            DisplayLockGuard lock(this);
            if (pet_view_ == nullptr || (pet_.state().last == 0 && pet_.figure() < 0)) {
                return;
            }
            state = pet_.Save();
            figure = pet_.figure();
            bars = pet_view_->bars();
            sky = pet_view_->sky();
            self = pet_self_;
            left_figure = pet_left_figure_;
            pet_left_figure_ = -1;
            if (left_figure >= 0) {
                left = pet_.SaveFigure(left_figure);
            }
            remind = pet_remind_;
            pet_dirty_ = false;
            pet_saved_us_ = esp_timer_get_time();
        }
        Settings settings("pet", true);
        if (left_figure >= 0) {  // First, so that nothing is lost if the power fails now
            settings.SetString("fig" + std::to_string(left_figure), left);
        }
        const size_t things = std::min(state.find('|'), state.size());
        settings.SetString("state", state.substr(0, things));
        settings.SetString("things", state.substr(things));
        settings.SetInt("figure", figure);
        settings.SetInt("remind", remind ? 1 : 0);
        settings.SetInt("bars", bars ? 1 : 0);
        settings.SetInt("sky", sky ? 1 : 0);
        settings.SetInt("self", self ? 1 : 0);
    }

    void PlayGesture(BooGesture::Kind kind) {
        DisplayLockGuard lock(this);
        gesture_.Play(kind);
    }

    bool HasFace(const char* emotion) {
        DisplayLockGuard lock(this);
        auto theme = static_cast<LvglTheme*>(current_theme_);
        auto collection = theme != nullptr ? theme->emoji_collection() : nullptr;
        return collection != nullptr && collection->GetEmojiImage(emotion) != nullptr;
    }

    // Notifications are drawn in the theme's text colour (set again every time, because a red
    // one may have been shown before), the unknown finger in red
    using SpiLcdDisplay::ShowNotification;
    virtual void ShowNotification(const char* notification, int duration_ms) override {
        ShowNotificationIn(notification, duration_ms, false);
    }

    void ShowRedNotification(const std::string& text, int duration_ms) {
        ShowNotificationIn(text.c_str(), duration_ms, true);
    }

    void ShowNotificationIn(const char* notification, int duration_ms, bool red) {
        {
            DisplayLockGuard lock(this);
            auto theme = static_cast<LvglTheme*>(current_theme_);
            if (notification_label_ != nullptr) {
                if (red) {
                    lv_obj_set_style_text_color(notification_label_, lv_color_hex(0xFF4040), 0);
                } else if (theme != nullptr) {
                    lv_obj_set_style_text_color(notification_label_, theme->text_color(), 0);
                }
            }
            if (pet_view_ != nullptr) {
                pet_view_->Say(notification, duration_ms);  // The status line is hidden there
            }
        }
        SpiLcdDisplay::ShowNotification(notification, duration_ms);
    }

    virtual void SetPowerSaveMode(bool on) override {
        SpiLcdDisplay::SetPowerSaveMode(on);
        DisplayLockGuard lock(this);
        if (pet_view_ != nullptr) {
            pet_view_->SetDimmed(on);
        }
    }

    virtual void SetChatMessage(const char* role, const char* content) override {
        SpiLcdDisplay::SetChatMessage(role, content);
        DisplayLockGuard lock(this);
        StartBubbleScroll();
    }

    virtual void SetupUI() override {
        // Call parent SetupUI() first to create all lvgl objects
        SpiLcdDisplay::SetupUI();

        DisplayLockGuard lock(this);
        ApplyBubbleStyle();
        ApplyRoundLayout();
        // Der Roboter steht unter der Statuszeile, die Sprechblase darf seine Beine verdecken
        if (emoji_box_ != nullptr) {
            lv_obj_set_style_translate_y(emoji_box_, BooGesture::kBoxY, 0);
            // A turned robot is wider than its box
            lv_obj_add_flag(emoji_box_, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
        }
        // Akku mit Prozentzahl direkt neben dem WLAN-Symbol, statt des einfachen Symbols
        if (battery_label_ != nullptr && top_bar_ != nullptr) {
            lv_obj_add_flag(battery_label_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_to_index(battery_.Create(top_bar_), 1);
        }
        if (emoji_box_ != nullptr && emoji_image_ != nullptr) {
            gesture_.Create(lv_screen_active(), emoji_box_, emoji_image_);
            CreatePet();
        }
        lv_display_add_event_cb(display_, rounder_event_cb, LV_EVENT_INVALIDATE_AREA, NULL);
    }

private:
    static constexpr int kPetSlowMs = 1000;
    static constexpr int kPetFastMs = 60;

    void CreatePet() {
        bool bars = true, sky = true;
        {
            Settings settings("pet", false);
            // The things have their own key, so that an older version still understands the rest
            const std::string state = settings.GetString("state") + settings.GetString("things");
            if (!state.empty() && !pet_.Load(state)) {
                ESP_LOGW(TAG, "The pet's state is damaged, starting anew");
            }
            for (int i = 0; i < BooPet::kFigures; i++) {
                pet_.LoadFigure(i, settings.GetString("fig" + std::to_string(i)));
            }
            pet_.KnowFigure(settings.GetInt("figure", -1));
            pet_remind_ = settings.GetInt("remind", 1) != 0;
            bars = settings.GetInt("bars", 1) != 0;
            sky = settings.GetInt("sky", 1) != 0;
            pet_self_ = settings.GetInt("self", 0) != 0;
        }
        pet_.Seed(esp_random());
        use_mode_ = BooRemote::StoredUseMode();
        BooPetView::Callbacks callbacks;
        callbacks.sound = [](BooPetView::Sound sound) {
            const std::string_view* sounds[] = {&Lang::Sounds::OGG_PET_TAP, &Lang::Sounds::OGG_PET_HAPPY,
                                                &Lang::Sounds::OGG_PET_EAT, &Lang::Sounds::OGG_PET_SAD,
                                                &Lang::Sounds::OGG_PET_LEVEL, &Lang::Sounds::OGG_PET_GROWL,
                                                &Lang::Sounds::OGG_PET_SNORT, &Lang::Sounds::OGG_PET_GRUMBLE,
                                                &Lang::Sounds::OGG_PET_SHOUT};
            const std::string_view data = *sounds[static_cast<int>(sound)];
            Application::GetInstance().Schedule([data]() {
                auto& app = Application::GetInstance();
                if (app.GetDeviceState() == kDeviceStateIdle) {
                    app.PlaySound(data);
                }
            });
        };
        callbacks.changed = [this]() { pet_dirty_ = true; };
        callbacks.sky = [this](bool behind) {
            LvglGif::SetKeyOut(behind);
            if (gif_controller_) {
                gif_controller_->KeyOut();
            }
        };
        callbacks.face = [this](const char* face) {
            pet_face_ = true;
            SetEmotion(face);
            pet_face_ = false;
        };
        pet_view_ = std::make_unique<BooPetView>(pet_, std::move(callbacks));
        pet_view_->Create(lv_screen_active(), emoji_box_, emoji_image_);
        picker_.Create(lv_screen_active(), [this](int figure) {
            if (figure_chosen_) figure_chosen_(figure);
        });
        pet_view_->SetBars(bars);
        pet_view_->SetSky(sky);
        if (use_mode_ == BooRemote::kPetOnly) {
            pet_view_->SetActive(true);
            pet_view_->Suspend(true);  // Comes as soon as the start is over
        }
        pet_timer_ = lv_timer_create(
            [](lv_timer_t* timer) {
                static_cast<CustomLcdDisplay*>(lv_timer_get_user_data(timer))->PetTick();
            },
            kPetSlowMs, this);
    }

    // Battery and Wi-Fi disappear together with the pet's own bars, on its screen only
    void ShowTopBar() {
        if (top_bar_ != nullptr) {
            pet_view_->visible() && !pet_view_->bars() ? lv_obj_add_flag(top_bar_, LV_OBJ_FLAG_HIDDEN)
                                                       : lv_obj_remove_flag(top_bar_, LV_OBJ_FLAG_HIDDEN);
        }
    }

    // The status line belongs to the normal screen
    void ArrangePet() {
        const bool visible = pet_view_->visible();
        ShowTopBar();
        if (status_bar_ != nullptr) {
            visible ? lv_obj_add_flag(status_bar_, LV_OBJ_FLAG_HIDDEN)
                    : lv_obj_remove_flag(status_bar_, LV_OBJ_FLAG_HIDDEN);
        }
        if (visible) {
            if (low_battery_popup_ != nullptr) {
                lv_obj_move_foreground(low_battery_popup_);
            }
        } else {
            lv_obj_set_style_translate_y(emoji_box_, BooGesture::kBoxY, 0);
            const std::string emotion = emotion_;
            SetEmotion(emotion.c_str());
        }
        lv_timer_set_period(pet_timer_, visible ? kPetFastMs : kPetSlowMs);
    }

    // The time comes from the server. Without it the pet lives on from its last known moment.
    int64_t PetNow() {
        const int64_t now = time(nullptr);
        if (now >= BooPet::kValidClock) {
            return now;
        }
        if (pet_base_ == 0 && pet_.state().last == 0 && !Application::GetInstance().IsOffline()) {
            return now;  // A new pet waits for the right time, it comes in a moment
        }
        const int64_t uptime = esp_timer_get_time() / 1000000;
        if (pet_base_ == 0) {
            constexpr int64_t kNeverHeard = 1797900000;  // December 2026
            pet_base_ = (pet_.state().last > 0 ? pet_.state().last : kNeverHeard) - uptime;
        }
        return pet_base_ + uptime;
    }

    void AdvancePet() {
        pet_advanced_us_ = esp_timer_get_time();
        use_mode_ == BooRemote::kAssistantOnly ? pet_.Pause(PetNow()) : pet_.Advance(PetNow());
    }

    // LVGL task, the lock is held
    void PetTick() {
        const int64_t now = esp_timer_get_time();
        if (now - pet_advanced_us_ >= 30 * 1000000LL) {
            AdvancePet();
        }
        // Every change soon, otherwise now and then because of the time that passes
        const int64_t since_save = now - pet_saved_us_;
        if ((pet_dirty_ && since_save > 20 * 1000000LL) || since_save > 900 * 1000000LL) {
            pet_saved_us_ = now;
            Application::GetInstance().Schedule([this]() { SavePet(); });
        }
        if (pet_paused_) {
            pet_step_us_ = 0;
            return;
        }
        const bool idle = Application::GetInstance().GetDeviceState() == kDeviceStateIdle;
        if (!idle && picker_.visible()) {
            picker_.Close();  // A conversation or a reminder needs the screen
        }
        // A reminder that could only be shown as text stays readable
        const bool text = bottom_bar_ != nullptr && !lv_obj_has_flag(bottom_bar_, LV_OBJ_FLAG_HIDDEN);
        // Found a network while playing: the start with the server runs behind the pet
        const bool joining = Application::GetInstance().GetDeviceState() == kDeviceStateActivating;
        const bool free = (idle || (joining && pet_view_->visible())) && !text;
        pet_training_ = pet_view_->training();
        pet_cross_ = pet_view_->visible() && pet_.figure() == BooPet::kAngry;
        if (pet_view_->active() && pet_view_->visible() != free) {
            if (free) {
                gesture_.Stop();  // Both would move the figure
            }
            pet_view_->Suspend(!free);
            ArrangePet();
        }
        pet_view_->ShowBadge(idle && pet_remind_ && use_mode_ != BooRemote::kAssistantOnly);
        if (!pet_view_->visible()) {
            pet_step_us_ = 0;
            return;
        }
        const int ms = pet_step_us_ == 0 ? kPetFastMs : static_cast<int>((now - pet_step_us_) / 1000);
        if (++pet_steps_ > 30) {  // Opening takes longer, that is not the pace
            pet_slowest_ms_ = std::max(pet_slowest_ms_, ms);
            pet_average_ms_ = pet_average_ms_ == 0 ? ms : pet_average_ms_ + (ms - pet_average_ms_) * 0.05f;
        }
        pet_step_us_ = now;
        pet_view_->Tick(std::clamp(ms, 1, 250));
    }
};

class CustomBacklight : public Backlight {
public:
    CustomBacklight(esp_lcd_panel_io_handle_t panel_io) : Backlight(), panel_io_(panel_io) {}

protected:
    esp_lcd_panel_io_handle_t panel_io_;

    virtual void SetBrightnessImpl(uint8_t brightness) override {
        auto display = Board::GetInstance().GetDisplay();
        DisplayLockGuard lock(display);
        uint8_t data[1] = {((uint8_t)((255*  brightness) / 100))};
        int lcd_cmd = 0x51;
        lcd_cmd &= 0xff;
        lcd_cmd <<= 8;
        lcd_cmd |= LCD_OPCODE_WRITE_CMD << 24;
        esp_lcd_panel_io_tx_param(panel_io_, lcd_cmd, &data, sizeof(data));
    }
};

// The codec shares one I2S port for speaker and microphones. While the microphones run (wake
// word), AudioService keeps the speaker side open, because the I2S clocks must keep running.
// The amplifier does not have to: it is switched off after a pause and on again with the next
// sound. The DAC and the clocks stay as they are.
class BooAudioCodec : public BoxAudioCodec {
public:
    using BoxAudioCodec::BoxAudioCodec;

    void StartAmplifierTimer() {
        esp_timer_create_args_t args = {};
        args.callback = [](void* arg) { static_cast<BooAudioCodec*>(arg)->CheckAmplifier(); };
        args.arg = this;
        args.name = "boo_pa";
        args.skip_unhandled_events = true;
        if (esp_timer_create(&args, &timer_) == ESP_OK) {
            esp_timer_start_periodic(timer_, 1000000);
        }
    }

    virtual void EnableOutput(bool enable) override {
        std::lock_guard<std::mutex> lock(pa_mutex_);
        BoxAudioCodec::EnableOutput(enable);  // Opening switches the amplifier on, closing off
        if (enable) {
            gpio_set_level(AUDIO_CODEC_PA_PIN, 1);  // Also if it was open already: flag and pin agree
        }
        pa_off_ = false;  // Closed: the codec has switched it off, output_enabled_ says so
        last_output_us_ = esp_timer_get_time();
    }

    virtual void OutputData(std::vector<int16_t>& data) override {
        if (WakeAmplifier()) {
            vTaskDelay(pdMS_TO_TICKS(30));  // Let the amplifier start, without holding the lock
        }
        BoxAudioCodec::OutputData(data);
    }

    // Before sound is expected (a conversation, a notification): no start delay later.
    // Returns true if the amplifier was off.
    bool WakeAmplifier() {
        std::lock_guard<std::mutex> lock(pa_mutex_);
        last_output_us_ = esp_timer_get_time();
        if (!pa_off_ || !output_enabled_) {
            return false;
        }
        gpio_set_level(AUDIO_CODEC_PA_PIN, 1);
        pa_off_ = false;
        return true;
    }

    bool amplifier_on() const { return output_enabled_ && !pa_off_; }

private:
    static constexpr int64_t kIdleUs = 10 * 1000000LL;
    std::mutex pa_mutex_;
    std::atomic<bool> pa_off_ = false;  // Read without the lock by the status
    int64_t last_output_us_ = 0;
    esp_timer_handle_t timer_ = nullptr;

    // esp_timer task: never wait for the lock, the next tick tries again
    void CheckAmplifier() {
        std::unique_lock<std::mutex> lock(pa_mutex_, std::try_to_lock);
        if (!lock.owns_lock()) {
            return;
        }
        // Only in idle: in a conversation or a notification the next sentence comes soon
        if (Application::GetInstance().GetDeviceState() != kDeviceStateIdle) {
            last_output_us_ = esp_timer_get_time();
            return;
        }
        if (output_enabled_ && !pa_off_ && esp_timer_get_time() - last_output_us_ > kIdleUs) {
            gpio_set_level(AUDIO_CODEC_PA_PIN, 0);
            pa_off_ = true;
        }
    }
};

class WaveshareEsp32s3TouchAMOLED1inch75 : public WifiBoard {
private:
    i2c_master_bus_handle_t i2c_bus_;
    Pmic* pmic_ = nullptr;
    Button boot_button_;
    CustomLcdDisplay* display_ = nullptr;
    CustomBacklight* backlight_;
    esp_lcd_panel_handle_t panel_ = nullptr;
    esp_lcd_panel_io_handle_t panel_io_ = nullptr;
    int64_t panel_sleep_us_ = 0;
    // Wake word: mode from NVS, whether it may run now (main task)
    std::atomic<int> wake_mode_ = BooWakeMode::kAlways;
    bool wake_allowed_ = true;
    std::atomic<int> usb_power_ = -1;  // -1: not read yet
    esp_io_expander_handle_t io_expander = NULL;
    PowerSaveTimer* power_save_timer_;
    int64_t last_tap_ms_ = 0;
    i2c_master_dev_handle_t touch_device_ = nullptr;
    std::atomic<uint32_t> touch_interrupts_ = 0;
    std::atomic<uint32_t> touch_taps_ = 0;
    std::atomic<uint32_t> touch_failures_ = 0;
    TaskHandle_t touch_task_ = nullptr;
    std::atomic<int> last_touch_x_ = -1;  // In the picture, for the status
    std::atomic<int> last_touch_y_ = -1;
    std::atomic<int> last_touch_dx_ = 0;
    // Orientation from the QMI8658 motion sensor
    i2c_master_dev_handle_t imu_device_ = nullptr;
    std::atomic<int> orient_mode_ = BooOrientation::kOff;
    std::atomic<int> orient_offset_ = 0;
    std::atomic<int> orient_direction_ = 1;
    std::atomic<int> orient_raw_ = -1;   // last measured angle, -1 while lying flat or unknown
    std::atomic<int> orient_shown_ = 0;  // what the display and robot show together
    std::atomic<bool> orient_recheck_ = false;
    std::atomic<bool> shake_enabled_ = true;
    std::atomic<uint32_t> shake_count_ = 0;
    BooRemarks remarks_;  // Main task only
    // What the BOOT button does
    enum BootMode { kBootTalk = 0, kBootSleep = 1, kBootScreen = 2 };
    std::atomic<int> boot_mode_ = kBootSleep;
    std::atomic<bool> screen_off_ = false;
    esp_timer_handle_t rest_timer_ = nullptr;
    int last_discharging_ = -1;  // -1: noch nicht gelesen
    esp_timer_handle_t offline_timer_ = nullptr;
    int offline_checks_ = 0;
    std::atomic<int> use_mode_{BooRemote::kBoth};
    esp_timer_handle_t network_timer_ = nullptr;
    bool offline_test_ = false;
    bool searching_ = false;
    bool pet_opened_ = false;           // By the device, not by hand
    bool icon_asked_ = false;           // The symbol was tapped, so say how the search ended
    bool network_rests_ = false;        // Pet only: switched off to save power
    int64_t network_until_us_ = 300 * 1000000LL;
    int search_ticks_ = 0;
    int search_change_ = 0;
    int64_t setup_offer_until_us_ = 0;  // Another tap enters the Wi-Fi setup
    int64_t asked_until_us_ = 0;
    int64_t offline_since_us_ = 0;
    int offline_count_ = 0;             // For the status: how the last time without network was
    int offline_seconds_ = 0;
    int offline_pet_ms_ = 0;
    bool offline_pet_ = false;
    // Fingerprint: report to the server once the network is there (also after deep sleep)
    esp_timer_handle_t finger_timer_ = nullptr;
    bool finger_pending_ = false;  // Main task
    int finger_id_ = -1;
    bool finger_ok_ = false;
    int finger_tries_ = 0;
    int finger_taps_ = 0;
    int64_t finger_tap_us_ = 0;

    void InitializePowerSaveTimer() {
        power_save_timer_ = new PowerSaveTimer(-1, 60, 300);
        power_save_timer_->OnEnterSleepMode([this]() {
            GetDisplay()->SetPowerSaveMode(true);
            GetBacklight()->SetBrightness(std::min<int>(10, GetBacklight()->brightness())); });
        power_save_timer_->OnExitSleepMode([this]() {
            GetDisplay()->SetPowerSaveMode(false);
            GetBacklight()->RestoreBrightness(); });
        power_save_timer_->OnShutdownRequest([this]() { RequestPowerDown(); });
        power_save_timer_->SetEnabled(true);
    }

    void RequestPowerDown() {
        Application::GetInstance().Schedule([this]() { PowerDown(); });
    }

    // Switch off, but come back in time for the next reminder. Main task.
    void PowerDown() {
        constexpr int64_t kStayAwakeSeconds = 120;
        constexpr int64_t kStartSeconds = 45;  // Start, Wi-Fi and server answer
        constexpr int kMinBatteryPercent = 8;
        const int64_t seconds = BooAlarm::SecondsToNext();
        if (seconds <= kStayAwakeSeconds || BooFinger::Busy() || finger_pending_) {
            power_save_timer_->WakeUp();  // Rearms the request
            return;
        }
        if (seconds > 14 * 86400 || pmic_->GetLevel() < kMinBatteryPercent) {
            display_->SavePet();
            pmic_->PowerOff();
            return;
        }
        // The sleep clock is inaccurate, so wake up early. If that is much too early, the device
        // simply goes back to sleep after the usual time.
        const int64_t early = kStartSeconds + std::min<int64_t>(seconds / 50, 1200);
        DeepSleep(std::max<int64_t>(seconds - early, 30));
    }

    [[noreturn]] void DeepSleep(int64_t seconds) {
        ESP_LOGI(TAG, "Sleeping for %lld s until the next reminder", seconds);
        // Never stay stuck half switched off: start again if the sleep is not reached
        esp_timer_create_args_t args = {};
        args.callback = [](void*) { esp_restart(); };
        args.name = "sleep_guard";
        esp_timer_handle_t guard = nullptr;  // seconds 0: only a button wakes the device
        if (esp_timer_create(&args, &guard) == ESP_OK) {
            esp_timer_start_once(guard, 10 * 1000000ULL);
        }
        display_->SavePet();
        BooAlarm::SaveSleepStage(1);
        auto codec = GetAudioCodec();
        codec->EnableInput(false);
        codec->EnableOutput(false);
        BooAlarm::SaveSleepStage(2);
        esp_wifi_stop();
        BooAlarm::SaveSleepStage(3);
        PowerDownImu();
        DisplayLockGuard lock(display_);
        esp_lcd_panel_disp_on_off(panel_, false);
        PanelCommand(0x10);  // Sleep in: the panel draws almost nothing until the next start
        vTaskDelay(pdMS_TO_TICKS(10));
        // The LDO of the audio chips stays on: they share the I2C bus with the power chip and
        // would block it without supply, so that the next start could not reach the power chip.
        gpio_set_level(PIN_NUM_TOUCH_RST, 0);
        gpio_hold_en(PIN_NUM_TOUCH_RST);

        if (seconds > 0) {
            ESP_ERROR_CHECK(esp_sleep_enable_timer_wakeup(seconds * 1000000ULL));
        }
        rtc_gpio_pullup_en(BOOT_BUTTON_GPIO);
        rtc_gpio_pulldown_dis(BOOT_BUTTON_GPIO);
        esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
        esp_sleep_enable_ext0_wakeup(BOOT_BUTTON_GPIO, 0);
#if CONFIG_BOARD_TYPE_WAVESHARE_ESP32_S3_TOUCH_AMOLED_1_75C
        // The power button reads high while pressed
        constexpr gpio_num_t kPowerButton = GPIO_NUM_3;
        rtc_gpio_init(kPowerButton);
        rtc_gpio_set_direction(kPowerButton, RTC_GPIO_MODE_INPUT_ONLY);
        rtc_gpio_pullup_dis(kPowerButton);
        rtc_gpio_pulldown_en(kPowerButton);
        // The fingerprint sensor's WAKEUP reads high while a finger lies on it, so both share
        // ext1 with ANY_HIGH. Only with a sensor that is asleep (otherwise the pin is not driven).
        const uint64_t finger_mask = BooFinger::WakeMask();
        if (finger_mask != 0) {
            const gpio_num_t finger_pin = static_cast<gpio_num_t>(__builtin_ctzll(finger_mask));
            rtc_gpio_init(finger_pin);
            rtc_gpio_set_direction(finger_pin, RTC_GPIO_MODE_INPUT_ONLY);
            rtc_gpio_pullup_dis(finger_pin);
            rtc_gpio_pulldown_en(finger_pin);
        }
        vTaskDelay(pdMS_TO_TICKS(20));
        uint64_t ext1_mask = 0;
        if (rtc_gpio_get_level(kPowerButton) == 0) {
            ext1_mask |= 1ULL << kPowerButton;
        }
        if (finger_mask != 0 &&
            rtc_gpio_get_level(static_cast<gpio_num_t>(__builtin_ctzll(finger_mask))) == 0) {
            ext1_mask |= finger_mask;
        }
        if (ext1_mask != 0) {
            esp_sleep_enable_ext1_wakeup(ext1_mask, ESP_EXT1_WAKEUP_ANY_HIGH);
        }
#endif
        BooAlarm::SaveSleepStage(4);
        esp_deep_sleep_start();
    }

    // Raw command to the panel, the same way the brightness is sent
    void PanelCommand(uint8_t cmd) {
        const int lcd_cmd = static_cast<int>((LCD_OPCODE_WRITE_CMD << 24) | (cmd << 8));
        esp_lcd_panel_io_tx_param(panel_io_, lcd_cmd, nullptr, 0);
    }

    // Display off alone keeps the controller and its voltage converters running. Sleep in
    // stops them; the picture memory and all settings (brightness, mirroring) are kept.
    // The vendor driver's sleep is not used: depending on its version it goes into deep
    // standby, which loses the settings and needs a full new initialisation. Main task.
    void SetPanelSleep(bool sleep) {
        if (sleep) {
            DisplayLockGuard lock(display_);
            esp_lcd_panel_disp_on_off(panel_, false);
            PanelCommand(0x10);  // SLPIN
            panel_sleep_us_ = esp_timer_get_time();
            return;
        }
        // At least 120 ms between sleep in and sleep out
        const int64_t wait_ms = 120 - (esp_timer_get_time() - panel_sleep_us_) / 1000;
        if (wait_ms > 0) {
            vTaskDelay(pdMS_TO_TICKS(wait_ms));
        }
        {
            DisplayLockGuard lock(display_);
            PanelCommand(0x11);  // SLPOUT
        }
        vTaskDelay(pdMS_TO_TICKS(120));
        DisplayLockGuard lock(display_);
        esp_lcd_panel_disp_on_off(panel_, true);
        lv_obj_invalidate(lv_screen_active());  // Draw everything again, to be safe
    }

    // Main task
    void SetScreen(bool on) {
        if (screen_off_ != on) {
            return;
        }
        screen_off_ = !on;
        SetPanelSleep(!on);
        display_->PauseMotion(!on);
        if (on) {
            esp_timer_stop(rest_timer_);
            power_save_timer_->WakeUp();
        } else if (boot_mode_ == kBootSleep) {
            StartRestTimer();
        }
    }

    // The screen stays off for a minute first, so that a second press brings it back at once
    void StartRestTimer() {
        esp_timer_stop(rest_timer_);
        esp_timer_start_once(rest_timer_, 60 * 1000000ULL);
    }

    // Main task, a minute after the screen was switched off with the button
    void Rest() {
        if (!screen_off_ || boot_mode_ != kBootSleep) {
            return;
        }
        const int64_t seconds = BooAlarm::SecondsToNext();
        if (Application::GetInstance().GetDeviceState() != kDeviceStateIdle ||
            !pmic_->IsDischarging() || seconds <= 120 || BooFinger::Busy() || finger_pending_) {
            StartRestTimer();
            return;
        }
        if (pmic_->GetLevel() < 8) {
            display_->SavePet();
            pmic_->PowerOff();
            return;
        }
        if (seconds > 14 * 86400) {
            DeepSleep(0);
        }
        DeepSleep(std::max<int64_t>(seconds - 45 - std::min<int64_t>(seconds / 50, 1200), 30));
    }

    void ChangeBootMode(int mode) {
        boot_mode_ = mode;
        Settings settings("display", true);
        settings.SetInt("boot_mode", mode);
        if (screen_off_ && mode == kBootSleep) {
            StartRestTimer();
        }
    }

    // Main task
    void OnBootButton() {
        auto& app = Application::GetInstance();
        if (display_->PickerVisible()) {
            power_save_timer_->WakeUp();
            display_->PickerTouch(true, true, 0, 0);  // The next figure
            return;
        }
        if (boot_mode_ == kBootTalk) {
            SetScreen(true);
            if (use_mode_ == BooRemote::kPetOnly) {
                QuietDown();
                return;
            }
            if (app.IsOffline()) {
                AskForNetwork();
                return;
            }
            app.ToggleChatState();
            return;
        }
        if (screen_off_) {
            SetScreen(true);
            return;
        }
        const auto state = app.GetDeviceState();
        if (state == kDeviceStateUpgrading) {
            return;
        }
        if (state == kDeviceStateListening || state == kDeviceStateSpeaking) {
            app.EndConversation();
        }
        SetScreen(false);
    }

    void InitializeBootMode() {
        boot_mode_ = std::clamp<int>(Settings("display", false).GetInt("boot_mode", kBootSleep), 0, 2);
        esp_timer_create_args_t args = {};
        args.callback = [](void* arg) {
            Application::GetInstance().Schedule(
                [arg]() { static_cast<WaveshareEsp32s3TouchAMOLED1inch75*>(arg)->Rest(); });
        };
        args.arg = this;
        args.name = "boot_rest";
        ESP_ERROR_CHECK(esp_timer_create(&args, &rest_timer_));
    }

    // Zurueck ins bekannte WLAN (z. B. Handy-Hotspot), statt im Einrichtungsmodus zu bleiben
    static void RetryKnownWifi() {
        Application::GetInstance().Schedule([]() {
            if (Application::GetInstance().GetDeviceState() != kDeviceStateWifiConfiguring ||
                SsidManager::GetInstance().GetSsidList().empty()) {
                return;
            }
            // Verlassen des Einrichtungsmodus startet die Verbindung von selbst
            WifiManager::GetInstance().StopConfigAp();
        });
    }

    // ---------------------------------------------------------------- without a network
    virtual int ConnectTimeoutSeconds() const override {
        // Without the pictures there is nothing to play with, so give the download more time
        return Settings("assets", false).GetString("download_url").empty() ? 15 : 60;
    }

    virtual bool PretendNoNetwork() override { return offline_test_; }

    // Timer task. The search goes on for a while, only the waiting ends.
    virtual bool OnConnectTimeout() override {
        Application::GetInstance().Schedule([this]() { GoOffline(); });
        return true;
    }

    // Main task
    void GoOffline() {
        auto& wifi = WifiManager::GetInstance();
        auto& app = Application::GetInstance();
        const auto state = app.GetDeviceState();
        if (wifi.IsConnected() || wifi.IsConfigMode()) {
            return;
        }
        if (!app.StartOffline()) {
            if (state == kDeviceStateStarting || state == kDeviceStateWifiConfiguring) {
                PostStation(kStationSetup);
            }
            return;
        }
        offline_since_us_ = esp_timer_get_time();
        offline_count_ = offline_count_ + 1;
        search_ticks_ = 0;
        search_change_ = 2;
        searching_ = true;
        UpdateWakeWord();  // Nobody could answer
        if (!screen_off_ && !display_->PetVisible() && use_mode_ != BooRemote::kAssistantOnly) {
            display_->ShowPet(true);
            pet_opened_ = use_mode_ == BooRemote::kBoth;
        }
        display_->PetSay("Kein Netz. Spielen wir!", 3500);
    }

    // Stopping waits for running event handlers, and these wait for the manager that is being
    // stopped. So it happens inside the event loop, where the two can never meet.
    enum StationAction : int32_t { kStationStop, kStationRestart, kStationSetup, kStationOff };
    static constexpr const char* kStationEvent = "BOO_STATION";

    void PostStation(StationAction action) {
        esp_event_post(kStationEvent, action, nullptr, 0, pdMS_TO_TICKS(200));
    }

    static void OnStationEvent(void* arg, esp_event_base_t, int32_t action, void*) {
        auto* self = static_cast<WaveshareEsp32s3TouchAMOLED1inch75*>(arg);
        auto& wifi = WifiManager::GetInstance();
        if (wifi.IsConfigMode() || (wifi.IsConnected() && action != kStationOff)) {
            return;  // Found one in the meantime
        }
        wifi.StopStation();
        if (action == kStationRestart) {
            wifi.StartStation();
        } else if (action == kStationSetup) {
            Application::GetInstance().Schedule([self]() { self->StartWifiConfigMode(); });
        }
    }

    void StartSearch() {
        offline_test_ = false;
        PostStation(kStationRestart);  // Begin anew, the pauses between scans grow
        searching_ = true;
        search_change_ = search_ticks_ + 2;
    }

    // Main task, every 30 s: search for up to a minute, then rest three minutes, after half an
    // hour ten. Searching all the time would cost more than everything else.
    void SearchTick() {
        if (!Application::GetInstance().IsOffline() || WifiManager::GetInstance().IsConnected()) {
            return;
        }
        if (++search_ticks_ < search_change_ || network_rests_) {
            return;
        }
        if (searching_) {
            PostStation(kStationStop);
            searching_ = false;
            search_change_ = search_ticks_ + (search_ticks_ < 60 ? 6 : 20);
        } else {
            StartSearch();
        }
    }

    // Pet only: everything runs on the device, the network is for the app alone. It rests
    // unless the device is charging or somebody uses the app. Main task, every 30 s.
    void RestNetwork() {
        if (use_mode_ != BooRemote::kPetOnly) {
            return;
        }
        const auto state = Application::GetInstance().GetDeviceState();
        if (state != kDeviceStateIdle) {
            if (state == kDeviceStateListening || state == kDeviceStateSpeaking) {
                Application::GetInstance().EndConversation();  // Had just begun when the mode changed
            }
            return;
        }
        if (OnUsbPower()) {
            WakeNetwork();
            return;
        }
        const int64_t now = esp_timer_get_time();
        if (!network_rests_ && now > network_until_us_ && now - BooRemote::LastRequestUs() > 180 * 1000000LL) {
            ESP_LOGI(TAG, "The network rests");
            network_rests_ = true;
            searching_ = false;
            PostStation(kStationOff);
        }
    }

    void WakeNetwork() {
        if (network_rests_) {
            network_rests_ = false;
            StartSearch();
        }
    }

    // Main task, a tap on the Wi-Fi symbol or three taps on the fingerprint sensor
    void NetworkForApp(bool may_set_up) {
        const int64_t now = esp_timer_get_time();
        if (may_set_up && now < setup_offer_until_us_) {
            setup_offer_until_us_ = 0;
            esp_timer_stop(network_timer_);
            Application::GetInstance().LeaveOffline();
            UpdateWakeWord();
            EnterWifiConfigMode();
            return;
        }
        setup_offer_until_us_ = 0;
        network_until_us_ = now + 300 * 1000000LL;
        if (WifiManager::GetInstance().IsConnected()) {
            display_->ShowNotification("WLAN ist an", 3000);
            return;
        }
        display_->ShowNotification("Ich suche WLAN …", 8000);
        icon_asked_ = true;
        network_rests_ = false;
        StartSearch();
        esp_timer_stop(network_timer_);
        esp_timer_start_once(network_timer_, 20 * 1000000ULL);
    }

    // Main task: the user wants to talk, but there is no network
    void AskForNetwork() {
        if (screen_off_) {
            return;
        }
        const int64_t now = esp_timer_get_time();
        if (now < setup_offer_until_us_) {
            setup_offer_until_us_ = 0;
            esp_timer_stop(network_timer_);
            Application::GetInstance().LeaveOffline();
            UpdateWakeWord();
            EnterWifiConfigMode();
            return;
        }
        if (now < asked_until_us_) {
            return;
        }
        asked_until_us_ = now + 20 * 1000000LL;
        icon_asked_ = false;
        display_->SetChatMessage("system", "Ich suche ein Netz …");
        esp_timer_stop(network_timer_);
        esp_timer_start_once(network_timer_, 20 * 1000000ULL);
        StartSearch();
    }

    // Main task, 20 s after the question and again a minute later
    void NetworkAnswer() {
        const bool offline = Application::GetInstance().IsOffline();
        if (icon_asked_) {
            if (setup_offer_until_us_ != 0) {
                setup_offer_until_us_ = 0;
                icon_asked_ = false;
                if (!display_->PetVisible()) {
                    display_->SetChatMessage("system", "");
                }
            } else if (WifiManager::GetInstance().IsConnected()) {
                icon_asked_ = false;
                display_->ShowNotification("WLAN ist verbunden", 3500);
            } else {
                if (display_->PetVisible()) {
                    display_->PetSay("Kein WLAN gefunden. Noch einmal aufs Zeichen: einrichten", 6000);
                } else {
                    display_->SetChatMessage("system", "Kein WLAN gefunden. Noch einmal tippen: einrichten");
                }
                setup_offer_until_us_ = esp_timer_get_time() + 40 * 1000000LL;
                esp_timer_start_once(network_timer_, 40 * 1000000ULL);
            }
            return;
        }
        if (offline && setup_offer_until_us_ == 0) {
            if (display_->PetVisible()) {
                return;  // Went back to playing
            }
            display_->SetChatMessage("system", "Kein Netz gefunden. Noch einmal tippen: WLAN einrichten");
            setup_offer_until_us_ = esp_timer_get_time() + 40 * 1000000LL;
            esp_timer_start_once(network_timer_, 40 * 1000000ULL);
            return;
        }
        setup_offer_until_us_ = 0;
        if (offline && !display_->PetVisible()) {
            display_->SetChatMessage("system", "");
        }
    }

    virtual void SetNetworkEventCallback(NetworkEventCallback callback) override {
        WifiBoard::SetNetworkEventCallback([this, callback](NetworkEvent event, const std::string& data) {
            auto& app = Application::GetInstance();
            const bool back = event == NetworkEvent::Connected && app.IsOffline();
            callback(event, data);
            if (event == NetworkEvent::Connected) {
                app.Schedule([this, back]() {  // Runs after the event was handled
                    if (back) {
                        BackOnline();
                    }
                    UpdateWakeWord();
                });
            }
        });
    }

    // Main task: the first conversation is possible again soon
    void BackOnline() {
        esp_timer_stop(network_timer_);
        setup_offer_until_us_ = 0;
        asked_until_us_ = 0;
        searching_ = false;
        if (icon_asked_) {
            icon_asked_ = false;
            display_->ShowNotification("WLAN ist verbunden", 3500);
        }
        offline_seconds_ = static_cast<int>((esp_timer_get_time() - offline_since_us_) / 1000000);
        offline_pet_ms_ = display_->pet_average_ms();
        offline_pet_ = display_->PetVisible();
        if (pet_opened_) {
            pet_opened_ = false;  // Nobody touched it, so show the usual face
            display_->ShowPet(false);
        }
    }

    // Laeuft alle 30 s. Ohne Netz: alle 2 Minuten neu verbinden (nach 10 Minuten seltener),
    // im Akkubetrieb nach 10 Minuten ausschalten.
    void CheckOffline() {
        Application::GetInstance().Schedule([this]() { RestNetwork(); });
        if (Application::GetInstance().IsOffline()) {
            offline_checks_ = 0;
            Application::GetInstance().Schedule([this]() { SearchTick(); });
            return;
        }
        if (Application::GetInstance().GetDeviceState() != kDeviceStateWifiConfiguring) {
            offline_checks_ = 0;
            return;
        }
        wifi_sta_list_t clients = {};
        if (WifiManager::GetInstance().IsConfigMode() &&
            esp_wifi_ap_get_sta_list(&clients) == ESP_OK && clients.num > 0) {
            offline_checks_ = 0;  // Jemand richtet gerade das WLAN ein
            return;
        }
        ++offline_checks_;
        if (offline_checks_ >= 20 && pmic_->IsDischarging()) {
            ESP_LOGW(TAG, "No network for 10 minutes, powering off");
            RequestPowerDown();
        } else if (offline_checks_ % (offline_checks_ <= 20 ? 4 : 20) == 0) {
            RetryKnownWifi();
        }
    }

    void InitializeOfflineTimer() {
        esp_timer_create_args_t answer = {};
        answer.callback = [](void* arg) {
            Application::GetInstance().Schedule(
                [arg]() { static_cast<WaveshareEsp32s3TouchAMOLED1inch75*>(arg)->NetworkAnswer(); });
        };
        answer.arg = this;
        answer.name = "network_answer";
        ESP_ERROR_CHECK(esp_timer_create(&answer, &network_timer_));
        esp_timer_create_args_t args = {};
        args.callback = [](void* arg) {
            static_cast<WaveshareEsp32s3TouchAMOLED1inch75*>(arg)->CheckOffline();
        };
        args.arg = this;
        args.name = "offline_timer";
        args.skip_unhandled_events = true;
        ESP_ERROR_CHECK(esp_timer_create(&args, &offline_timer_));
        ESP_ERROR_CHECK(esp_timer_start_periodic(offline_timer_, 30 * 1000000ULL));
    }

    void InitializeCodecI2c() {
        // Initialize I2C peripheral
        i2c_master_bus_config_t i2c_bus_cfg = {
            .i2c_port = I2C_NUM_0,
            .sda_io_num = AUDIO_CODEC_I2C_SDA_PIN,
            .scl_io_num = AUDIO_CODEC_I2C_SCL_PIN,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .flags = {
                .enable_internal_pullup = 1,
            },
        };
        ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_bus_cfg, &i2c_bus_));
    }

    void InitializeTca9554(void) {
        esp_err_t ret = esp_io_expander_new_i2c_tca9554(i2c_bus_, I2C_ADDRESS, &io_expander);
        if (ret != ESP_OK)
            ESP_LOGE(TAG, "TCA9554 create returned error");
        ret = esp_io_expander_set_dir(io_expander, IO_EXPANDER_PIN_NUM_4, IO_EXPANDER_INPUT);
        ESP_ERROR_CHECK(ret);
    }

    void InitializeAxp2101() {
        ESP_LOGI(TAG, "Init AXP2101");
        pmic_ = new Pmic(i2c_bus_, 0x34);
    }

    void InitializeSpi() {
        spi_bus_config_t buscfg = {};
        buscfg.sclk_io_num = EXAMPLE_PIN_NUM_LCD_PCLK;
        buscfg.data0_io_num = EXAMPLE_PIN_NUM_LCD_DATA0;
        buscfg.data1_io_num = EXAMPLE_PIN_NUM_LCD_DATA1;
        buscfg.data2_io_num = EXAMPLE_PIN_NUM_LCD_DATA2;
        buscfg.data3_io_num = EXAMPLE_PIN_NUM_LCD_DATA3;
        buscfg.max_transfer_sz = DISPLAY_WIDTH*  DISPLAY_HEIGHT*  sizeof(uint16_t);
        buscfg.flags = SPICOMMON_BUSFLAG_QUAD;
        ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO));
    }

    void InitializeButtons() {
        boot_button_.OnClick([this]() {
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateStarting) {
                if (esp_reset_reason() == ESP_RST_DEEPSLEEP && esp_timer_get_time() < 8000000) {
                    return;  // Still the press that woke the device
                }
                EnterWifiConfigMode();
                return;
            }
            if (app.GetDeviceState() == kDeviceStateWifiConfiguring) {
                offline_checks_ = 0;
                RetryKnownWifi();
                return;
            }
            app.Schedule([this]() { OnBootButton(); });
        });

        boot_button_.OnDoubleClick([this]() {
            const auto state = Application::GetInstance().GetDeviceState();
            if (state == kDeviceStateStarting || state == kDeviceStateWifiConfiguring || state == kDeviceStateUpgrading) {
                return;
            }
            Application::GetInstance().Schedule([this]() {
                SetScreen(true);
                if (display_->PickerVisible()) {
                    display_->ClosePicker();
                } else {
                    PickFigure();
                }
            });
        });
    }

    void InitializeDisplay() {
        esp_lcd_panel_io_handle_t panel_io = nullptr;
        esp_lcd_panel_handle_t panel = nullptr;

        // 液晶屏控制IO初始化
        ESP_LOGD(TAG, "Install panel IO");
        esp_lcd_panel_io_spi_config_t io_config = {};
        io_config.cs_gpio_num = EXAMPLE_PIN_NUM_LCD_CS;
        io_config.dc_gpio_num = GPIO_NUM_NC;
        io_config.spi_mode = 0;
        io_config.pclk_hz = 40 * 1000 * 1000;
        io_config.trans_queue_depth = 10;
        io_config.lcd_cmd_bits = 32;
        io_config.lcd_param_bits = 8;
        io_config.flags.quad_mode = true;
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(SPI2_HOST, &io_config, &panel_io));

        // 初始化液晶屏驱动芯片
        ESP_LOGD(TAG, "Install LCD driver");
        const co5300_vendor_config_t vendor_config = {
            .init_cmds = &vendor_specific_init[0],
            .init_cmds_size = sizeof(vendor_specific_init) / sizeof(co5300_lcd_init_cmd_t),
            .flags = {
                .use_qspi_interface = 1,
            }};

        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = EXAMPLE_PIN_NUM_LCD_RST;
        panel_config.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
        panel_config.bits_per_pixel = 16;
        panel_config.vendor_config = (void* )&vendor_config;
        ESP_ERROR_CHECK(esp_lcd_new_panel_co5300(panel_io, &panel_config, &panel));
        panel_ = panel;
        panel_io_ = panel_io;
        esp_lcd_panel_set_gap(panel, 0x06, 0);
        esp_lcd_panel_reset(panel);
        esp_lcd_panel_init(panel);
        esp_lcd_panel_invert_color(panel, false);
        esp_lcd_panel_mirror(panel, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y);
        esp_lcd_panel_disp_on_off(panel, true);
        display_ = new CustomLcdDisplay(panel_io, panel,
                                        DISPLAY_WIDTH, DISPLAY_HEIGHT, DISPLAY_OFFSET_X, DISPLAY_OFFSET_Y, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y, DISPLAY_SWAP_XY);
        backlight_ = new CustomBacklight(panel_io);
        backlight_->RestoreBrightness();
    }

    void InitializeTouch() {
        gpio_config_t int_config = {};
        int_config.pin_bit_mask = BIT64(PIN_NUM_TOUCH_INT);
        int_config.mode = GPIO_MODE_INPUT;
        ESP_ERROR_CHECK(gpio_config(&int_config));
        gpio_config_t rst_config = {};
        rst_config.pin_bit_mask = BIT64(PIN_NUM_TOUCH_RST);
        rst_config.mode = GPIO_MODE_OUTPUT;
        ESP_ERROR_CHECK(gpio_config(&rst_config));
        gpio_hold_dis(PIN_NUM_TOUCH_RST);  // Held during deep sleep
        ResetTouch();

        i2c_device_config_t device_config = {};
        device_config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        device_config.device_address = 0x5A;  // CST9217
        device_config.scl_speed_hz = 400 * 1000;
        ESP_ERROR_CHECK(i2c_master_bus_add_device(i2c_bus_, &device_config, &touch_device_));

        // NACKs are expected while the controller sleeps and are handled in ReadTouch()
        esp_log_level_set("i2c.master", ESP_LOG_NONE);
        xTaskCreate(
            [](void* arg) {
                static_cast<WaveshareEsp32s3TouchAMOLED1inch75*>(arg)->TouchTask();
            },
            "touch", 4096, this, 3, &touch_task_);
        gpio_install_isr_service(0);  // May already be installed by a button
        gpio_set_intr_type(PIN_NUM_TOUCH_INT, GPIO_INTR_ANYEDGE);
        gpio_isr_handler_add(
            PIN_NUM_TOUCH_INT,
            [](void* arg) {
                BaseType_t woken = pdFALSE;
                vTaskNotifyGiveFromISR(static_cast<TaskHandle_t>(arg), &woken);
                portYIELD_FROM_ISR(woken);
            },
            touch_task_);
        gpio_intr_enable(PIN_NUM_TOUCH_INT);
        ESP_LOGI(TAG, "Touch panel initialized successfully");
    }

    static void ResetTouch() {
        gpio_set_level(PIN_NUM_TOUCH_RST, 0);
        vTaskDelay(pdMS_TO_TICKS(10));
        gpio_set_level(PIN_NUM_TOUCH_RST, 1);
        vTaskDelay(pdMS_TO_TICKS(60));
    }

    enum class TouchRead { kFailed, kNoTouch, kTouched };

    // The vendor driver never acknowledges a report, so the controller keeps the old one and
    // finger releases get lost. It also waits without a time limit, which blocks the battery and
    // audio chips on the same bus. Read and acknowledge the report directly instead.
    TouchRead ReadTouch(int& x, int& y) {
        constexpr int kTimeoutMs = 20;
        const uint8_t reg[] = {0xD0, 0x00};
        uint8_t data[10] = {};
        if (i2c_master_transmit(touch_device_, reg, sizeof(reg), kTimeoutMs) != ESP_OK) {
            return TouchRead::kFailed;
        }
        vTaskDelay(pdMS_TO_TICKS(2));
        if (i2c_master_receive(touch_device_, data, sizeof(data), kTimeoutMs) != ESP_OK) {
            return TouchRead::kFailed;
        }
        const uint8_t ack[] = {0xD0, 0x00, 0xAB};
        i2c_master_transmit(touch_device_, ack, sizeof(ack), kTimeoutMs);
        const bool valid = data[6] == 0xAB && data[0] != 0xAB;
        const bool touched = valid && (data[5] & 0x7F) > 0 && (data[0] & 0x0F) == 0x06;
        if (touched) {
            // The touch layer is mounted upside down compared with the picture
            x = std::clamp(DISPLAY_WIDTH - 1 - ((data[1] << 4) | (data[3] >> 4)), 0, DISPLAY_WIDTH - 1);
            y = std::clamp(DISPLAY_HEIGHT - 1 - ((data[2] << 4) | (data[3] & 0x0F)), 0, DISPLAY_HEIGHT - 1);
        }
        return touched ? TouchRead::kTouched : TouchRead::kNoTouch;
    }

    bool InitializeImu() {
        for (uint8_t address : {uint8_t{0x6B}, uint8_t{0x6A}}) {
            if (i2c_master_probe(i2c_bus_, address, 20) != ESP_OK) {
                continue;
            }
            i2c_device_config_t config = {};
            config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
            config.device_address = address;
            config.scl_speed_hz = 400 * 1000;
            if (i2c_master_bus_add_device(i2c_bus_, &config, &imu_device_) != ESP_OK) {
                return false;
            }
            uint8_t reg = 0x00;
            uint8_t id = 0;
            if (i2c_master_transmit_receive(imu_device_, &reg, 1, &id, 1, 20) != ESP_OK || id != 0x05) {
                i2c_master_bus_rm_device(imu_device_);
                imu_device_ = nullptr;
                continue;
            }
            // Register auto-increment, little endian; accelerometer +/-4 g at 62 Hz; enable it
            static const uint8_t kSetup[][2] = {{0x02, 0x40}, {0x03, 0x17}, {0x08, 0x01}};
            for (const auto& cmd : kSetup) {
                if (i2c_master_transmit(imu_device_, cmd, 2, 20) != ESP_OK) {
                    return false;
                }
            }
            ESP_LOGI(TAG, "Motion sensor QMI8658 at 0x%02X", address);
            return true;
        }
        ESP_LOGW(TAG, "No motion sensor found, the display stays as it is");
        return false;
    }

    bool ReadAccel(int& x, int& y, int& z) {
        const uint8_t reg = 0x35;
        uint8_t data[6] = {};
        if (i2c_master_transmit_receive(imu_device_, &reg, 1, data, sizeof(data), 20) != ESP_OK) {
            return false;
        }
        // +/-4 g: 8192 counts per g, converted to mg
        x = static_cast<int16_t>(data[0] | (data[1] << 8)) * 1000 / 8192;
        y = static_cast<int16_t>(data[2] | (data[3] << 8)) * 1000 / 8192;
        z = static_cast<int16_t>(data[4] | (data[5] << 8)) * 1000 / 8192;
        return true;
    }

    // Before deep sleep: the accelerometer would keep measuring at 62 Hz. The next start sets
    // it up again.
    void PowerDownImu() {
        if (imu_device_ == nullptr) {
            return;
        }
        const uint8_t cmd[] = {0x08, 0x00};  // CTRL7: accelerometer and gyroscope off
        i2c_master_transmit(imu_device_, cmd, sizeof(cmd), 20);
    }

    void LoadOrientationSettings() {
        Settings settings("display", false);
        orient_mode_ = std::clamp<int>(settings.GetInt("orient_mode", BooOrientation::kOff), 0, 2);
        orient_offset_ = BooOrientation::Wrap360(settings.GetInt("orient_offset", 0));
        orient_direction_ = settings.GetInt("orient_dir", 1) < 0 ? -1 : 1;
        shake_enabled_ = settings.GetInt("shake", 1) != 0;
    }

    // Called on the main task by the phone app
    void ChangeShake(int enabled, bool try_now) {
        if (enabled >= 0) {
            shake_enabled_ = enabled != 0;
            Settings settings("display", true);
            settings.SetInt("shake", enabled);
        }
        if (try_now) {
            OnShaken();
        }
    }

    // Main task
    void OnShaken() {
        auto& app = Application::GetInstance();
        const auto state = app.GetDeviceState();
        if (state == kDeviceStateStarting || state == kDeviceStateUpgrading ||
            state == kDeviceStateNotifying || screen_off_) {
            return;
        }
        ++shake_count_;
        power_save_timer_->WakeUp();
        if (display_->PetShake() || use_mode_ == BooRemote::kPetOnly) {
            return;  // An exercise in the pet mode
        }
        const bool cross = display_->PetFigure() == BooPet::kAngry;
        const auto& remark = remarks_.Next(esp_timer_get_time() / 1000, esp_random(), cross);
        const bool angry = cross && strcmp(remark.emotion, "angry") == 0;
        display_->PlayGesture(remark.gesture);
        // In a conversation or without network the gesture has to do
        if (app.IsOffline()) {
            return;
        }
        app.PlayNotification(
            BooAlarm::GetServerUrl("boo/spruch?text=" + BooRemarks::UrlEncode(remark.text)), "Boo",
            remark.text, display_->HasFace("shaken") && !angry ? "shaken" : remark.emotion);
    }

    // Called on the main task by the phone app
    void ChangeOrientation(int mode, int direction, bool calibrate) {
        Settings settings("display", true);
        if (mode >= 0) {
            orient_mode_ = mode;
            settings.SetInt("orient_mode", mode);
        }
        if (direction != 0) {
            orient_direction_ = direction;
            settings.SetInt("orient_dir", direction);
        }
        if (calibrate && orient_raw_ >= 0) {
            orient_offset_ = orient_raw_.load();
            settings.SetInt("orient_offset", orient_offset_);
        }
        orient_recheck_ = true;
    }

    void OrientationTask() {
        BooOrientation::Tracker tracker;
        BooShakeDetector shake;
        int failures = 0;
        for (unsigned round = 0;; round++) {
            vTaskDelay(pdMS_TO_TICKS(33));
            int x = 0;
            int y = 0;
            int z = 0;
            const bool measured = ReadAccel(x, y, z);
            if (measured && shake.Update(x, y, z, esp_timer_get_time() / 1000,
                                         display_->pet_training() ? 600 : display_->pet_cross() ? 1700 : BooShakeDetector::kPauseMs) && shake_enabled_) {
                ESP_LOGI(TAG, "Shaken");
                Application::GetInstance().Schedule([this]() { OnShaken(); });
            }
            if (round % 3 != 0) {
                continue;  // The orientation needs only every 100 ms
            }
            const int mode = orient_mode_;
            const bool recheck = orient_recheck_.exchange(false);
            if (recheck) {
                tracker = BooOrientation::Tracker();
            }
            int tilt = -1;
            if (measured) {
                failures = 0;
                tilt = BooOrientation::TiltFromAccel(x, y, orient_offset_, orient_direction_);
                orient_raw_ = tilt < 0 ? -1 : BooOrientation::RawFromAccel(x, y);
            } else if (++failures == 50) {
                ESP_LOGW(TAG, "Motion sensor does not answer");
            }
            if (!tracker.Update(tilt, mode) && !recheck) {
                continue;
            }
            const auto shown = tracker.Split();
            orient_shown_ = tracker.target();
            Application::GetInstance().Schedule([this, shown]() {
                display_->SetOrientation(shown.display, shown.extra);
            });
        }
    }

    void InitializeOrientation() {
        LoadOrientationSettings();
        if (!InitializeImu()) {
            return;
        }
        xTaskCreate(
            [](void* arg) {
                static_cast<WaveshareEsp32s3TouchAMOLED1inch75*>(arg)->OrientationTask();
            },
            "orientation", 4096, this, 1, nullptr);
    }

    void TouchTask() {
        constexpr int64_t kReleaseMs = 120;
        constexpr int kMaxFailures = 40;
        bool pressed = false;
        int64_t last_touch_ms = 0;
        int failures = 0;
        // Where the finger came down and where it was last
        int start_x = 0;
        int start_y = 0;
        int x = 0;
        int y = 0;
        while (true) {
            // The interrupt gives a fast reaction. Polling keeps taps working without it.
            touch_interrupts_ += ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(pressed ? 30 : 150));
            const int64_t now_ms = esp_timer_get_time() / 1000;
            switch (ReadTouch(x, y)) {
                case TouchRead::kTouched:
                    failures = 0;
                    last_touch_ms = now_ms;
                    if (!pressed) {
                        pressed = true;
                        start_x = x;
                        start_y = y;
                        ++touch_taps_;
                    }
                    break;
                case TouchRead::kNoTouch:
                    failures = 0;
                    break;
                case TouchRead::kFailed:
                    ++touch_failures_;
                    if (++failures >= kMaxFailures) {
                        ESP_LOGW(TAG, "Touch controller does not answer, resetting it");
                        failures = 0;
                        ResetTouch();
                    }
                    break;
            }
            if (pressed && now_ms - last_touch_ms > kReleaseMs) {
                pressed = false;
                OnTouched(start_x, start_y, x, y);
            }
        }
    }

    // Choosing another figure, opened with two clicks on the BOOT button
    bool MayPickFigure() {
        return !screen_off_ && Application::GetInstance().GetDeviceState() == kDeviceStateIdle && display_->MayPick();
    }

    // Main task from here on
    void PickFigure() {
        if (!MayPickFigure()) {
            return;
        }
        pet_opened_ = false;
        power_save_timer_->WakeUp();
        const int slot = Assets::GetInstance().slot();
        display_->OpenPicker(Settings("assets", false).GetString("name" + std::to_string(1 - slot)),
                             WifiManager::GetInstance().IsConnected());
    }

    void ChangeFigure(int figure) {
        const std::string id = BooPet::kFigureIds[figure];
        auto& app = Application::GetInstance();
        const int other = 1 - Assets::GetInstance().slot();
        const bool here = Settings("assets", false).GetString("name" + std::to_string(other)) == id;
        const bool online = WifiManager::GetInstance().IsConnected() && !app.IsOffline();
        if (here) {
            Settings("assets", true).SetInt("slot", other);
            display_->SetPetFigure(id, true);
            if (!online) {
                app.Reboot();
                return;
            }
        }
        if (!here && !online) {
            display_->ShowNotification("Dafür brauche ich WLAN", 3500);
            return;
        }
        display_->ShowNotification(here ? "Ich ziehe mich um …" : "Ich hole die neue Figur …", 9000);
        BooRemote::RequestFigure(here ? id + "&da=1" : id, [this, id, here](bool loaded) {
            if (loaded && !here) {
                display_->SetPetFigure(id);
            }
            if (loaded || here) {
                Application::GetInstance().Reboot();
                return;
            }
            display_->ShowNotification("Das hat nicht geklappt", 3500);
        });
    }

    // Touch task, when the finger is lifted: a tap or a swipe
    void OnTouched(int start_x, int start_y, int end_x, int end_y) {
        auto& app = Application::GetInstance();
        if (app.GetDeviceState() == kDeviceStateStarting || screen_off_) {
            return;  // Switched off with the button: nothing happens by accident in a pocket
        }
        display_->PanelToPicture(start_x, start_y);
        display_->PanelToPicture(end_x, end_y);
        const int dx = end_x - start_x;
        const int dy = end_y - start_y;
        const bool swipe = std::abs(dx) >= 90 && std::abs(dx) > 2 * std::abs(dy);
        const bool vertical = std::abs(dy) >= 80 && std::abs(dy) > 2 * std::abs(dx);
        ESP_LOGI(TAG, "Touch %d,%d to %d,%d%s", start_x, start_y, end_x, end_y, swipe ? " swipe" : vertical ? " vertical" : "");
        last_touch_x_ = start_x;
        last_touch_y_ = start_y;
        last_touch_dx_ = dx;
        if (display_->PickerVisible()) {
            app.Schedule([this, swipe, dx, start_x, start_y]() {
                power_save_timer_->WakeUp();
                display_->PickerTouch(swipe, dx < 0, start_x, start_y);
            });
            return;
        }
        if (vertical) {
            if (display_->PetVisible()) {  // Up shows the bars, down hides them
                app.Schedule([this, up = dy < 0]() {
                    pet_opened_ = false;
                    power_save_timer_->WakeUp();
                    display_->PetBars(up);
                });
            }
            return;
        }
        if (!swipe && app.GetDeviceState() == kDeviceStateIdle && display_->OnNetworkIcon(start_x, start_y)) {
            app.Schedule([this]() {
                pet_opened_ = false;
                power_save_timer_->WakeUp();
                NetworkForApp(true);
            });
            return;
        }
        if (display_->PetVisible()) {
            app.Schedule([this, swipe, start_x, start_y]() {
                pet_opened_ = false;
                power_save_timer_->WakeUp();
                if (swipe && use_mode_ == BooRemote::kPetOnly) {
                    return;  // There is no other screen
                }
                swipe ? display_->ShowPet(false) : display_->PetTap(start_x, start_y);
            });
            return;
        }
        if (swipe && app.GetDeviceState() == kDeviceStateIdle) {
            app.Schedule([this]() {
                power_save_timer_->WakeUp();
                display_->ShowPet(true);
            });
            return;
        }
        OnScreenTap();
    }

    void OnScreenTap() {
        int64_t now_ms = esp_timer_get_time() / 1000;
        if (now_ms - last_tap_ms_ < 800) {
            return;
        }
        last_tap_ms_ = now_ms;
        auto& app = Application::GetInstance();
        if (use_mode_ == BooRemote::kPetOnly) {
            app.Schedule([this]() {
                power_save_timer_->WakeUp();
                QuietDown();
            });
            return;
        }
        if (app.IsOffline()) {
            app.Schedule([this]() {
                power_save_timer_->WakeUp();
                AskForNetwork();
            });
            return;
        }
        // Antippen: im Leerlauf Zuhoeren starten, waehrend Zuhoeren/Sprechen das Gespraech beenden
        app.Schedule([this]() {
            power_save_timer_->WakeUp();
            auto& a = Application::GetInstance();
            auto st = a.GetDeviceState();
            if (st == kDeviceStateListening || st == kDeviceStateSpeaking) {
                a.EndConversation();
            } else if (st == kDeviceStateIdle || st == kDeviceStateNotifying ||
                       st == kDeviceStateActivating) {
                a.ToggleChatState();
            }
        });
    }

    // Main task: someone touched the fingerprint sensor
    void OnFinger(int id, bool ok) {
        SetScreen(true);
        power_save_timer_->WakeUp();
        if (ok) {
            display_->ShowNotification("Hallo!", 2500);
            display_->PetSay("Hallo!", 1500);
            // Three times in a row: the greeting stays, and the network comes on as well
            const int64_t now = esp_timer_get_time();
            finger_taps_ = now - finger_tap_us_ < 4 * 1000000LL ? finger_taps_ + 1 : 1;
            finger_tap_us_ = now;
            if (finger_taps_ >= 3) {
                finger_taps_ = 0;
                NetworkForApp(false);
            }
        } else {
            display_->ShowRedNotification("Unbekannter Finger", 2500);
        }
        finger_id_ = id;
        finger_ok_ = ok;
        finger_tries_ = 0;
        finger_pending_ = true;
        ReportFinger();
        if (finger_pending_) {
            esp_timer_stop(finger_timer_);
            esp_timer_start_periodic(finger_timer_, 1000000ULL);
        }
    }

    // Main task. The server greets known fingers; a conversation goes on undisturbed.
    void ReportFinger() {
        if (!finger_pending_) {
            esp_timer_stop(finger_timer_);
            return;
        }
        const auto state = Application::GetInstance().GetDeviceState();
        const bool ready = (state == kDeviceStateIdle && !Application::GetInstance().IsOffline()) || state == kDeviceStateListening ||
                           state == kDeviceStateSpeaking || state == kDeviceStateNotifying;
        if (!ready && state != kDeviceStateUpgrading && ++finger_tries_ < 45) {
            return;  // Still starting, the network comes later
        }
        finger_pending_ = false;
        esp_timer_stop(finger_timer_);
        if (ready && WifiManager::GetInstance().IsConnected()) {
            BooFinger::Report(BooAlarm::GetServerUrl("boo/finger?id=" + std::to_string(finger_id_) +
                                                     "&ok=" + (finger_ok_ ? "1" : "0")),
                              finger_ok_);
        }
    }

    void InitializeFinger() {
#if CONFIG_BOARD_TYPE_WAVESHARE_ESP32_S3_TOUCH_AMOLED_1_75C
        esp_timer_create_args_t args = {};
        args.callback = [](void* arg) {
            Application::GetInstance().Schedule([arg]() {
                static_cast<WaveshareEsp32s3TouchAMOLED1inch75*>(arg)->ReportFinger();
            });
        };
        args.arg = this;
        args.name = "finger_report";
        args.skip_unhandled_events = true;
        ESP_ERROR_CHECK(esp_timer_create(&args, &finger_timer_));
        // Woken from deep sleep by a finger: identify at once, the finger may still lie there
        const bool woke_by_finger =
            esp_reset_reason() == ESP_RST_DEEPSLEEP &&
            (esp_sleep_get_wakeup_causes() & (1UL << ESP_SLEEP_WAKEUP_EXT1)) != 0 &&
            (esp_sleep_get_ext1_wakeup_status() & (1ULL << BOO_FINGER_WAKE_GPIO)) != 0;
        BooFinger::Callbacks callbacks;
        callbacks.prompt = [this](const std::string& text, int duration_ms) {
            Application::GetInstance().Schedule([this, text, duration_ms]() {
                if (text.rfind("Fehler", 0) == 0) {
                    display_->ShowRedNotification(text, duration_ms);
                } else {
                    display_->ShowNotification(text, duration_ms);
                }
            });
        };
        callbacks.wake_up = [this]() {
            Application::GetInstance().Schedule([this]() {
                SetScreen(true);
                power_save_timer_->WakeUp();
            });
        };
        callbacks.identified = [this](int id, bool ok, int) {
            Application::GetInstance().Schedule([this, id, ok]() { OnFinger(id, ok); });
        };
        BooFinger::Start(std::move(callbacks), woke_by_finger);
#endif
    }

    bool OnUsbPower() {
        if (usb_power_ < 0) {
            usb_power_ = pmic_->HasUsbPower() ? 1 : 0;
        }
        return usb_power_ == 1;
    }

    void InitializeWakeMode() {
        wake_mode_ = BooWakeMode::Clamp(Settings("wake", false).GetInt("mode", BooWakeMode::kAlways));
        wake_allowed_ = BooWakeMode::Allowed(wake_mode_, OnUsbPower()) && use_mode_ != BooRemote::kPetOnly;
        // Before the audio service starts, so that it never listens when it should not
        Application::GetInstance().GetAudioService().SetWakeWordAllowed(wake_allowed_);
        ESP_LOGI(TAG, "Wake word mode %d, %s", wake_mode_.load(), wake_allowed_ ? "on" : "off");
    }

    // Main task: after a mode change or when the USB cable is plugged in or pulled
    void UpdateWakeWord() {
        auto& app = Application::GetInstance();
        auto& audio = app.GetAudioService();
        const bool allowed = BooWakeMode::Allowed(wake_mode_, OnUsbPower()) && !app.IsOffline() &&
                             use_mode_ != BooRemote::kPetOnly;
        const auto action = BooWakeMode::Decide(wake_allowed_, allowed,
                                                app.GetDeviceState() == kDeviceStateIdle);
        wake_allowed_ = allowed;
        audio.SetWakeWordAllowed(allowed);
        if (action == BooWakeMode::Action::kStart) {
            ESP_LOGI(TAG, "Wake word on");
            audio.EnableWakeWordDetection(true);
        } else if (action == BooWakeMode::Action::kStop) {
            // The microphones and the I2S input stop by themselves after 15 s without use
            ESP_LOGI(TAG, "Wake word off");
            audio.EnableWakeWordDetection(false);
        }
    }

    // Main task, from the phone app
    void ChangeWakeMode(int mode) {
        wake_mode_ = BooWakeMode::Clamp(mode);
        {
            Settings settings("wake", true);
            settings.SetInt("mode", wake_mode_);
        }
        UpdateWakeWord();
    }

    // Main task, pet only: a tap never starts a conversation, but it ends what is going on
    void QuietDown() {
        auto& app = Application::GetInstance();
        const auto state = app.GetDeviceState();
        if (state == kDeviceStateListening || state == kDeviceStateSpeaking) {
            app.EndConversation();
        } else if (state == kDeviceStateNotifying) {
            app.CancelNotification();
        } else if (state == kDeviceStateIdle) {
            display_->SetChatMessage("system", "");  // A reminder's text: back to the pet
        }
    }

    // Main task, from the phone app
    void ChangeUseMode(int mode) {
        use_mode_ = mode;
        {
            Settings settings("display", true);
            settings.SetInt("use_mode", mode);
        }
        auto& app = Application::GetInstance();
        const auto state = app.GetDeviceState();
        if (mode == BooRemote::kPetOnly && (state == kDeviceStateListening || state == kDeviceStateSpeaking)) {
            app.EndConversation();
        }
        pet_opened_ = false;
        display_->SetUseMode(mode);
        UpdateWakeWord();
        network_until_us_ = esp_timer_get_time() + 300 * 1000000LL;
        if (mode != BooRemote::kPetOnly) {
            WakeNetwork();
        }
    }

    // Main task, from the phone app
    void ChangePet(const BooRemote::PetCommand& command) {
        if (!command.figure.empty()) {
            display_->SetPetFigure(command.figure);
        }
        if (command.scene >= 0 || command.sound >= 0 || command.remind >= 0 || command.restart ||
            command.wear >= 0 || command.bars >= 0 || command.sky >= 0) {
            display_->ChangePet(command);
        }
        const bool idle = Application::GetInstance().GetDeviceState() == kDeviceStateIdle;
        if (command.show >= 0) {
            display_->ShowPet(command.show != 0);
        }
        if (!command.action.empty()) {
            display_->PetCare(command.action, idle && !screen_off_);
        }
    }

    // 初始化工具
    void InitializeTools() {
#if CONFIG_BOO_PET_ONLY
        return;  // Nobody asks for them
#endif
        auto &mcp_server = McpServer::GetInstance();
        mcp_server.AddTool("self.system.reconfigure_wifi",
            "End this conversation and enter WiFi configuration mode.\n"
            "**CAUTION** You must ask the user to confirm this action.",
            PropertyList(), [this](const PropertyList& properties) {
                EnterWifiConfigMode();
                return true;
            });
        mcp_server.AddTool("self.pet.status",
            "Your own state as a virtual pet: mood, food, fun, energy, cleanliness, love (0 bad, 100 "
            "good), toilet, bladder and belly ache (0 good, 100 bad), level, and your character. Speak like that character. Use it when the user asks how you "
            "are, whether you are hungry, tired or need something. Answer in the first person.",
            PropertyList(), [this](const PropertyList&) -> ReturnValue { return display_->PetJson(); });
        mcp_server.AddTool("self.pet.care",
            "The user cares for you as a virtual pet. action is one of: apfel, nudeln, kuchen, karotte, "
            "pizza, burger (feeds you), wasser, saft, kakao, kaffee, energy, bier (gives you a drink), "
            "klein, gross (toilet), waschen, medizin, streicheln, schlafen (sleep or wake up). "
            "Returns what you say to it, repeat that in your own words.",
            PropertyList({Property("action", kPropertyTypeString)}),
            [this](const PropertyList& properties) -> ReturnValue {
                const std::string text = display_->PetCare(properties["action"].value<std::string>(), false);
                return text.empty() ? std::string("Unknown action") : text;
            });
    }

public:
    WaveshareEsp32s3TouchAMOLED1inch75() : boot_button_(BOOT_BUTTON_GPIO, false, 0, 350) {
        use_mode_ = BooRemote::StoredUseMode();
        InitializePowerSaveTimer();
        InitializeCodecI2c();
#if CONFIG_BOARD_TYPE_WAVESHARE_ESP32_S3_TOUCH_AMOLED_1_75
        InitializeTca9554();
#endif
        InitializeAxp2101();
        InitializeWakeMode();
        InitializeSpi();
        InitializeDisplay();
        InitializeTouch();
        InitializeBootMode();
        InitializeFinger();
        InitializeButtons();
        InitializeTools();
        InitializeOfflineTimer();
    }

    // In small steps: one long expression would need more stack than the web server has to spare
    std::string StatusJson() {
        std::string json = "\"pet\":";
        json.reserve(1800);
        json += display_->PetJson();
        json += ",\"finger\":";
        json += BooFinger::GetStatusJson();
        json += ",\"alarms\":";
        json += BooAlarm::GetStatusJson();
        const auto number = [&json](const char* before, long value) {
            char text[16];
            snprintf(text, sizeof(text), "%ld", value);
            json += before;
            json += text;
        };
        const auto flag = [&json](const char* before, bool value) {
            json += before;
            json += value ? "true" : "false";
        };
        number(",\"boot_mode\":", boot_mode_);
        number(",\"use_mode\":", use_mode_);
        uint32_t flash = 0;  // Of the chip itself, whatever the partition table uses
        esp_flash_get_physical_size(nullptr, &flash);
        number(",\"flash_mb\":", flash / (1024 * 1024));
        number(",\"heap_free\":", heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        number(",\"psram_free\":", heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
        flag(",\"screen_off\":", screen_off_);
        flag(",\"shake\":{\"on\":", shake_enabled_);
        number(",\"count\":", shake_count_);
        number("},\"touch\":{\"interrupts\":", touch_interrupts_);
        number(",\"taps\":", touch_taps_);
        number(",\"failures\":", touch_failures_);
        number(",\"x\":", last_touch_x_);
        number(",\"y\":", last_touch_y_);
        number(",\"dx\":", last_touch_dx_);
        number("},\"i2c_failures\":", I2cDevice::failures());
        flag(",\"power\":{\"battery\":", pmic_->HasBattery());
        flag(",\"usb\":", pmic_->HasUsbPower());
        number(",\"mv\":", pmic_->GetBatteryMillivolts());
        number(",\"gauge\":", pmic_->GetBatteryLevel());
        flag(",\"amp\":", static_cast<BooAudioCodec*>(GetAudioCodec())->amplifier_on());
        flag("},\"orientation\":{\"sensor\":", imu_device_ != nullptr);
        number(",\"mode\":", orient_mode_);
        number(",\"direction\":", orient_direction_);
        number(",\"tilt\":", orient_raw_ < 0 ? -1 : BooOrientation::Wrap360(orient_direction_ * (orient_raw_ - orient_offset_)));
        number(",\"shown\":", orient_shown_);
        number("},\"offline\":{\"count\":", offline_count_);
        number(",\"seconds\":", offline_seconds_);
        number(",\"takt_ms\":", offline_pet_ms_);
        flag(",\"pet\":", offline_pet_);
        number("},\"stack_free\":", uxTaskGetStackHighWaterMark(nullptr));
        return json;
    }

    virtual void StartNetwork() override {
        {
            Settings settings("display", true);
            offline_test_ = settings.GetInt("offline_test", 0) != 0;
            if (offline_test_) {
                settings.EraseKey("offline_test");
            }
        }
        display_->OnFigureChosen([this](int figure) {
            Application::GetInstance().Schedule([this, figure]() { ChangeFigure(figure); });
        });
        {   // The first start with names: what is shown now
            Settings assets("assets", true);
            const std::string name = "name" + std::to_string(Assets::GetInstance().slot());
            const int figure = display_->PetFigure();
            if (figure >= 0 && assets.GetString(name).empty() && assets.GetString("download_url").empty()) {
                assets.SetString(name, BooPet::kFigureIds[figure]);
            }
        }
        WifiBoard::StartNetwork();
        // After it, because it creates the event loop
        esp_event_handler_register(kStationEvent, ESP_EVENT_ANY_ID, OnStationEvent, this);
        InitializeOrientation();
        Application::GetInstance().SetAlarmsHandler(BooAlarm::SetFromJson);
        BooAlarm::Start([this]() { power_save_timer_->WakeUp(); });
        BooRemote::Start([this]() { power_save_timer_->WakeUp(); },
                         [this](int mode, int direction, bool calibrate) {
                             ChangeOrientation(mode, direction, calibrate);
                         },
                         [this](int enabled, bool try_now) { ChangeShake(enabled, try_now); },
                         [this](int mode) { ChangeBootMode(mode); },
                         [this](int mode) { ChangeWakeMode(mode); },
                         [this](const BooRemote::PetCommand& command) { ChangePet(command); },
                         [this](int mode) { ChangeUseMode(mode); },
                         [this]() { return StatusJson(); });
#if CONFIG_BOO_PET_ONLY
        BooRemote::StartPost([this]() {
            return WifiManager::GetInstance().IsConnected() && !network_rests_ && !screen_off_ &&
                   !Application::GetInstance().IsOffline() &&
                   Application::GetInstance().GetDeviceState() == kDeviceStateIdle;
        });
#endif
    }

    virtual AudioCodec* GetAudioCodec() override {
        static BooAudioCodec audio_codec(
            i2c_bus_, 
            AUDIO_INPUT_SAMPLE_RATE, 
            AUDIO_OUTPUT_SAMPLE_RATE,
            AUDIO_I2S_GPIO_MCLK, 
            AUDIO_I2S_GPIO_BCLK, 
            AUDIO_I2S_GPIO_WS, 
            AUDIO_I2S_GPIO_DOUT, 
            AUDIO_I2S_GPIO_DIN,
            AUDIO_CODEC_PA_PIN, 
            AUDIO_CODEC_ES8311_ADDR, 
            AUDIO_CODEC_ES7210_ADDR, 
            AUDIO_INPUT_REFERENCE);
        // Thread-safe once, like the codec itself
        static const bool amplifier_timer = (audio_codec.StartAmplifierTimer(), true);
        (void)amplifier_timer;
        return &audio_codec;
    }

    virtual Display* GetDisplay() override {
        return display_;
    }

    virtual Backlight* GetBacklight() override {
        return backlight_;
    }

    virtual bool GetBatteryLevel(int &level, bool &charging, bool &discharging) override {
        charging = pmic_->IsCharging();
        discharging = pmic_->IsDischarging();
        // Auch der erste Wert zaehlt, sonst schaltet sich das Geraet am Ladekabel ab
        if (static_cast<int>(discharging) != last_discharging_)
        {
            power_save_timer_->SetEnabled(discharging);
            last_discharging_ = discharging;
        }
        const int usb = pmic_->HasUsbPower() ? 1 : 0;
        if (usb_power_.exchange(usb) != usb) {
            Application::GetInstance().Schedule([this]() { UpdateWakeWord(); });
        }

        level = pmic_->GetLevel();
        const bool present = pmic_->HasBattery();
        if (present && display_ != nullptr) {
            display_->SetBattery(level, charging);
        }
        return present;
    }

    virtual void SetPowerSaveLevel(PowerSaveLevel level) override {
        if (level != PowerSaveLevel::LOW_POWER) {
            power_save_timer_->WakeUp();
            // Sound follows soon: switch the amplifier on now, not with the first syllable
            static_cast<BooAudioCodec*>(GetAudioCodec())->WakeAmplifier();
            if (screen_off_) {
                // A conversation, a reminder or an update starts
                Application::GetInstance().Schedule([this]() { SetScreen(true); });
            }
        }
        WifiBoard::SetPowerSaveLevel(level);
    }
};

DECLARE_BOARD(WaveshareEsp32s3TouchAMOLED1inch75);
