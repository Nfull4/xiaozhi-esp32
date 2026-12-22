// Host test of the wake word mode decisions, without ESP-IDF:
//   g++ -std=c++17 -Wall -Wextra -I.. boo_wake_mode_test.cc -o /tmp/boo_wake_mode_test && /tmp/boo_wake_mode_test
#include "boo_wake_mode.h"

#include <cstdio>

using namespace BooWakeMode;

static int failures = 0;
#define CHECK(cond)                                                \
    do {                                                           \
        if (!(cond)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                            \
        }                                                          \
    } while (0)

int main() {
    // Clamp: valid values stay, everything else is the old behaviour
    CHECK(Clamp(0) == kOff);
    CHECK(Clamp(1) == kAlways);
    CHECK(Clamp(2) == kUsbOnly);
    CHECK(Clamp(-1) == kAlways);
    CHECK(Clamp(3) == kAlways);
    CHECK(Clamp(255) == kAlways);

    // Allowed
    CHECK(!Allowed(kOff, true));
    CHECK(!Allowed(kOff, false));
    CHECK(Allowed(kAlways, true));
    CHECK(Allowed(kAlways, false));
    CHECK(Allowed(kUsbOnly, true));
    CHECK(!Allowed(kUsbOnly, false));
    CHECK(Allowed(7, false));  // unknown -> always

    // Decide
    CHECK(Decide(true, true, true) == Action::kNone);
    CHECK(Decide(false, false, true) == Action::kNone);
    CHECK(Decide(true, false, true) == Action::kStop);
    CHECK(Decide(true, false, false) == Action::kStop);  // also in a conversation
    CHECK(Decide(false, true, true) == Action::kStart);
    CHECK(Decide(false, true, false) == Action::kNone);  // the next idle starts it

    // Mode 2: unplug and plug in again
    bool allowed = Allowed(kUsbOnly, true);
    bool now = Allowed(kUsbOnly, false);
    CHECK(Decide(allowed, now, true) == Action::kStop);
    allowed = now;
    now = Allowed(kUsbOnly, true);
    CHECK(Decide(allowed, now, true) == Action::kStart);

    if (failures == 0) {
        printf("All wake mode tests passed\n");
        return 0;
    }
    printf("%d failure(s)\n", failures);
    return 1;
}
