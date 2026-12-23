#ifndef BOO_PET_H
#define BOO_PET_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <string>

#include "boo_characters.h"
#include "boo_pet_items.h"

// The pet mode's rules: what the figure needs, how it feels and what caring for it does.
// Pure logic without LVGL or ESP-IDF, tested on the host. It never dies: long neglect makes it
// ill and sad, medicine and care bring it back. Texts are German, the figure speaks itself.
class BooPet {
public:
    static constexpr int64_t kValidClock = 1700000000;  // Before that nobody told the time yet

    enum class Mood {
        kHappy, kContent, kSleeping, kSick, kOverfed, kToilet, kHungry, kTired, kDirty, kLonely,
        kBored, kAngry
    };
    enum class Food { kApple, kPasta, kCake, kCarrot, kPizza, kBurger };
    enum class Drink { kWater, kJuice, kCocoa, kCoffee, kEnergy, kBeer };
    enum class Act {
        kNone, kRefuse, kEat, kDrink, kToilet, kWash, kMedicine, kStroke, kSleep, kWakeUp, kPlay, kTrain,
        kDiscover
    };
    struct Result {
        Act act = Act::kNone;
        std::string text;
        bool level_up = false;
        int found = -1;         // A thing that was found on the way
        std::string found_text;  // "Gefunden: Laptop!"
        bool ok() const { return act != Act::kNone && act != Act::kRefuse; }
    };

    // Every figure has its own level and its own things, in the order of the phone app
    static constexpr int kFigures = 10;
    static constexpr const char* kFigureIds[kFigures] = {"blau",  "rot",  "gruen", "violett", "alina",
                                                         "augen", "kind", "muse",  "moosi",
                                                         "rick"};
    static constexpr const char* kFigureNames[kFigures] = {"Sven",  "Rudi",   "Gustav", "Violetta", "Alina",
                                                           "Pixel", "Emilio", "Nougat", "Moosi",    "Angry Rick"};
    static constexpr int kNeedy = 4;   // Wants attention: gets lonely and bored faster
    static constexpr int kSporty = 1, kTidy = 2, kShy = 5, kHungry = 8;
    static constexpr int kChild = 6;   // No beer, coffee or energy drinks for him
    static constexpr int kAngry = 9;   // Does not like to be shaken for long
    static constexpr int kGifted = 3;  // The violet one has everything from the start
    struct Own {
        int xp = 0;
        uint8_t items[BooPetItems::kCount] = {};  // 0 not found yet, up to kMaxLevel
        int8_t worn[BooPetItems::kSlots] = {-1, -1, -1, -1, -1};
        int unlucky = 100;  // Tries without a find, so many that the first one succeeds
        int search = 1200;  // Seconds awake until it discovers something by itself
        int level() const { return 1 + static_cast<int>(std::sqrt(xp / 25.0)); }
    };

    // Everything that is kept. Needs run from 0 (bad) to 100 (good); toilet (the big business),
    // bladder and belly fill up from 0 (good) to 100 (bad).
    struct State : Own {
        float food = 80, fun = 70, energy = 85, clean = 95, love = 70;
        float toilet = 10, bladder = 10, belly = 0, misery = 0;
        int piles = 0;
        bool puddle = false;
        bool sick = false, sleeping = false;
        int strength = 0, record = 0, meals = 0, games = 0, trainings = 0;
        int scene = 0;
        bool sound = true;
        int64_t born = 0, last = 0;
    };

    static constexpr int kScenes = 5;
    static constexpr int kMaxPiles = 3;
    static constexpr int kLongestSearch = 5400;

    const State& state() const { return s_; }
    static int SceneLevel(int scene) {
        static constexpr int kLevels[kScenes] = {1, 2, 3, 5, 7};
        return scene >= 0 && scene < kScenes ? kLevels[scene] : 999;
    }
    int level() const { return s_.level(); }
    // Progress to the next level in percent
    int progress() const {
        const int l = level();
        const int from = 25 * (l - 1) * (l - 1);
        const int to = 25 * l * l;
        return std::clamp((s_.xp - from) * 100 / (to - from), 0, 99);
    }
    int age_days(int64_t now) const {
        return s_.born > 0 && now > s_.born ? static_cast<int>((now - s_.born) / 86400) : 0;
    }

    // now: seconds of the local wall clock, 0 while it is not known yet
    void Advance(int64_t now) {
        if (now < kValidClock) {
            return;
        }
        if (s_.born == 0) {
            s_.born = now;
        }
        if (s_.last == 0 || now < s_.last - 3600) {
            s_.last = now;  // First start or the clock was corrected
            return;
        }
        int64_t left = now - s_.last;
        if (left <= 0) {
            return;
        }
        // Away for long: count the last part only. Whoever was on holiday finds a hungry pet,
        // not a ruined one.
        constexpr int64_t kLongest = 30 * 3600;
        int64_t t = s_.last;
        if (left > kLongest) {
            t = now - kLongest;
            left = kLongest;
        }
        const bool away = left > 1800;
        while (left > 0) {
            const int64_t step = std::min<int64_t>(left, 600);
            t += step;
            left -= step;
            Step(step / 3600.0f, t, away);
        }
        s_.last = now;
    }

    // Nobody plays at the moment: time passes without hunger and boredom
    void Pause(int64_t now) {
        if (now >= kValidClock && s_.last > 0) {
            s_.last = now;
        }
    }

    Mood mood() const {
        if (s_.sleeping) return Mood::kSleeping;
        if (s_.sick) return Mood::kSick;
        if (s_.belly >= 60) return Mood::kOverfed;
        const int bad = (s_.food < 20) + (s_.fun < 20) + (s_.energy < 15) + (s_.clean < 25) +
                        (s_.love < 20);
        if (bad >= 3) return Mood::kAngry;
        if (Urge() >= 75) return Mood::kToilet;
        if (s_.food < 30) return Mood::kHungry;
        if (s_.energy < 20) return Mood::kTired;
        if (s_.clean < 30 || s_.piles > 0 || s_.puddle) return Mood::kDirty;
        if (s_.love < (figure_ == kNeedy ? 45 : 28)) return Mood::kLonely;
        if (s_.fun < 28) return Mood::kBored;
        return s_.food + s_.fun + s_.energy + s_.clean + s_.love >= 330 ? Mood::kHappy
                                                                        : Mood::kContent;
    }

    // ------------------------------------------------------------ figures
    static int FigureIndex(const std::string& id) {
        for (int i = 0; i < kFigures; i++) {
            if (id == kFigureIds[i]) return i;
        }
        return -1;
    }
    int figure() const { return figure_; }
    const BooCharacter& character() const { return kBooCharacters[figure_ < 0 ? 0 : figure_]; }
    int FigureLevel(int f) const { return f == figure_ ? level() : own_[f].level(); }

    // The needs stay, level and things belong to the figure. Nobody said before which one it is:
    // then it keeps what there is.
    bool SetFigure(int figure) {
        if (figure < 0 || figure >= kFigures || figure == figure_) {
            return false;
        }
        Own& own = s_;
        if (figure_ >= 0) {
            own_[figure_] = own;
            own = own_[figure];
        } else if (figure == kGifted) {
            own = Fresh(figure);
        }
        figure_ = figure;
        if (level() < SceneLevel(s_.scene)) {
            s_.scene = 0;
        }
        return true;
    }
    // From the settings: what was loaded belongs to this one
    void KnowFigure(int figure) { figure_ = figure >= 0 && figure < kFigures ? figure : -1; }
    std::string SaveFigure(int f) const {
        const Own& own = f == figure_ ? s_ : own_[f];
        return std::to_string(own.xp) + "|" + SaveOwn(own);
    }
    // For those that are not shown, before SetFigure
    void LoadFigure(int f, const std::string& text) {
        char* end = nullptr;
        const long xp = std::strtol(text.c_str(), &end, 10);
        if (f >= 0 && f < kFigures && end != text.c_str() && *end == '|') {
            own_[f] = Own();
            own_[f].xp = Whole(xp);
            LoadOwn(own_[f], end + 1);
        }
    }

    // Awake for long enough and there is something left to find
    bool MayDiscover() const {
        if (s_.search > 0 || s_.sleeping || s_.sick) return false;
        for (int i = 0; i < BooPetItems::kCount; i++) {
            if (Weight(i) > 0) return true;
        }
        return false;
    }
    Result Discover() {
        if (!MayDiscover()) return Result();
        s_.search = 900 + Random(kLongestSearch - 900);
        return Done(Act::kDiscover, "Schau mal, was da liegt!", 1, 100);
    }

    // Real chance, set once at the start
    void Seed(uint32_t seed) { seed_ = seed | 1; }

    bool Owns(int item) const { return item >= 0 && item < BooPetItems::kCount && s_.items[item] > 0; }
    // Puts a thing on or takes it off again
    bool ToggleWear(int item) {
        if (!Owns(item)) {
            return false;
        }
        int8_t& worn = s_.worn[BooPetItems::kItems[item].slot];
        worn = worn == item ? -1 : static_cast<int8_t>(item);
        return true;
    }
    // The next thing for this place, after the last one nothing
    void NextWorn(int slot) {
        int8_t& worn = s_.worn[slot];
        for (int i = worn + 1; i < BooPetItems::kCount; i++) {
            if (BooPetItems::kItems[i].slot == slot && Owns(i)) {
                worn = static_cast<int8_t>(i);
                return;
            }
        }
        worn = -1;
    }
    int FirstOwned(int slot) const {
        for (int i = 0; i < BooPetItems::kCount; i++) {
            if (BooPetItems::kItems[i].slot == slot && Owns(i)) return i;
        }
        return -1;
    }
    // How fast a need falls: 8 percent less per level of a thing that is worn for it, and 2
    // percent less for every level of the figure
    float Help(int need) const {
        int levels = 0;
        for (const int item : s_.worn) {
            if (Owns(item) && BooPetItems::kItems[item].need == need) levels += s_.items[item];
        }
        return std::max(0.5f, 1.0f - 0.08f * levels - 0.02f * std::min(level() - 1, 10));
    }

    // The fuller one of the two
    float Urge() const { return std::max(s_.toilet, s_.bladder); }
    // Coffee and energy drinks keep it awake, beer makes it sway. Both wear off.
    float kick() const { return kick_; }
    float tipsy() const { return tipsy_; }
    const char* Text() const {
        const Mood m = mood();
        if (m != Mood::kToilet) return MoodText(m);
        return s_.bladder < 75 ? "Ich muss mal groß!" : s_.toilet < 75 ? "Ich muss mal Pipi!" : "Ich muss dringend aufs Klo!";
    }

    // Something needs a hand now
    bool Needs() const {
        const Mood m = mood();
        return m != Mood::kHappy && m != Mood::kContent && m != Mood::kSleeping;
    }

    static const char* MoodId(Mood m) {
        switch (m) {
            case Mood::kHappy: return "gluecklich";
            case Mood::kContent: return "zufrieden";
            case Mood::kSleeping: return "schlaeft";
            case Mood::kSick: return "krank";
            case Mood::kOverfed: return "ueberfuettert";
            case Mood::kToilet: return "klo";
            case Mood::kHungry: return "hungrig";
            case Mood::kTired: return "muede";
            case Mood::kDirty: return "schmutzig";
            case Mood::kLonely: return "einsam";
            case Mood::kBored: return "gelangweilt";
            case Mood::kAngry: return "wuetend";
        }
        return "zufrieden";
    }

    static const char* MoodText(Mood m) {
        switch (m) {
            case Mood::kHappy: return "Mir geht es super!";
            case Mood::kContent: return "Alles gut bei mir.";
            case Mood::kSleeping: return "Pst, ich schlafe.";
            case Mood::kSick: return "Ich bin krank.";
            case Mood::kOverfed: return "Mein Bauch tut weh.";
            case Mood::kToilet: return "Ich muss aufs Klo!";
            case Mood::kHungry: return "Ich habe Hunger!";
            case Mood::kTired: return "Ich bin so müde.";
            case Mood::kDirty: return "Hier ist es schmutzig.";
            case Mood::kLonely: return "Streichelst du mich?";
            case Mood::kBored: return "Mir ist langweilig.";
            case Mood::kAngry: return "Kümmer dich um mich!";
        }
        return "";
    }

    // The face for figures that have more than one
    static const char* MoodFace(Mood m) {
        switch (m) {
            case Mood::kHappy: return "happy";
            case Mood::kContent: return "neutral";
            case Mood::kSleeping:
            case Mood::kTired: return "sleepy";
            case Mood::kToilet: return "surprised";
            case Mood::kAngry: return "angry";
            case Mood::kBored: return "thinking";
            default: return "sad";
        }
    }

    Result Feed(Food food) {
        if (s_.sleeping) return Refuse("Pst, ich schlafe.");
        if (s_.sick) return Refuse("Mir ist schlecht. Zuerst Medizin, bitte.");
        if (s_.belly >= 60) return Refuse("Nein danke, mein Bauch tut weh.");
        struct Values { float food, fun, energy, toilet, belly; };
        static constexpr Values kValues[] = {
            {15, 0, 2, 8, 0}, {32, 2, 5, 16, 0}, {18, 12, 4, 10, 14}, {12, 0, 5, 7, 0},
            {30, 8, 4, 15, 8}, {28, 9, 4, 14, 10}};
        const Values& v = kValues[static_cast<int>(food)];
        const float over = s_.food + v.food - 100;
        const bool favourite = figure_ >= 0 && character().favourite_food == static_cast<int>(food);
        s_.food = Limit(s_.food + v.food);
        s_.fun = Limit(s_.fun + v.fun);
        s_.energy = Limit(s_.energy + (over > 0 ? 0 : v.energy));  // A full belly gives no strength
        s_.toilet = Limit(s_.toilet + v.toilet);
        s_.belly = Limit(s_.belly + v.belly + (over > 0 ? over * (figure_ == kHungry ? 1.0f : 1.8f) : 0));
        if (favourite) s_.fun = Limit(s_.fun + 10);
        ++s_.meals;
        const char* text = "Mmh, danke!";
        if (s_.belly >= 60) {
            text = "Uff, das war zu viel!";
        } else if (over > 0) {
            text = "Puh, ich bin pappsatt.";
        } else if (favourite) {
            text = character().favourite;
        } else if (food == Food::kPizza) {
            text = "Pizza! Und noch so schön warm!";
        } else if (food == Food::kBurger) {
            text = "Mjam, saftig!";
        } else if (food == Food::kCake) {
            text = "Kuchen! Du bist der Beste!";
        } else if (s_.food < 45) {
            text = "Lecker! Noch etwas?";
        }
        return Done(Act::kEat, text, over > 10 ? 0 : 3, over > 10 ? 0 : 25);
    }

    Result DrinkUp(Drink drink) {
        if (s_.sleeping) return Refuse("Pst, ich schlafe.");
        if (s_.sick && drink != Drink::kWater) return Refuse("Ich bin krank. Nur Wasser, bitte.");
        if (figure_ == kChild && drink >= Drink::kCoffee) return Refuse("Dafür bin ich noch zu klein. Lieber Saft!");
        if (s_.belly >= 60) return Refuse("Nein danke, mein Bauch tut weh.");
        if (s_.bladder >= 95) return Refuse("Zuerst muss ich aufs Klo!");
        const bool awake = drink == Drink::kCoffee || drink == Drink::kEnergy;
        if (awake && kick_ >= 60) return Refuse("Noch mehr, und ich schlafe nie wieder!");
        if (drink == Drink::kBeer && tipsy_ >= 60) return Refuse("Genug, mir dreht sich schon alles.");
        struct Values { float food, fun, energy, bladder, belly; const char* text; };
        static constexpr Values kValues[] = {{0, 1, 1, 24, 2, "Ah, das erfrischt!"},
                                             {4, 5, 2, 22, 4, "Fruchtig! Mehr davon!"},
                                             {8, 9, 1, 18, 8, "Mmh, schön warm!"},
                                             {0, 3, 14, 26, 4, "Jetzt bin ich wach!"},
                                             {2, 8, 22, 28, 10, "Wuhu, volle Power!"},
                                             {6, 14, -8, 34, 8, "Prost!"}};
        const Values& v = kValues[static_cast<int>(drink)];
        s_.food = Limit(s_.food + v.food);
        s_.fun = Limit(s_.fun + v.fun);
        s_.energy = Limit(s_.energy + v.energy);
        s_.bladder = Limit(s_.bladder + v.bladder);
        s_.belly = Limit(s_.belly + v.belly);
        if (awake) kick_ += drink == Drink::kEnergy ? 45 : 30;
        if (drink == Drink::kBeer) tipsy_ += 35;
        if (figure_ >= 0 && character().favourite_drink == static_cast<int>(drink)) {
            s_.fun = Limit(s_.fun + 8);
            return Done(Act::kDrink, character().favourite, 1, 8);
        }
        return Done(Act::kDrink, v.text, 1, 8);
    }

    enum Business { kUrgent = -1, kSmall, kBig };
    Result Toilet(Business which = kUrgent) {
        if (s_.sleeping) return Refuse("Pst, ich schlafe.");
        if (which == kUrgent) which = s_.bladder >= s_.toilet ? kSmall : kBig;
        float& full = which == kSmall ? s_.bladder : s_.toilet;
        if (full < 20) return Refuse(which == kSmall ? "Ich muss gerade nicht Pipi." : "Ich muss gerade nicht groß.");
        const bool urgent = full >= 75;
        full = 0;
        if (which == kBig) {
            s_.belly = Limit(s_.belly - 25);
        }
        s_.fun = Limit(s_.fun + 3);
        return Done(Act::kToilet, urgent ? "Puh, das war knapp!" : which == kSmall ? "Ah, viel besser!"
                                                                                   : "Uff, das war nötig!", 2, 10);
    }

    Result Wash() {
        if (s_.sleeping) return Refuse("Pst, ich schlafe.");
        if (s_.clean > 92 && s_.piles == 0 && !s_.puddle) return Refuse("Ich bin doch blitzblank!");
        const int chance = s_.piles > 0 || s_.puddle ? 55 : s_.clean < 70 ? 40 : 20;  // More dirt hides more
        s_.clean = 100;
        s_.piles = 0;
        s_.puddle = false;
        s_.fun = Limit(s_.fun + 4);
        if (figure_ == kTidy) {
            s_.fun = Limit(s_.fun + 12);
            return Done(Act::kWash, "Endlich! Blitzblank, so gehört sich das.", 3, chance);
        }
        return Done(Act::kWash, "Alles sauber und frisch!", 3, chance);
    }

    Result Medicine() {
        if (s_.sleeping) return Refuse("Pst, ich schlafe.");
        if (!s_.sick && s_.belly < 40) return Refuse("Ich bin doch gesund!");
        const bool was_sick = s_.sick;
        s_.sick = false;
        s_.misery = 0;
        s_.belly = std::min(s_.belly, 10.0f);
        s_.love = Limit(s_.love + 10);
        // Enough strength to recover, otherwise it would fall ill again at once
        s_.food = std::max(s_.food, 35.0f);
        s_.clean = std::max(s_.clean, 40.0f);
        return Done(Act::kMedicine, "Danke, jetzt geht es mir besser.", was_sick ? 3 : 0);
    }

    Result Stroke() {
        if (s_.sleeping) return Refuse("Pst, ich schlafe.");
        const bool lonely = s_.love < 28;
        const bool enough = s_.love >= 99;
        s_.love = Limit(s_.love + 7);
        s_.fun = Limit(s_.fun + 1);
        if (figure_ >= 0 && !lonely) {
            return Done(Act::kStroke, character().stroked[Random(3)], enough ? 0 : 1);
        }
        return Done(Act::kStroke, lonely ? "Endlich! Das tut gut." : enough ? "Hihi, das kitzelt!"
                                                                           : "Das mag ich!",
                    enough ? 0 : 1);
    }

    Result ToggleSleep() {
        if (s_.sleeping) {
            s_.sleeping = false;
            if (s_.energy < 35) {
                s_.fun = Limit(s_.fun - 10);
                return Done(Act::kWakeUp, "Gähn, ich war noch müde.", 0);
            }
            return Done(Act::kWakeUp, "Guten Morgen!", s_.energy - slept_from_ >= 10 ? 2 : 0);
        }
        if (Urge() >= 75) return Refuse("Zuerst muss ich aufs Klo!");
        if (kick_ >= 40) return Refuse("Schlafen? Ich bin viel zu aufgedreht!");
        if (s_.energy > 85) return Refuse("Ich bin hellwach!");
        s_.sleeping = true;
        slept_from_ = s_.energy;
        return Done(Act::kSleep, "Gute Nacht!", 0);
    }

    // Before a game or a training starts
    Result MayPlay() const {
        if (s_.sleeping) return Refuse("Pst, ich schlafe.");
        if (s_.sick) return Refuse("Ich bin krank und mag nicht.");
        if (s_.energy < 12) return Refuse("Ich bin zu müde zum Spielen.");
        Result r;
        r.act = Act::kPlay;
        return r;
    }

    // Shaken for too long
    void Anger() { s_.love = Limit(s_.love - 8); }

    // points: stars caught, or 5 for a win, 2 for a draw, 1 for a loss
    // told: what it says instead, for the games with their own count
    Result Played(int points, bool counts_for_record, const char* told = nullptr) {
        points = std::clamp(points, 0, 60);
        s_.fun = Limit(s_.fun + 10 + std::min(points, 15) * 2.0f);
        s_.love = Limit(s_.love + 5);
        s_.energy = Limit(s_.energy - (figure_ == kChild ? 4 : 6));
        s_.food = Limit(s_.food - 3);
        ++s_.games;
        const bool record = counts_for_record && points > s_.record;
        if (record) {
            s_.record = points;
        }
        char text[48];
        if (told != nullptr) {
            snprintf(text, sizeof(text), "%s", told);
        } else if (!counts_for_record) {
            snprintf(text, sizeof(text), "%s",
                     points >= 5 ? "Du hast gewonnen!" : points >= 2 ? "Unentschieden!"
                                                                    : "Ha, ich habe gewonnen!");
        } else {
            snprintf(text, sizeof(text), record ? "%d Sterne, neuer Rekord!" : "%d Sterne, super!",
                     points);
        }
        return Done(Act::kPlay, text, 3 + std::min(points, 12), points >= 5 ? 20 : 0);
    }

    Result Trained(int reps) {
        reps = std::clamp(reps, 0, 99);
        if (reps == 0) return Refuse("Beim nächsten Mal machst du mit!");
        s_.strength += reps;
        s_.energy = Limit(s_.energy - (figure_ == kSporty ? 6 : 10));
        if (figure_ == kSporty) s_.fun = Limit(s_.fun + 12);
        s_.food = Limit(s_.food - 7);
        s_.clean = Limit(s_.clean - 6);
        s_.fun = Limit(s_.fun + 6);
        s_.love = Limit(s_.love + 3);
        s_.belly = Limit(s_.belly - 15);
        ++s_.trainings;
        char text[48];
        snprintf(text, sizeof(text), reps >= 25 ? "%d Mal! Ich bin so stark!" : "%d Mal geschafft!",
                 reps);
        return Done(Act::kTrain, text, 3 + std::min(reps / 3, 12), reps >= 10 ? 20 : 0);
    }

    bool SetScene(int scene) {
        if (scene < 0 || scene >= kScenes || level() < SceneLevel(scene)) {
            return false;
        }
        s_.scene = scene;
        return true;
    }
    void SetSound(bool on) { s_.sound = on; }
    void Restart(int64_t now) {
        const bool sound = s_.sound;
        s_ = State();
        static_cast<Own&>(s_) = Fresh(figure_);
        s_.sound = sound;
        Advance(now);
    }

    // One line for the settings memory
    std::string Save() const {
        char b[320];
        snprintf(b, sizeof(b),
                 "1;%.1f;%.1f;%.1f;%.1f;%.1f;%.1f;%.1f;%.2f;%d;%d;%d;%d;%d;%d;%d;%d;%d;%d;%d;%lld;%lld",
                 s_.food, s_.fun, s_.energy, s_.clean, s_.love, s_.toilet, s_.belly, s_.misery,
                 s_.piles, s_.sick, s_.sleeping, s_.xp, s_.strength, s_.record, s_.meals, s_.games,
                 s_.trainings, s_.scene, s_.sound, static_cast<long long>(s_.born),
                 static_cast<long long>(s_.last));
        return std::string(b) + "|" + SaveOwn(s_) + "|" + std::to_string(Round(s_.bladder)) + (s_.puddle ? "|1" : "|0");
    }

    bool Load(const std::string& text) {
        constexpr int kFields = 22;
        double v[kFields];
        const char* p = text.c_str();
        for (int i = 0; i < kFields; i++) {
            char* end = nullptr;
            v[i] = strtod(p, &end);
            if (end == p || !std::isfinite(v[i]) || (i + 1 < kFields ? *end != ';' : *end != 0 && *end != '|')) {
                return false;
            }
            p = *end == 0 ? end : end + 1;
        }
        if (v[0] != 1 && v[0] != 2) {
            return false;
        }
        State s;
        s.food = Limit(v[1]);
        s.fun = Limit(v[2]);
        s.energy = Limit(v[3]);
        s.clean = Limit(v[4]);
        s.love = Limit(v[5]);
        s.toilet = Limit(v[6]);
        s.belly = Limit(v[7]);
        s.misery = Limit(v[8]);
        s.piles = Whole(v[9], kMaxPiles);
        s.sick = v[10] != 0;
        s.sleeping = v[11] != 0;
        s.xp = Whole(v[12]);
        s.strength = Whole(v[13]);
        s.record = Whole(v[14]);
        s.meals = Whole(v[15]);
        s.games = Whole(v[16]);
        s.trainings = Whole(v[17]);
        s.scene = Whole(v[18], kScenes - 1);
        s.sound = v[19] != 0;
        s.born = static_cast<int64_t>(std::clamp(v[20], 0.0, 1e11));
        s.last = static_cast<int64_t>(std::clamp(v[21], 0.0, 1e11));
        p = LoadOwn(s, p);
        int rest[2] = {10, 0};
        for (int& value : rest) {
            if (*p != '|') break;
            char* end = nullptr;
            value = static_cast<int>(std::clamp(std::strtol(p + 1, &end, 10), 0L, 100L));
            p = end;
        }
        s.bladder = static_cast<float>(rest[0]);
        s.puddle = rest[1] == 1;
        s_ = s;
        return true;
    }

    // For the phone app and the language model. last_text comes from here only, never from
    // outside, so nothing has to be escaped.
    std::string Json(int64_t now) const {
        const Mood m = mood();
        char b[640];
        snprintf(b, sizeof(b),
                 "{\"stimmung\":\"%s\",\"text\":\"%s\",\"satt\":%d,\"spass\":%d,\"energie\":%d,"
                 "\"sauber\":%d,\"liebe\":%d,\"klo\":%d,\"blase\":%d,\"bauch\":%d,\"haufen\":%d,\"pfuetze\":%d,\"krank\":%s,"
                 "\"schlaeft\":%s,\"stufe\":%d,\"fortschritt\":%d,\"xp\":%d,\"kraft\":%d,"
                 "\"rekord\":%d,\"mahlzeiten\":%d,\"spiele\":%d,\"trainings\":%d,\"tage\":%d,"
                 "\"szene\":%d,\"ton\":%s",
                 MoodId(m), Text(), Round(s_.food), Round(s_.fun), Round(s_.energy),
                 Round(s_.clean), Round(s_.love), Round(s_.toilet), Round(s_.bladder), Round(s_.belly), s_.piles, s_.puddle ? 1 : 0,
                 s_.sick ? "true" : "false", s_.sleeping ? "true" : "false", level(), progress(),
                 s_.xp, s_.strength, s_.record, s_.meals, s_.games, s_.trainings, age_days(now),
                 s_.scene, s_.sound ? "true" : "false");
        std::string json = b;
        json += ",\"sachen\":\"";
        for (const int level_of : s_.items) json += static_cast<char>('0' + level_of);
        json += "\",\"an\":[";
        std::string names;
        for (int i = 0; i < BooPetItems::kSlots; i++) {
            json += (i > 0 ? "," : "") + std::to_string(s_.worn[i]);
            if (s_.worn[i] >= 0) {
                names += (names.empty() ? "" : ", ") + std::string(BooPetItems::kItems[s_.worn[i]].name);
            }
        }
        json += "],\"traegt\":\"" + names + "\",\"charakter\":\"" + (figure_ < 0 ? "" : character().kind) + "\",\"figur\":" + std::to_string(figure_) + ",\"figuren\":[";
        for (int i = 0; i < kFigures; i++) {
            json += (i > 0 ? "," : "") + std::to_string(FigureLevel(i));
        }
        json += "]";
        return json;  // The caller adds its own members and the closing brace
    }

private:

    static float Limit(double v) { return static_cast<float>(std::clamp(v, 0.0, 100.0)); }
    static int Whole(double v, int max = 10000000) {
        return static_cast<int>(std::clamp(v, 0.0, static_cast<double>(max)));
    }
    static int Round(float v) { return static_cast<int>(std::lround(v)); }

    static Result Refuse(const char* text) {
        Result r;
        r.act = Act::kRefuse;
        r.text = text;
        return r;
    }

    static Own Fresh(int figure) {
        Own own;
        if (figure == kGifted) {
            own.xp = 4900;  // Level 15, further than any thing or scene needs
            for (auto& item : own.items) item = BooPetItems::kMaxLevel;
            constexpr int8_t kWorn[] = {24, 31, 37, 39, 48};  // Wizard's hat, star glasses, gold chain, wand, dragon
            std::copy(std::begin(kWorn), std::end(kWorn), own.worn);
        }
        return own;
    }

    // Levels of the things, what is worn (a letter each), tries without a find, seconds to search
    static std::string SaveOwn(const Own& own) {
        std::string text;
        for (const int level : own.items) text += static_cast<char>('0' + level);
        text += '|';
        for (const int item : own.worn) text += item < 0 ? '-' : static_cast<char>('A' + item);
        return text + "|" + std::to_string(own.unlucky) + "|" + std::to_string(own.search);
    }

    // Returns where it stopped
    static const char* LoadOwn(Own& s, const char* p) {
        int i = 0;
        for (; *p != 0 && *p != '|'; p++, i++) {
            if (i < BooPetItems::kCount && *p >= '0' && *p <= '0' + BooPetItems::kMaxLevel) {
                s.items[i] = static_cast<uint8_t>(*p - '0');
            }
        }
        if (*p == 0) return p;
        i = 0;
        for (++p; *p != 0 && *p != '|'; p++, i++) {
            const int item = *p - 'A';
            if (i < BooPetItems::kSlots && item >= 0 && item < BooPetItems::kCount && s.items[item] > 0 &&
                BooPetItems::kItems[item].slot == i) {
                s.worn[i] = static_cast<int8_t>(item);
            }
        }
        s.search = kLongestSearch;
        for (int* value : {&s.unlucky, &s.search}) {
            if (*p != '|') return p;
            char* end = nullptr;
            *value = static_cast<int>(std::clamp(std::strtol(p + 1, &end, 10), 0L, 1000000L));
            p = end;
        }
        s.search = std::min(s.search, kLongestSearch);
        return p;
    }

    int Random(int count) {
        seed_ = seed_ * 1664525u + 1013904223u;
        return static_cast<int>((seed_ >> 12) % static_cast<uint32_t>(count));
    }

    // New things more often than better ones
    int Weight(int item) const {
        if (BooPetItems::kItems[item].level > level() || s_.items[item] >= BooPetItems::kMaxLevel) return 0;
        return s_.items[item] == 0 ? 5 : 2;
    }

    // chance in percent. After four tries without luck the fifth one always succeeds.
    void Find(Result& r, int chance) {
        if (chance <= 0) {
            return;
        }
        // Many finds one after the other make the next one rarer for a while, otherwise eating and
        // drinking all the time would bring everything in an hour. Presents always come.
        if (chance < 100 && (recent_ >= 4 || s_.unlucky < 4) &&
            Random(100) * (1 + recent_ * recent_ / 4) >= chance) {
            ++s_.unlucky;
            return;
        }
        int sum = 0;
        for (int i = 0; i < BooPetItems::kCount; i++) sum += Weight(i);
        if (sum == 0) {
            return;  // Has everything there is at this level
        }
        int pick = Random(sum), item = 0;
        while ((pick -= Weight(item)) >= 0) ++item;
        s_.unlucky = 0;
        if (chance < 100) recent_ += 1;
        ++s_.items[item];
        r.found = item;
        r.found_text = s_.items[item] == 1
                           ? std::string("Gefunden: ") + BooPetItems::kItems[item].name + "!"
                           : std::string(BooPetItems::kItems[item].name) + " ist jetzt Stufe " +
                                 std::to_string(s_.items[item]) + "!";
        int8_t& worn = s_.worn[BooPetItems::kItems[item].slot];
        if (worn < 0) {
            worn = static_cast<int8_t>(item);
        }
    }

    Result Done(Act act, const char* text, int xp, int chance = 0) {
        const int before = level();
        s_.xp += xp;
        Result r;
        r.act = act;
        r.text = text;
        r.level_up = level() > before;
        Find(r, r.level_up ? 100 : chance);  // A present for every level
        return r;
    }

    void Step(float hours, int64_t t, bool away) {
        const int hour = static_cast<int>((t / 3600) % 24);
        const bool night = hour >= 22 || hour < 7;
        if (!s_.sleeping && (s_.energy < 4 || (away && night && s_.energy < 80))) {
            s_.sleeping = true;
        }
        if (s_.sleeping) {
            s_.energy = Limit(s_.energy + 13 * hours);
            if (s_.energy >= 98 && !night) {
                s_.sleeping = false;
            }
        }
        if (!s_.sleeping && !s_.sick) {
            s_.search = std::max(0, s_.search - static_cast<int>(std::lround(hours * 3600)));
        }
        // Slower while it sleeps, and nobody can care for a pet that is switched off
        const float pace = (s_.sleeping ? 0.35f : 1.0f) * (away ? 0.6f : 1.0f) * hours;
        // Being away leaves it needy, but not desperate
        const float floor = away ? 12 : 0;
        const BooCharacter& c = character();
        Fall(s_.food, 7 * c.food * pace * Help(BooPetItems::kFood), floor);
        Fall(s_.fun, 7 * c.fun * pace * Help(BooPetItems::kFun), floor);
        Fall(s_.love, 6 * c.love * pace * Help(BooPetItems::kLove), floor);
        Fall(s_.clean, (3 + 8 * s_.piles + (s_.puddle ? 5 : 0)) * c.clean * pace * Help(BooPetItems::kClean), floor);
        if (!s_.sleeping) {
            Fall(s_.energy, 5 * c.energy * pace * Help(BooPetItems::kEnergy), 0);
        }
        s_.belly = Limit(s_.belly - 14 * hours);
        kick_ = std::max(0.0f, kick_ - 25 * hours);
        tipsy_ = std::max(0.0f, tipsy_ - 40 * hours);
        recent_ = std::max(0.0f, recent_ - 5 * hours);
        s_.toilet = Limit(s_.toilet + 5 * pace);
        s_.bladder = Limit(s_.bladder + 11 * pace);
        if (s_.bladder >= 100 && !s_.sleeping) {
            s_.puddle = true;
            s_.bladder = 0;
            s_.clean = Limit(s_.clean - 12);
        }
        if (s_.toilet >= 100 && !s_.sleeping) {
            if (s_.piles < kMaxPiles) {
                ++s_.piles;
            }
            s_.toilet = 0;
            s_.clean = Limit(s_.clean - 20);
        }
        const bool misery = s_.food < 8 || s_.clean < 12 || s_.piles >= 2 || s_.belly >= 90;
        s_.misery = Limit(s_.misery + (misery ? 25 : -20) * hours);
        if (s_.misery >= 75) {
            s_.sick = true;
        }
    }

    static void Fall(float& value, float by, float floor) {
        if (value > floor) {
            value = std::max(value - by, floor);
        }
    }

    State s_;
    Own own_[kFigures] = {Fresh(0), Fresh(1), Fresh(2), Fresh(3), Fresh(4), Fresh(5), Fresh(6), Fresh(7), Fresh(8), Fresh(9)};
    int figure_ = -1;  // Not known yet
    uint32_t seed_ = 20261222;
    float slept_from_ = 100;
    float kick_ = 0, tipsy_ = 0;
    float recent_ = 0;  // Finds of the last time, one fewer every twelve minutes
};

#endif  // BOO_PET_H
