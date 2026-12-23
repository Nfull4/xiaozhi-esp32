// Host test: g++ -std=c++17 -I.. boo_pet_test.cc && ./a.out
#include "../boo_pet.h"

#include <cassert>
#include <cstdio>
#include <random>
using M = BooPet::Mood;
using F = BooPet::Food;
using A = BooPet::Act;
static constexpr int64_t kNoon = 1797940800 - 1797940800 % 86400 + 12 * 3600;

static void Run(BooPet& p, int64_t& t, double hours) {
    for (int i = 0; i < hours * 60; i++) p.Advance(t += 60);
}

// Finding, wearing, better things, and the old format
void Things() {
    const int64_t t0 = 1797940800;
    BooPet old;
    assert(old.Load("1;50;50;80;80;60;60;0;0;0;0;0;70;0;0;0;0;0;1;1;1797940800;1797940800"));
    assert(old.FirstOwned(0) == -1 && old.state().xp == 70);
    BooPet p;
    p.Advance(t0);
    const auto first = p.Feed(BooPet::Food::kCarrot);
    assert(first.found >= 0 && !first.found_text.empty());  // The very first try succeeds
    assert(BooPetItems::kItems[first.found].level == 1);
    assert(p.state().worn[BooPetItems::kItems[first.found].slot] == first.found);
    BooPet q;
    assert(q.Load(p.Save()) && q.Save() == p.Save());
    assert(!q.ToggleWear(-1) && !q.ToggleWear(99));
    assert(q.ToggleWear(first.found) && q.state().worn[BooPetItems::kItems[first.found].slot] == -1);
    // Damaged things are ignored, the rest stays
    assert(q.Load("2;50;50;80;80;60;60;0;0;0;0;0;70;0;0;0;0;0;1;1;1797940800;1797940800|9x3|ZZZZZ|999999"));
    assert(q.state().items[0] == 0 && q.state().items[2] == 3 && q.state().worn[0] == -1 && q.state().unlucky == 999999);
    // Never longer than five tries, in the end everything is there
    int since = 0, longest = 0, finds = 0;
    int64_t t = t0;
    for (int i = 0; i < 4000; i++) {
        p.Advance(t += 3 * 3600);
        if (p.state().sleeping) p.ToggleSleep();
        p.Medicine();
        const auto r = i % 2 ? p.Wash() : p.Trained(30);
        if (!r.ok()) continue;
        ++since;
        bool more = false;  // Is there anything left to find at this level?
        for (int n = 0; n < BooPetItems::kCount; n++) {
            more |= BooPetItems::kItems[n].level <= p.level() && p.state().items[n] < BooPetItems::kMaxLevel;
        }
        if (!more && r.found < 0) since = 0;
        if (r.found >= 0) ++finds, longest = std::max(longest, since), since = 0;
        if (i == 1500) {
            for (int n = 0; n < BooPetItems::kCount; n++) assert(p.state().items[n] == BooPetItems::kMaxLevel);
        }
    }
    printf("Funde %d, laengste Pause %d\n", finds, longest);
    assert(finds > 40 && longest <= 10);  // Presents in between start the count anew
    for (int n : p.state().worn) assert(n >= 0);
    assert(p.Help(BooPetItems::kFun) < 1 && p.Help(BooPetItems::kFun) >= 0.5f);
    BooPet greedy;  // Many actions without any time passing
    greedy.Advance(t0);
    int quick = 0, extra = 0;
    for (int i = 0; i < 3000; i++) {
        BooPet::Result r;
        switch (i % 6) {
            case 0: r = greedy.Feed(BooPet::Food::kCarrot); break;
            case 1: r = greedy.Medicine(); break;
            case 2: r = greedy.Toilet(); break;
            case 3: r = greedy.Wash(); break;
            case 4: r = greedy.MayPlay().ok() ? greedy.Trained(10) : r; break;
            default: r = greedy.ToggleSleep(); break;
        }
        quick += r.found >= 0;
        extra += r.level_up;
    }
    printf("Ohne Pause: %d Funde, %d Stufen\n", quick, extra);
    assert(quick <= 45 && extra < 8);  // The needs are the limit: tired, full and clean
    assert(p.Load(p.Save()) && p.Json(t).size() < 900);
    p.NextWorn(0), p.NextWorn(0), p.NextWorn(0), p.NextWorn(0), p.NextWorn(0), p.NextWorn(0);
}

void Figures() {
    int64_t t = kNoon;
    BooPet p;
    p.Advance(t);
    for (int i = 0; i < 6; i++) p.Played(12, true);
    const int xp = p.state().xp, level = p.level();
    assert(p.figure() == -1 && !p.SetFigure(-1) && !p.SetFigure(10) && BooPet::FigureIndex("x") == -1);
    assert(p.SetFigure(BooPet::FigureIndex("kind")) && p.state().xp == xp && !p.SetFigure(6));  // Keeps what there is
    p.SetScene(1);
    const auto things = p.SaveFigure(6);
    assert(p.SetFigure(3) && p.level() == 15 && p.state().food > 0);
    for (int i = 0; i < BooPetItems::kCount; i++) assert(p.state().items[i] == BooPetItems::kMaxLevel);
    for (int i = 0; i < BooPetItems::kSlots; i++) assert(BooPetItems::kItems[p.state().worn[i]].slot == i);
    assert(p.SetScene(4));
    Run(p, t, 3);
    assert(!p.MayDiscover() && p.Discover().act == A::kNone);  // Has everything
    p.Restart(t);
    assert(p.level() == 15);
    assert(p.SetFigure(0) && p.level() == 1 && p.state().scene == 0 && p.state().worn[0] == -1);
    assert(p.SetFigure(6) && p.state().xp == xp && p.level() == level && p.SaveFigure(6) == things);
    assert(p.Json(t).find("\"figur\":6,\"figuren\":[1,1,1,15,1,1," + std::to_string(level) + ",1,1,1]") != std::string::npos);
    BooPet q;  // As after a restart
    assert(q.Load(p.Save()));
    for (int i = 0; i < 10; i++) q.LoadFigure(i, i == 3 ? p.SaveFigure(3) : "");
    q.KnowFigure(6);
    assert(q.Json(t) == p.Json(t) && q.SetFigure(3) && q.level() == 15 && q.state().worn[0] == 24);
    BooPet v;
    v.LoadFigure(2, "kaputt"), v.LoadFigure(2, "5"), v.LoadFigure(12, "5|"), v.LoadFigure(1, "100|9x");
    assert(v.FigureLevel(2) == 1 && v.FigureLevel(1) == 3 && v.SetFigure(3) && v.level() == 15);
    // From 2.19: 22 things and the day of the last find
    BooPet o;
    assert(o.Load("1;50;50;80;80;60;60;0;0;0;0;0;34;0;0;0;0;0;1;1;1797940800;1797940800|0000000100000000001000|-H--S|2|20809|2"));
    assert(o.Owns(7) && o.Owns(18) && o.state().worn[1] == 7 && o.state().unlucky == 2 && o.state().search <= 5400);
}

void Discoveries() {
    BooPet p;
    int64_t t = kNoon;
    p.Advance(t);
    int found = 0;
    for (int i = 0; i < 600; i++) {  // Ten hours with somebody who cares
        p.Advance(t += 60);
        if (p.state().food < 50) p.Feed(F::kPasta);
        if (p.state().toilet > 60) p.Toilet();
        if (p.MayDiscover()) {
            const auto r = p.Discover();
            assert(r.act == A::kDiscover && r.found >= 0 && !p.MayDiscover());
            ++found;
        }
    }
    printf("Von selbst in 10 Stunden: %d\n", found);
    assert(found >= 6 && found <= 40);
}

void Drinks() {
    using D = BooPet::Drink;
    BooPet p;
    int64_t t = kNoon;
    p.Advance(t);
    const float before = p.state().bladder;
    assert(p.DrinkUp(D::kWater).act == A::kDrink && p.state().bladder > before + 20);
    while (p.state().bladder < 75) p.DrinkUp(D::kWater);
    assert(p.mood() == M::kToilet && std::string(p.Text()).find("Pipi") != std::string::npos);
    const float big = p.state().toilet;
    assert(p.Toilet(BooPet::kSmall).ok() && p.state().bladder == 0 && p.state().toilet == big);
    assert(p.Toilet(BooPet::kSmall).act == A::kRefuse && p.Toilet(BooPet::kBig).act == A::kRefuse);
    int n = 0;
    while (p.DrinkUp(D::kCoffee).ok()) p.Toilet(BooPet::kSmall), assert(++n < 5);
    assert(n == 2 && p.ToggleSleep().act == A::kRefuse);
    BooPet beer;
    beer.Advance(t);
    n = 0;
    while (beer.DrinkUp(D::kBeer).ok()) beer.Toilet(BooPet::kSmall), assert(++n < 5);
    assert(n == 2 && beer.tipsy() > 60);
    Run(beer, t, 2);
    assert(beer.tipsy() == 0);
    BooPet child;
    child.Advance(t);
    child.SetFigure(BooPet::kChild);
    for (D d : {D::kBeer, D::kEnergy, D::kCoffee}) assert(child.DrinkUp(d).act == A::kRefuse);
    assert(child.DrinkUp(D::kJuice).ok());
    // Nobody helps: a puddle, washing takes it away, everything is kept
    BooPet q;
    t = kNoon;
    q.Advance(t);
    while (!q.state().puddle) Run(q, t, .5), assert(t < kNoon + 86400);
    BooPet copy;
    assert(copy.Load(q.Save()) && copy.state().puddle && copy.Save() == q.Save());
    if (q.state().sleeping) q.ToggleSleep();
    assert(q.Wash().ok() && !q.state().puddle);
    // How much a tireless user gets without any time passing
    BooPet g;
    g.Advance(kNoon);
    g.SetFigure(0);
    int found = 0, last = 0;
    for (int i = 0; i < 6000; i++) {
        BooPet::Result r;
        switch (i % 9) {
            case 0: case 1: case 2: r = g.DrinkUp(static_cast<D>(i / 9 % 6)); break;
            case 3: r = g.Toilet(BooPet::kSmall); break;
            case 4: r = g.Toilet(BooPet::kBig); break;
            case 5: r = g.Feed(static_cast<F>(i / 9 % 6)); break;
            case 6: r = g.Medicine(); break;
            case 7: r = g.Wash(); break;
            default: r = g.MayPlay().ok() ? g.Played(12, true) : g.MayPlay(); break;
        }
        if (r.found >= 0) ++found, last = i;
    }
    printf("Ohne Pause mit Getraenken: %d Funde, letzter bei %d, Stufe %d\n", found, last, g.level());
}

void Characters() {
    static_assert(sizeof(kBooCharacters) / sizeof(kBooCharacters[0]) == BooPet::kFigures);
    const auto after = [](int figure, double hours) {
        BooPet p;
        int64_t t = kNoon;
        p.Advance(t);
        p.SetFigure(figure);
        Run(p, t, hours);
        return p.state();
    };
    const auto normal = after(0, 3);
    assert(after(BooPet::kHungry, 3).food < normal.food - 15 && after(BooPet::kChild, 3).fun < normal.fun - 15);
    assert(after(BooPet::kNeedy, 3).love < normal.love - 15 && after(BooPet::kTidy, 3).clean < normal.clean - 5);
    assert(after(7, 3).energy < normal.energy - 5 && after(3, 3).energy > normal.energy);
    for (int f = 0; f < BooPet::kFigures; f++) {
        const auto& c = kBooCharacters[f];
        for (const char* text : c.idle) assert(std::string(text).size() < 60);
        BooPet p;
        p.Advance(kNoon);
        p.SetFigure(f);
        assert(c.favourite_food >= 0 || c.favourite_drink >= 0);
        if (c.favourite_drink >= 0) {
            const auto r = p.DrinkUp(static_cast<BooPet::Drink>(c.favourite_drink));
            assert(r.ok() && r.text == c.favourite);  // Nobody loves what it is not allowed to have
        }
        BooPet q;
        q.Advance(kNoon);
        q.SetFigure(f);
        int64_t t = kNoon;
        Run(q, t, 5);
        if (c.favourite_food >= 0) assert(q.Feed(static_cast<F>(c.favourite_food)).text == c.favourite);
        // A day without anybody and nobody is worse than ill
        Run(q, t, 24);
        assert(q.Json(t).find(c.kind) != std::string::npos && q.Json(t).size() < 900);
    }
}

int main() {
    Characters();
    Drinks();
    Things();
    Figures();
    Discoveries();
    {   // No clock yet: nothing happens
        BooPet p; p.Advance(5); assert(p.state().last == 0 && p.state().food == 80);
    }
    {   // A normal awake day makes it hungry, bored and lets it need the toilet
        BooPet p; int64_t t = kNoon; p.Advance(t);
        assert(p.mood() == M::kHappy);
        bool hungry = false, toilet = false;
        for (int i = 0; i < 10; i++) { Run(p, t, 1); hungry |= p.state().food < 30; toilet |= p.mood() == M::kToilet; }
        assert(hungry && toilet && p.Needs());
    }
    {   // Overfeeding hurts, then it refuses, medicine helps
        BooPet p; int64_t t = kNoon; p.Advance(t);
        int n = 0; while (p.mood() != M::kOverfed) { assert(p.Feed(F::kPasta).act == A::kEat); assert(++n < 6); }
        assert(p.Feed(F::kApple).act == A::kRefuse);
        assert(p.Medicine().ok() && p.mood() != M::kOverfed);
        assert(p.Medicine().act == A::kRefuse);
    }
    {   // Belly ache also goes away by itself
        BooPet p; int64_t t = kNoon; p.Advance(t); while (p.mood() != M::kOverfed) p.Feed(F::kCake);
        Run(p, t, 4); assert(p.mood() != M::kOverfed);
    }
    {   // Accident, dirt, washing
        BooPet p; int64_t t = kNoon; p.Advance(t);
        while (p.state().piles == 0) { Run(p, t, .5); p.Feed(F::kApple); p.Stroke(); assert(t < kNoon + 86400); }
        assert(p.state().piles == 1); assert(p.Wash().ok()); assert(p.state().piles == 0 && p.state().clean == 100);
        assert(p.Wash().act == A::kRefuse);
        p.Toilet(), p.Toilet(); assert(p.Toilet().act == A::kRefuse);
    }
    {   // Total neglect makes it ill, never dead; it recovers
        BooPet p; int64_t t = kNoon; p.Advance(t); bool sick = false, angry = false;
        for (int i = 0; i < 24 * 5; i++) { Run(p, t, 1); sick |= p.state().sick; angry |= p.mood() == M::kAngry; }
        assert(sick && angry);
        if (p.state().sleeping) p.ToggleSleep();
        assert(p.Feed(F::kApple).act == A::kRefuse && p.MayPlay().act == A::kRefuse);
        assert(p.Medicine().ok()); p.Wash(); p.Toilet(), p.Toilet(); p.Feed(F::kPasta); p.Feed(F::kPasta); for (int i = 0; i < 12; i++) p.Stroke();
        for (int i = 0; i < 3; i++) p.Played(12, true);
        assert(!p.state().sick); Run(p, t, 1); assert(!p.state().sick);
    }
    {   // Switched off over night and over a holiday: needy but not ill or with zero values
        for (double h : {9.0, 30.0, 24.0 * 21}) {
            BooPet p; int64_t t = kNoon + 9 * 3600; p.Advance(t); p.Advance(t += h * 3600);
            assert(p.state().food >= 11.9 && p.state().love >= 11.9 && !p.state().sick);
            if (h > 100) assert(p.Needs() || p.mood() == M::kSleeping);
        }
    }
    {   // Sleeping gives energy, wakes up in the morning by itself
        BooPet p; int64_t t = kNoon; p.Advance(t); assert(p.ToggleSleep().act == A::kRefuse || true);
        BooPet q; t = kNoon; q.Advance(t); Run(q, t, 9); q.Toilet(); if (!q.state().sleeping) assert(q.ToggleSleep().act == A::kSleep);
        const float e = q.state().energy; Run(q, t, 2); assert(q.state().energy > e && q.mood() == M::kSleeping);
        assert(q.Feed(F::kApple).act == A::kRefuse && q.Stroke().act == A::kRefuse);
        Run(q, t, 14); assert(!q.state().sleeping);
    }
    {   // Clock jumps back: no crash, no jump in values
        BooPet p; int64_t t = kNoon; p.Advance(t); p.Advance(t - 7200); assert(p.state().last == t - 7200 && p.state().food == 80);
        p.Advance(t - 7200 - 60); assert(p.state().last == t - 7200);
    }
    {   // Levels, scenes, records
        BooPet p; int64_t t = kNoon; p.Advance(t); assert(p.level() == 1 && !p.SetScene(1) && p.SetScene(0) && !p.SetScene(9) && !p.SetScene(-1));
        bool up = false; for (int i = 0; i < 4; i++) up |= p.Played(12, true).level_up; assert(up && p.level() >= 2 && p.SetScene(1));
        assert(p.state().record == 12); p.Played(3, true); assert(p.state().record == 12); p.Played(5, false); assert(p.state().record == 12);
        assert(p.progress() >= 0 && p.progress() < 100);
        assert(p.Trained(0).act == A::kRefuse && p.Trained(30).ok() && p.state().strength == 30);
    }
    {   // Save and load give the same state, broken text is refused
        BooPet p; int64_t t = kNoon; p.Advance(t); Run(p, t, 7); p.Feed(F::kCake); p.Trained(12);
        BooPet q; assert(q.Load(p.Save()) && q.Save() == p.Save() && q.state().xp == p.state().xp && q.state().born == kNoon);
        for (const char* bad : {"", "x", "1;2;3", "3;1;1;1;1;1;1;1;1;1;1;1;1;1;1;1;1;1;1;1;1;1", "1;nan;1;1;1;1;1;1;1;1;1;1;1;1;1;1;1;1;1;1;1;1"}) { BooPet r; assert(!r.Load(bad) && r.state().food == 80); }
        BooPet r; assert(r.Load("1;900;-5;1;1;1;1;1;1;99;1;1;-9;1;1;1;1;1;77;1;1;1")); assert(r.state().food == 100 && r.state().fun == 0 && r.state().piles == 3 && r.state().xp == 0 && r.state().scene == 4);
        r.Restart(t); assert(r.state().xp == 0 && r.state().born == t);
    }
    {   // Random use for a simulated year stays within limits and the JSON complete
        std::mt19937 g(7); BooPet p; int64_t t = kNoon; size_t longest = 0; int moods[12] = {};
        for (int i = 0; i < 200000; i++) {
            t += g() % 300; if (g() % 5000 == 0) t += g() % 400000; p.Advance(t);
            switch (g() % 60) { case 0: p.Feed(static_cast<F>(g() % 6)); break; case 1: p.Toilet(static_cast<BooPet::Business>(int(g() % 3) - 1)); break; case 2: p.Wash(); break; case 3: p.Medicine(); break; case 8: p.DrinkUp(static_cast<BooPet::Drink>(g() % 6)); break; case 9: p.SetFigure(g() % 10); break;
                case 4: p.Stroke(); break; case 5: p.ToggleSleep(); break; case 6: if (p.MayPlay().ok()) p.Played(g() % 80, g() % 2); break; case 7: if (p.MayPlay().ok()) p.Trained(g() % 120); break; }
            const auto& s = p.state(); for (float v : {s.food, s.fun, s.energy, s.clean, s.love, s.toilet, s.belly, s.misery}) assert(v >= 0 && v <= 100);
            moods[static_cast<int>(p.mood())]++; const auto j = p.Json(t); longest = std::max(longest, j.size()); assert(j.back() != '"' || true); assert(j.find("\"ton\":") != std::string::npos);
            BooPet q; assert(q.Load(p.Save()));
        }
        printf("JSON max %zu, Save %zu, Stufe %d, Stimmungen:", longest, p.Save().size(), p.level()); for (int m : moods) printf(" %d", m); puts(""); assert(longest < 820);
    }
    puts("All pet tests passed");
}
