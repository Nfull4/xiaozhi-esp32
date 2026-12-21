#ifndef BOO_REMARKS_H
#define BOO_REMARKS_H

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>

#include "boo_gesture.h"

// What Boo does and says when he is shaken. The more often in a row, the grumpier he gets.
class BooRemarks {
public:
    struct Remark {
        const char* text;
        const char* emotion;  // Used if the robot has no "shaken" face of its own
        BooGesture::Kind gesture;
    };

    static constexpr int kPerMood = 5;
    static constexpr int64_t kForgiveMs = 60000;

    const Remark& Next(int64_t now_ms, uint32_t random) {
        mood_ = last_ms_ == 0 || now_ms - last_ms_ > kForgiveMs ? 0 : mood_ < 2 ? mood_ + 1 : 2;
        last_ms_ = now_ms;
        // Never the same one twice in a row
        int index = random % (kPerMood - 1);
        if (index >= previous_[mood_]) {
            index++;
        }
        previous_[mood_] = index;
        return kRemarks[mood_][index];
    }

    static std::string UrlEncode(const std::string& text) {
        std::string result;
        for (const unsigned char c : text) {
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
                result += static_cast<char>(c);
            } else {
                char code[4];
                snprintf(code, sizeof(code), "%%%02X", c);
                result += code;
            }
        }
        return result;
    }

private:
    static constexpr std::array<std::array<Remark, kPerMood>, 3> kRemarks = {{
        {{{"Huch! Wer rüttelt denn da an mir?", "surprised", BooGesture::kJump},
          {"Hui, das kitzelt!", "laughing", BooGesture::kJump},
          {"Uiuiui, alles dreht sich!", "surprised", BooGesture::kStagger},
          {"Hoppla! Ist das ein Erdbeben?", "shocked", BooGesture::kStagger},
          {"Hey, ich bin doch kein Cocktail!", "surprised", BooGesture::kStagger}}},
        {{{"Mir ist ganz schwindlig.", "confused", BooGesture::kStagger},
          {"Ich sehe lauter Sternchen!", "confused", BooGesture::kStagger},
          {"Noch eine Runde? Meine Schrauben wackeln schon!", "confused", BooGesture::kShiver},
          {"Langsam, langsam, mir purzeln die Gedanken durcheinander!", "confused",
           BooGesture::kStagger},
          {"Achterbahn ist nichts dagegen!", "surprised", BooGesture::kStagger}}},
        {{{"Schluss jetzt, sonst wird mir schlecht!", "angry", BooGesture::kShiver},
          {"Na warte, ich merk mir das!", "angry", BooGesture::kShiver},
          {"Hilfe! Ich will wieder auf den Tisch!", "crying", BooGesture::kShiver},
          {"Jetzt reicht es aber! Schüttel doch einen Apfelbaum!", "angry", BooGesture::kJump},
          {"Ich glaube, da ist gerade eine Schraube locker geworden.", "confused",
           BooGesture::kStagger}}},
    }};

    int mood_ = 0;
    int64_t last_ms_ = 0;
    int previous_[3] = {kPerMood, kPerMood, kPerMood};
};

#endif  // BOO_REMARKS_H
