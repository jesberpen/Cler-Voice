#pragma once

#include "application.h"
#include "board.h"
#include "cler_care.h"
#include "cler_sprites.h"
#include "display.h"
#include "mcp_server.h"

#include <cmath>
#include <cstdio>
#include <ctime>
#include <functional>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <driver/i2c_master.h>
#include <driver/rtc_io.h>
#include <esp_random.h>
#include <esp_sleep.h>
#include <lvgl.h>
#include <nvs.h>

LV_FONT_DECLARE(font_noto_sans_basic_20_4);

class Cler {
public:
    Cler(Display& display, i2c_master_bus_handle_t bus, std::function<void()> power_off)
        : display_(display), power_off_(std::move(power_off)) {
        rtc_ = AddDevice(bus, 0x51);
        imu_ = AddDevice(bus, 0x6b);
        if (nvs_open("cler", NVS_READWRITE, &storage_) == ESP_OK) {
            size_t size = sizeof(care_);
            cler::Care saved;
            if (nvs_get_blob(storage_, "care-v1", &saved, &size) == ESP_OK &&
                size == sizeof(saved)) {
                care_ = saved;
            }
        }
        // QMI8658 accelerometer with auto-increment, +/-4g and 125 Hz sampling.
        uint8_t who = 0;
        imu_ready_ = Read(imu_, 0x00, &who, 1) && who == 0x05 &&
                     Write(imu_, {0x02, 0x40, 0x16}) && Write(imu_, {0x08, 0x01});
        if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT0) {
            rtc_gpio_deinit(GPIO_NUM_18);
        }
    }

    // Setup and timer callbacks run with the LVGL lock held.
    void Setup(lv_obj_t* conversation) {
        conversation_ = conversation;
        Button(conversation_, "Cler", 145, 410, 100, [](Cler& pet) { pet.ShowHome(); });

        home_ = Screen();
        Label(home_, "Cler", 20);
        clock_label_ = Label(home_, "", 50);
        portrait_ = lv_image_create(home_);
        lv_image_set_src(portrait_, &mochiIdle);
        lv_obj_align(portrait_, LV_ALIGN_TOP_MID, 0, 79);
        stats_ = Label(home_, "", 266);
        hunger_bar_ = lv_bar_create(home_);
        lv_obj_set_size(hunger_bar_, 320, 12);
        lv_obj_align(hunger_bar_, LV_ALIGN_TOP_MID, 0, 300);
        status_ = Label(home_, "", 330);
        feed_ = Button(home_, "Feed", -162, 391, 94, [](Cler& pet) { pet.Food(FoodKind::Auto); });
        Button(home_, "Play", -54, 391, 94, [](Cler& pet) { pet.ShowGames(); });
        Button(home_, "Sleep", 54, 391, 94, [](Cler& pet) { pet.Sleep(); });
        Button(home_, "Talk", 162, 391, 94, [](Cler& pet) { pet.Talk(); });

        SetupBattery();
        UpdateClock();
        Refresh();
        // Scheduled work runs after Application has initialized the audio service.
        Meow();
        lv_timer_create([](lv_timer_t* timer) {
            auto& pet = *static_cast<Cler*>(lv_timer_get_user_data(timer));
            pet.Tick();
        }, 33, this);
    }

    void RegisterTools() {
        auto& mcp = McpServer::GetInstance();
        mcp.AddTool("self.cler.get_status",
                    "Get Cler's fed percentage (100 means full, 0 means very hungry), "
                    "hunger, mood, weight, meal and sleep status.",
                    PropertyList(), [this](const PropertyList&) -> ToolResult {
            DisplayLockGuard lock(&display_);
            if (!lock) {
                return std::unexpected("Cler is busy. Try again.");
            }
            cJSON* result = cJSON_CreateObject();
            if (!result) {
                return std::unexpected("Cler status could not be allocated.");
            }
            cJSON_AddBoolToObject(result, "clock_set", NowValid());
            if (NowValid()) {
                cJSON_AddNumberToObject(result, "hunger_percent", cler::hunger(care_, now_));
                cJSON_AddNumberToObject(result, "fed_percent", 100 - cler::hunger(care_, now_));
                cJSON_AddNumberToObject(result, "next_meal_in_minutes", MealWait());
                cJSON_AddBoolToObject(result, "wants_treat", cler::wantsTreat(care_, now_));
            }
            cJSON_AddNumberToObject(result, "mood_percent", care_.mood);
            cJSON_AddNumberToObject(result, "weight_percent_of_ideal", care_.weight);
            if (last_sleep_known_) {
                cJSON_AddNumberToObject(result, "last_sleep_minutes", last_sleep_ / 60);
            }
            return result;
        });
        mcp.AddTool("self.cler.feed_meal",
                    "Give Cler one regular meal. Call only when the user explicitly asks to feed her.",
                    PropertyList(), [this](const PropertyList&) -> ToolResult {
            DisplayLockGuard lock(&display_);
            if (!lock) {
                return std::unexpected("Cler is busy. Try again.");
            }
            return Food(FoodKind::Meal);
        });
        mcp.AddTool("self.cler.give_treat",
                    "Give Cler one treat if she has requested it. Call only when explicitly asked.",
                    PropertyList(), [this](const PropertyList&) -> ToolResult {
            DisplayLockGuard lock(&display_);
            if (!lock) {
                return std::unexpected("Cler is busy. Try again.");
            }
            return Food(FoodKind::Treat);
        });
    }

private:
    enum class Game { None, Rubs, Laser };
    enum class FoodKind { Auto, Meal, Treat };
    using Action = void (*)(Cler&);
    Display& display_;
    std::function<void()> power_off_;
    nvs_handle_t storage_ = 0;
    cler::Care care_;
    i2c_master_dev_handle_t rtc_ = nullptr;
    i2c_master_dev_handle_t imu_ = nullptr;
    bool imu_ready_ = false;

    lv_obj_t *conversation_ = nullptr, *home_ = nullptr, *activity_ = nullptr;
    lv_obj_t *clock_label_ = nullptr, *portrait_ = nullptr, *stats_ = nullptr;
    lv_obj_t *hunger_bar_ = nullptr, *status_ = nullptr, *feed_ = nullptr;
    lv_obj_t *hours_ = nullptr, *minutes_ = nullptr, *activity_label_ = nullptr;
    lv_obj_t *dot_ = nullptr, *chasing_cat_ = nullptr;
    lv_obj_t *battery_ = nullptr, *battery_fill_ = nullptr, *battery_text_ = nullptr;
    lv_obj_t *battery_charge_ = nullptr;

    uint32_t now_ = 0, last_clock_read_ = 0, last_sleep_ = 0;
    bool last_sleep_known_ = false, first_home_ = false, sleeping_ = false;
    std::string message_;
    uint32_t message_at_ = 0, happy_at_ = 0;
    bool happy_ = false;
    Game game_ = Game::None;
    uint32_t game_started_ = 0;
    unsigned rubs_ = 0;
    float laser_x_ = 0, laser_y_ = 0, cat_x_ = 0, cat_y_ = 0, travel_ = 0;

    static i2c_master_dev_handle_t AddDevice(i2c_master_bus_handle_t bus, uint16_t address) {
        i2c_device_config_t config{};
        config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        config.device_address = address;
        config.scl_speed_hz = 400000;
        i2c_master_dev_handle_t handle = nullptr;
        i2c_master_bus_add_device(bus, &config, &handle);
        return handle;
    }

    static bool Read(i2c_master_dev_handle_t device, uint8_t reg, uint8_t* data, size_t size) {
        return device && i2c_master_transmit_receive(device, &reg, 1, data, size, 10) == ESP_OK;
    }

    static bool Write(i2c_master_dev_handle_t device, std::initializer_list<uint8_t> data) {
        return device && i2c_master_transmit(device, data.begin(), data.size(), 10) == ESP_OK;
    }

    static int Bcd(uint8_t value) { return (value >> 4) * 10 + (value & 0xf); }
    static uint8_t ToBcd(int value) { return ((value / 10) << 4) | (value % 10); }

    uint32_t ReadClock() const {
        uint8_t data[7];
        if (!Read(rtc_, 0x04, data, sizeof(data)) || (data[0] & 0x80)) {
            return 0;
        }
        struct tm calendar {};
        calendar.tm_sec = Bcd(data[0] & 0x7f);
        calendar.tm_min = Bcd(data[1] & 0x7f);
        calendar.tm_hour = Bcd(data[2] & 0x3f);
        calendar.tm_mday = Bcd(data[3] & 0x3f);
        calendar.tm_mon = Bcd(data[5] & 0x1f) - 1;
        calendar.tm_year = 100 + Bcd(data[6]);
        if (calendar.tm_year < 126 || calendar.tm_year > 199 ||
            calendar.tm_mon < 0 || calendar.tm_mon > 11 ||
            calendar.tm_mday < 1 || calendar.tm_mday > 31 ||
            calendar.tm_hour > 23 || calendar.tm_min > 59 || calendar.tm_sec > 59) {
            return 0;
        }
        return static_cast<uint32_t>(mktime(&calendar));
    }

    bool NowValid() const { return now_ && care_.clockSetAt; }

    unsigned MealWait() const {
        const uint32_t next = cler::nextMeal(care_);
        return next > now_ ? (next - now_ + 59) / 60 : 0;
    }

    bool Save(const cler::Care& updated) {
        if (!storage_ || nvs_set_blob(storage_, "care-v1", &updated, sizeof(updated)) != ESP_OK ||
            nvs_commit(storage_) != ESP_OK) {
            Message("Could not save progress");
            return false;
        }
        care_ = updated;
        return true;
    }

    void Message(const char* text) {
        message_ = text;
        message_at_ = lv_tick_get();
    }

    void UpdateClock() {
        const uint32_t clock = ReadClock();
        uint32_t latest = std::max({care_.clockSetAt, care_.awakeSince, care_.meals[0], care_.sleepAt});
        now_ = clock >= latest ? clock : 0;
        if (NowValid() && care_.sleepAt && !sleeping_) {
            auto updated = care_;
            uint32_t slept = cler::wake(updated, now_);
            if (Save(updated)) {
                last_sleep_ = slept;
                last_sleep_known_ = true;
                char text[64];
                snprintf(text, sizeof(text), "Slept %uh %02um%s",
                         static_cast<unsigned>(slept / cler::hour),
                         static_cast<unsigned>((slept / 60) % 60),
                         slept < cler::hour ? " | Woke too soon" : "");
                Message(text);
            }
        }
    }

    lv_obj_t* Screen() {
        auto* screen = lv_obj_create(nullptr);
        lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_bg_color(screen, lv_color_hex(0x142331), 0);
        lv_obj_set_style_text_color(screen, lv_color_hex(0xF4F5EA), 0);
        lv_obj_set_style_text_font(screen, &font_noto_sans_basic_20_4, 0);
        return screen;
    }

    static lv_obj_t* Label(lv_obj_t* parent, const char* text, int y) {
        auto* label = lv_label_create(parent);
        lv_label_set_text(label, text);
        lv_obj_align(label, LV_ALIGN_TOP_MID, 0, y);
        return label;
    }

    struct ButtonAction { Cler* pet; Action run; };

    static void Meow() {
        // Keep audio decoding and queue waits outside the LVGL task/lock.
        Application::GetInstance().Schedule([]() {
            extern const char start[] asm("_binary_cler_meow_ogg_start");
            extern const char end[] asm("_binary_cler_meow_ogg_end");
            Application::GetInstance().PlaySound(std::string_view(start, end - start));
        });
    }

    void SetupBattery() {
        // The top layer follows the home, clock and game screens. Hide it on the
        // conversation screen, which already has its own battery indicator.
        battery_ = lv_obj_create(lv_layer_top());
        lv_obj_remove_style_all(battery_);
        lv_obj_remove_flag(battery_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(battery_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(battery_, 110, 30);
        lv_obj_align(battery_, LV_ALIGN_TOP_RIGHT, -28, 22);
        lv_obj_set_style_text_font(battery_, &font_noto_sans_basic_20_4, 0);
        lv_obj_set_style_text_color(battery_, lv_color_hex(0xF4F5EA), 0);
        auto* body = lv_obj_create(battery_);
        lv_obj_remove_style_all(body);
        lv_obj_set_size(body, 30, 18);
        lv_obj_set_pos(body, 0, 6);
        lv_obj_set_style_border_width(body, 2, 0);
        lv_obj_set_style_border_color(body, lv_color_hex(0xF4F5EA), 0);
        lv_obj_set_style_radius(body, 3, 0);
        auto* cap = lv_obj_create(battery_);
        lv_obj_remove_style_all(cap);
        lv_obj_set_size(cap, 3, 8);
        lv_obj_set_pos(cap, 31, 11);
        lv_obj_set_style_bg_opa(cap, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(cap, lv_color_hex(0xF4F5EA), 0);
        battery_fill_ = lv_obj_create(battery_);
        lv_obj_remove_style_all(battery_fill_);
        lv_obj_set_pos(battery_fill_, 4, 10);
        lv_obj_set_width(battery_fill_, 0);
        lv_obj_set_height(battery_fill_, 10);
        lv_obj_set_style_bg_opa(battery_fill_, LV_OPA_COVER, 0);
        battery_text_ = lv_label_create(battery_);
        lv_label_set_text(battery_text_, "--%");
        lv_obj_align(battery_text_, LV_ALIGN_RIGHT_MID, 0, 0);
        battery_charge_ = lv_label_create(battery_);
        lv_label_set_text(battery_charge_, LV_SYMBOL_CHARGE);
        lv_obj_set_style_text_font(battery_charge_, LV_FONT_DEFAULT, 0);
        lv_obj_set_style_text_color(battery_charge_, lv_color_hex(0xFFD166), 0);
        lv_obj_set_pos(battery_charge_, 10, 4);
        lv_obj_add_flag(battery_charge_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(battery_, LV_OBJ_FLAG_HIDDEN);
    }

    void UpdateBattery() {
        const auto* screen = lv_screen_active();
        if (screen != home_ && screen != activity_) {
            lv_obj_add_flag(battery_, LV_OBJ_FLAG_HIDDEN);
            return;
        }
        lv_obj_remove_flag(battery_, LV_OBJ_FLAG_HIDDEN);
        int level = 0;
        bool charging = false, discharging = false;
        const bool available = Board::GetInstance().GetBatteryLevel(level, charging, discharging);
        level = std::clamp(level, 0, 100);
        if (available) {
            lv_label_set_text_fmt(battery_text_, "%d%%", level);
        } else {
            lv_label_set_text(battery_text_, "--%");
        }
        lv_obj_set_width(battery_fill_, available ? (22 * level + 99) / 100 : 0);
        lv_obj_set_style_bg_color(battery_fill_, lv_color_hex(level <= 20 ? 0xEF6461 : 0x80D8A0), 0);
        if (available && charging) {
            lv_obj_remove_flag(battery_charge_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(battery_charge_, LV_OBJ_FLAG_HIDDEN);
        }
    }

    lv_obj_t* Button(lv_obj_t* parent, const char* text, int x, int y, int width, Action action) {
        auto* button = lv_button_create(parent);
        lv_obj_set_size(button, width, 55);
        lv_obj_align(button, LV_ALIGN_TOP_MID, x, y);
        auto* context = new ButtonAction{this, action};
        lv_obj_add_event_cb(button, [](lv_event_t* event) {
            auto* context = static_cast<ButtonAction*>(lv_event_get_user_data(event));
            Meow();
            context->run(*context->pet);
        }, LV_EVENT_CLICKED, context);
        lv_obj_add_event_cb(button, [](lv_event_t* event) {
            delete static_cast<ButtonAction*>(lv_event_get_user_data(event));
        }, LV_EVENT_DELETE, context);
        auto* label = lv_label_create(button);
        lv_label_set_text(label, text);
        lv_obj_center(label);
        return button;
    }

    void Refresh() {
        if (!home_) {
            return;
        }
        const int hunger = NowValid() ? cler::hunger(care_, now_) : 0;
        const bool treat = NowValid() && cler::wantsTreat(care_, now_);
        if (NowValid()) {
            lv_label_set_text_fmt(clock_label_, "%02u:%02u", unsigned(now_ / 3600 % 24),
                                  unsigned(now_ / 60 % 60));
        } else {
            lv_label_set_text(clock_label_, "--:--");
        }
        lv_label_set_text_fmt(stats_, "Fed %d%%   Mood %d%%   Weight %d%%",
                              100 - hunger, int(care_.mood), int(care_.weight));
        lv_bar_set_value(hunger_bar_, 100 - hunger, LV_ANIM_OFF);
        lv_label_set_text(lv_obj_get_child(feed_, 0), treat ? "Treat" : "Feed");

        const auto* image = happy_ ? &mochiFed : (hunger >= 60 || care_.mood < 40
                                                  ? &mochiHungry : &mochiIdle);
        if (lv_image_get_src(portrait_) != image) {
            lv_image_set_src(portrait_, image);
        }
        if (!message_.empty() && lv_tick_elaps(message_at_) < 10000) {
            lv_label_set_text(status_, message_.c_str());
        } else if (!NowValid()) {
            lv_label_set_text(status_, "Set the clock");
        } else if (treat) {
            lv_label_set_text(status_, "Cler wants a treat");
        } else if (const unsigned wait = MealWait()) {
            lv_label_set_text_fmt(status_, "Next meal in %uh %02um", wait / 60, wait % 60);
        } else {
            lv_label_set_text(status_, hunger >= 60 ? "Cler is hungry" : "Meal available");
        }
    }

    std::string Food(FoodKind kind) {
        UpdateClock();
        if (sleeping_) {
            return "Cler is going to sleep.";
        }
        if (!NowValid()) {
            if (kind == FoodKind::Auto) {
                ShowClock();
            }
            return "Set Cler's clock on the touchscreen first.";
        }

        const bool requested = cler::wantsTreat(care_, now_);
        const bool treat = kind == FoodKind::Treat || (kind == FoodKind::Auto && requested);
        auto updated = care_;
        if (treat && requested) {
            cler::giveTreat(updated);
            if (Save(updated)) {
                Message("Cler enjoyed her treat");
                Happy();
            }
        } else if (treat) {
            Message("Cler isn't asking for a treat");
        } else if (MealWait()) {
            char text[64];
            snprintf(text, sizeof(text), "Next meal in %u minutes", MealWait());
            Message(text);
        } else {
            const uint32_t random = esp_random();
            cler::feed(updated, now_, random % 3 ? 1800 + random % 3600 : 0);
            if (Save(updated)) {
                Message("Cler ate her meal");
            }
        }
        Refresh();
        return message_;
    }

    void Happy() {
        happy_ = true;
        happy_at_ = lv_tick_get();
    }

    void Talk() {
        lv_screen_load(conversation_);
        auto& app = Application::GetInstance();
        if (app.GetDeviceState() == kDeviceStateIdle) {
            app.ToggleChatState();
        }
    }

    void ShowHome() {
        first_home_ = true;
        game_ = Game::None;
        lv_screen_load(home_);
        if (activity_) {
            lv_obj_delete_async(activity_);
            activity_ = nullptr;
        }
        if (!NowValid()) {
            ShowClock();
        }
        Refresh();
    }

    void ShowClock() {
        if (activity_) {
            return;
        }
        activity_ = Screen();
        activity_label_ = Label(activity_, "Set local time (24-hour)", 45);
        std::string options;
        for (int i = 0; i < 60; ++i) {
            char value[5];
            snprintf(value, sizeof(value), "%s%02d", i ? "\n" : "", i);
            options += value;
        }
        minutes_ = lv_roller_create(activity_);
        lv_roller_set_options(minutes_, options.c_str(), LV_ROLLER_MODE_NORMAL);
        lv_roller_set_visible_row_count(minutes_, 3);
        lv_obj_align(minutes_, LV_ALIGN_TOP_MID, 64, 130);
        options.resize(3 * 24 - 1);
        hours_ = lv_roller_create(activity_);
        lv_roller_set_options(hours_, options.c_str(), LV_ROLLER_MODE_NORMAL);
        lv_roller_set_visible_row_count(hours_, 3);
        lv_roller_set_selected(hours_, 12, LV_ANIM_OFF);
        lv_obj_align(hours_, LV_ALIGN_TOP_MID, -64, 130);
        Button(activity_, "Save time", 0, 325, 180, [](Cler& pet) { pet.SetClock(); });
        Button(activity_, "Talk", 0, 402, 100, [](Cler& pet) {
            lv_screen_load(pet.conversation_);
            lv_obj_delete_async(pet.activity_);
            pet.activity_ = nullptr;
        });
        lv_screen_load(activity_);
    }

    void SetClock() {
        uint8_t control = 0;
        const auto hours = ToBcd(lv_roller_get_selected(hours_));
        const auto minutes = ToBcd(lv_roller_get_selected(minutes_));
        if (!Read(rtc_, 0x00, &control, 1) ||
            !Write(rtc_, {0x00, static_cast<uint8_t>(control & ~0x22)}) ||
            !Write(rtc_, {0x04, 0x00, minutes, hours, 0x01, 0x04, 0x01, 0x26}) ||
            !(now_ = ReadClock())) {
            lv_label_set_text(activity_label_, "Couldn't set the clock");
            return;
        }
        cler::Care updated;
        updated.clockSetAt = updated.awakeSince = now_;
        updated.weight = care_.weight;
        updated.mood = care_.mood;
        if (Save(updated)) {
            ShowHome();
        } else {
            lv_label_set_text(activity_label_, message_.c_str());
        }
    }

    void Sleep() {
        UpdateClock();
        if (!NowValid()) {
            ShowClock();
            return;
        }
        auto updated = care_;
        updated.sleepAt = now_;
        if (!sleeping_ && Save(updated)) {
            sleeping_ = true;
            Message("Sleeping. Wake with PWR or side key");
            Refresh();
            // Give LVGL time to display the message before powering down on the app task.
            auto* timer = lv_timer_create([](lv_timer_t* timer) {
                auto* pet = static_cast<Cler*>(lv_timer_get_user_data(timer));
                Application::GetInstance().Schedule([pet]() {
                    pet->power_off_();
                    DisplayLockGuard lock(&pet->display_);
                    if (lock) {
                        pet->sleeping_ = false;
                        auto updated = pet->care_;
                        updated.sleepAt = 0;
                        if (pet->Save(updated)) {
                            pet->Message("Could not power off");
                        }
                        pet->Refresh();
                    }
                });
            }, 500, this);
            lv_timer_set_repeat_count(timer, 1);
        }
    }

    void ShowGames() {
        activity_ = Screen();
        activity_label_ = Label(activity_, "Play with Cler", 35);
        Button(activity_, "Belly rubs", 0, 134, 220, [](Cler& pet) { pet.Start(Game::Rubs); });
        Button(activity_, "Laser pointer", 0, 216, 220, [](Cler& pet) { pet.Start(Game::Laser); });
        Button(activity_, "Back", 0, 403, 128, [](Cler& pet) { pet.ShowHome(); });
        lv_screen_load(activity_);
    }

    void Start(Game game) {
        if (game == Game::Laser && !imu_ready_) {
            lv_label_set_text(activity_label_, "Motion sensor unavailable");
            return;
        }
        // The click handler can return before LVGL deletes its button and context.
        lv_obj_delete_async(activity_);
        activity_ = Screen();
        game_ = game;
        game_started_ = lv_tick_get();
        rubs_ = 0;
        travel_ = 0;
        activity_label_ = Label(activity_, "", 25);
        Button(activity_, "Back", 0, 403, 128, [](Cler& pet) { pet.ShowHome(); });
        if (game == Game::Rubs) {
            Label(activity_, "Tap 10 times in 5 seconds", 65);
            Button(activity_, "Rub belly", 0, 181, 230, [](Cler& pet) {
                if (lv_tick_elaps(pet.game_started_) < 5000) {
                    ++pet.rubs_;
                }
            });
        } else {
            Label(activity_, "Tilt to move the laser", 65);
            chasing_cat_ = lv_image_create(activity_);
            lv_image_set_src(chasing_cat_, &mochiIdle);
            dot_ = lv_obj_create(activity_);
            lv_obj_remove_style_all(dot_);
            lv_obj_set_size(dot_, 16, 16);
            lv_obj_set_style_radius(dot_, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(dot_, lv_color_hex(0xFF555E), 0);
            lv_obj_set_style_bg_opa(dot_, LV_OPA_COVER, 0);
            laser_x_ = 335; laser_y_ = 220; cat_x_ = 75; cat_y_ = 130;
        }
        lv_screen_load(activity_);
    }

    void UpdateGame() {
        const bool laser = game_ == Game::Laser;
        const uint32_t duration = laser ? 30000 : 5000;
        const uint32_t elapsed = lv_tick_elaps(game_started_);
        if (elapsed >= duration) {
            if (laser ? travel_ >= 100 : rubs_ >= 10) {
                auto updated = care_;
                cler::exercise(updated);
                if (Save(updated)) {
                    Message("Cler got her exercise");
                    Happy();
                }
            } else {
                Message(laser ? "Tilt to move the laser next time" : "Try for 10 rubs next time");
            }
            ShowHome();
            return;
        }
        const unsigned seconds = (duration - elapsed + 999) / 1000;
        if (laser) {
            uint8_t acceleration[4];
            if (Read(imu_, 0x35, acceleration, sizeof(acceleration))) {
                // In Cler's screen orientation, sensor Y is horizontal and X is vertical.
                const float x = static_cast<int16_t>(acceleration[2] | (acceleration[3] << 8)) / 8192.0f;
                const float y = static_cast<int16_t>(acceleration[0] | (acceleration[1] << 8)) / 8192.0f;
                const float next_x = std::clamp(laser_x_ + (std::abs(x) > 0.08f ? x * 18 : 0), 16.0f, 448.0f);
                const float next_y = std::clamp(laser_y_ + (std::abs(y) > 0.08f ? y * 18 : 0), 105.0f, 370.0f);
                travel_ += std::abs(next_x - laser_x_) + std::abs(next_y - laser_y_);
                laser_x_ = next_x; laser_y_ = next_y;
            }
            cat_x_ += (std::clamp(laser_x_ - 110, 0.0f, 260.0f) - cat_x_) * 0.055f;
            cat_y_ += (std::clamp(laser_y_ - 105, 104.0f, 218.0f) - cat_y_) * 0.055f;
            lv_obj_set_pos(dot_, int(laser_x_), int(laser_y_));
            lv_obj_set_pos(chasing_cat_, int(cat_x_), int(cat_y_));
            lv_label_set_text_fmt(activity_label_, "%us", seconds);
        } else {
            lv_label_set_text_fmt(activity_label_, "%us   %u rubs", seconds, rubs_);
        }
    }

    void Tick() {
        // Visibility follows screen changes immediately; the PMIC is polled only
        // on the one-second refresh below.
        const auto* screen = lv_screen_active();
        if (screen == home_ || screen == activity_) {
            lv_obj_remove_flag(battery_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(battery_, LV_OBJ_FLAG_HIDDEN);
        }
        if (lv_tick_elaps(last_clock_read_) >= 1000) {
            last_clock_read_ = lv_tick_get();
            UpdateClock();
            Refresh();
            UpdateBattery();
        }
        if (!first_home_ && Application::GetInstance().GetDeviceState() == kDeviceStateIdle) {
            ShowHome();
        }
        if (happy_ && lv_tick_elaps(happy_at_) >= 1500) {
            happy_ = false;
            Refresh();
        }
        if (game_ != Game::None) {
            UpdateGame();
        }
    }
};
