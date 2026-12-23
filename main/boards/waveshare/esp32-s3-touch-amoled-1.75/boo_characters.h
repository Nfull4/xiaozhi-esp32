#ifndef BOO_CHARACTERS_H
#define BOO_CHARACTERS_H

// What makes the figures different from each other, in the order of BooPet::kFigureIds. The faster a
// need falls, the more it matters to this one. Texts are German, the figure speaks itself.
struct BooCharacter {
    const char* kind;  // For the phone app and the language model
    float food, fun, energy, clean, love;  // How fast the needs fall, 1 is normal
    int favourite_food;   // BooPet::Food or -1
    int favourite_drink;  // BooPet::Drink or -1
    const char* favourite;   // What it says to that
    const char* idle[4];     // Now and then, when nobody does anything
    const char* stroked[3];
};

inline constexpr BooCharacter kBooCharacters[] = {
    {"gemütlich, trinkt am liebsten Kaffee", 1, 0.8f, 1.2f, 1, 0.9f, -1, 3, "Ah, Kaffee! Jetzt läuft es wieder.",
     {"Nur keine Eile.", "Ein Kaffee wäre jetzt was.", "Schön ruhig heute, oder?", "Ich könnte ewig hier stehen."},
     {"Das entspannt.", "Gemütlich mit dir.", "Lass dir ruhig Zeit."}},
    {"sportlich und ehrgeizig", 1.4f, 1.1f, 0.7f, 1.1f, 1, -1, 4, "Volle Power! Auf zum Training!",
     {"Wollen wir trainieren?", "Noch zehn Liegestütze, dann Pause.", "Ich werde jeden Tag stärker!", "Wer rastet, der rostet."},
     {"Fühl mal, alles Muskeln!", "Kurze Pause ist erlaubt.", "Danke, Trainer!"}},
    {"sehr ordentlich, mag keinen Schmutz", 1, 1, 1, 2, 1, 3, 0, "Frisch und gesund, so mag ich das.",
     {"Ist das ein Fleck?", "Hier könnte man mal wischen.", "Ordnung ist das halbe Leben.", "Hast du dir die Hände gewaschen?"},
     {"Aber mit sauberen Fingern, ja?", "Sehr ordentlich gestreichelt.", "Vorsicht, frisch poliert!"}},
    {"eine Träumerin und Nachteule", 0.9f, 0.9f, 0.7f, 1, 1.1f, -1, 2, "Kakao unter den Sternen, herrlich!",
     {"Nachts ist die Welt am schönsten.", "Ob auf dem Mond wohl jemand winkt?", "Ich zähle gerade Wolken.",
      "Ich habe eben etwas Schönes geträumt."},
     {"Wie im Traum.", "Du bist mein Stern.", "Hach, wie schön."}},
    {"will viel Aufmerksamkeit und schmollt schnell", 1, 1.4f, 1, 1, 2, 2, 1, "Für mich? Du weißt, was mir schmeckt!",
     {"Na, was machst du gerade?", "Wie findest du mein Kleid?", "Erzähl mir was!", "Spielst du was mit mir?"},
     {"Mehr davon, bitte!", "Du bist ja doch süß!", "Genau so. Nicht aufhören!"}},
    {"neugierig, aber schreckhaft", 0.8f, 1.2f, 1, 0.8f, 1.2f, 0, 0, "Oh! Das kenne ich. Das mag ich!",
     {"Was war das?", "Ich sehe was, was du nicht siehst.", "Psst. Hast du das auch gehört?", "Ich passe auf."},
     {"Oh! Ach so, du bist es.", "Bei dir fühle ich mich sicher.", "Das kitzelt an den Augen!"}},
    {"verspielt, will ständig spielen", 1.2f, 2, 1.1f, 1.3f, 1, 5, 2, "Juhu, das ist das Beste!",
     {"Spielen wir was? Bitte, bitte!", "Mir ist sooo langweilig!", "Fang mich doch!", "Ich kann den Ball ganz lange oben halten!"},
     {"Hihi, das kitzelt!", "Nochmal!", "Und jetzt spielen!"}},
    {"verschlafen und verschmust", 1, 0.8f, 1.8f, 0.9f, 1.5f, 2, 2, "Mmh, süß und warm.",
     {"Gähn … nur fünf Minuten.", "Kuscheln?", "Ist schon Schlafenszeit?", "Mein Kissen vermisst mich."},
     {"Mmh, kuschelig.", "Nicht aufhören, ich schlafe gleich ein.", "Du bist so schön warm."}},
    {"verfressen, denkt immer ans Essen", 2, 1, 1, 1.1f, 0.9f, 4, 1, "Pizza! Darf ich deine auch noch?",
     {"Gibt es bald was zu essen?", "Riecht es hier nach Pizza?", "Mein Bauch hat geknurrt. Hast du es gehört?",
      "Nur ein kleiner Happen, ja?"},
     {"Schön. Und jetzt ein Snack?", "Mein Bauch mag das auch!", "Hast du Krümel an den Fingern?"}},
    {"brummig, aber mit weichem Kern", 1, 0.9f, 1, 0.9f, 0.7f, 5, 5, "Na also. Prost, Partner!",
     {"Was schaust du so?", "Zeit ist Geld, mein Freund.", "Sitzt meine Kette gerade?", "Ich lächle nur, weil ich muss."},
     {"Ja, ja. Schon gut.", "Nicht das Sakko verknittern!", "Erzähl das bloß keinem."}},
};

#endif  // BOO_CHARACTERS_H
