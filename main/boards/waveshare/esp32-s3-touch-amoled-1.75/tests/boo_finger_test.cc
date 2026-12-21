// Host test of the fingerprint protocol against a simulated sensor, without ESP-IDF:
//   g++ -std=c++17 -Wall -Wextra -I.. boo_finger_test.cc -o /tmp/boo_finger_test && /tmp/boo_finger_test
#include "boo_finger_core.h"

#include <cstdio>
#include <cstdlib>
#include <deque>
#include <set>

using namespace BooFingerProto;

static int failures = 0;
#define CHECK(cond)                                                         \
    do {                                                                    \
        if (!(cond)) {                                                      \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            failures++;                                                     \
        }                                                                   \
    } while (0)

// Answer packet as the sensor sends it
static std::vector<uint8_t> Ack(const std::vector<uint8_t>& data) {
    const uint16_t length = static_cast<uint16_t>(data.size() + 2);
    std::vector<uint8_t> p = {0xEF, 0x01, 0xFF, 0xFF, 0xFF, 0xFF, kPidAck,
                              static_cast<uint8_t>(length >> 8), static_cast<uint8_t>(length)};
    p.insert(p.end(), data.begin(), data.end());
    const uint16_t sum = Checksum(p.data() + 6, p.size() - 6);
    p.push_back(sum >> 8);
    p.push_back(sum & 0xFF);
    return p;
}

// Simulated sensor with a virtual clock. Answers commands like the Hi-Link manual describes.
class SimSensor : public Link {
public:
    bool present = true;
    int capacity = 50;
    std::set<int> stored;
    int enroll_count = 4;
    bool feature_fail_once = false;    // 07 02 n in the second capture
    bool duplicate = false;            // 27 05 F1
    bool never_lifted = false;         // Sensor waits for ever (to test cancel and silence)
    bool endless_retries = false;      // Answers "try again" every 5 s for ever
    int identify_match = -1;           // Slot that is "on the sensor", -1 unknown
    bool identify_timeout = false;
    int writes = 0;
    int commands = 0;
    std::vector<uint8_t> last_command;
    bool garbage_first = true;  // 0x55 after power on

    int64_t now = 0;

    void Write(const std::vector<uint8_t>& bytes) override {
        writes++;
        if (!present) {
            return;
        }
        // Check the packet like the sensor would
        CHECK(bytes.size() >= 12);
        CHECK(bytes[0] == 0xEF && bytes[1] == 0x01);
        const uint16_t sum = Checksum(bytes.data() + 6, bytes.size() - 8);
        CHECK(((bytes[bytes.size() - 2] << 8) | bytes.back()) == sum);
        const uint16_t length = (bytes[7] << 8) | bytes[8];
        CHECK(length == bytes.size() - 9);
        commands++;
        last_command = bytes;
        const uint8_t cmd = bytes[9];
        auto param = [&](size_t i) { return bytes[10 + i]; };
        if (garbage_first) {
            garbage_first = false;
            Queue(0, {0x55, 0x00, 0xEF});
        }
        switch (cmd) {
            case kCmdHandShake:
            case kCmdSleep:
            case kCmdControlBLN:
                Queue(5, Ack({0x00}));
                break;
            case kCmdReadSysPara: {
                std::vector<uint8_t> d = {0x00, 0, 4, 0x07, 0x00, uint8_t(capacity >> 8),
                                          uint8_t(capacity), 0, 18, 0xFF, 0xFF, 0xFF, 0xFF, 0,
                                          2, 0, 6};
                Queue(5, Ack(d));
                break;
            }
            case kCmdReadIndexTable: {
                std::vector<uint8_t> d(33, 0);
                const int page = param(0);
                for (int id : stored) {
                    if (id / 256 == page) {
                        d[1 + (id % 256) / 8] |= 1 << (id % 8);
                    }
                }
                Queue(5, Ack(d));
                break;
            }
            case kCmdDeletChar: {
                const int id = (param(0) << 8) | param(1);
                stored.erase(id);
                Queue(20, Ack({0x00}));
                break;
            }
            case kCmdEmpty:
                stored.clear();
                Queue(50, Ack({0x00}));
                break;
            case kCmdCancel:
                pending.clear();
                Queue(5, Ack({0x00}));
                break;
            case kCmdAutoEnroll: {
                const int id = (param(0) << 8) | param(1);
                const int count = param(2);
                const uint16_t flags = (param(3) << 8) | param(4);
                CHECK(count == enroll_count);
                CHECK(flags == kEnrollFlags);
                if (id >= capacity) {
                    Queue(5, Ack({0x0B, 0x00, 0x00}));
                    break;
                }
                Queue(5, Ack({0x00, 0x00, 0x00}));
                if (endless_retries) {
                    for (int i = 0; i < 40; i++) {
                        Queue(5000, Ack({0x07, 0x02, 0x01}));
                    }
                    break;
                }
                if (never_lifted) {
                    Queue(800, Ack({0x00, 0x01, 0x01}));
                    break;  // ... and nothing more
                }
                for (int n = 1; n <= count; n++) {
                    Queue(800, Ack({0x00, 0x01, uint8_t(n)}));
                    if (feature_fail_once && n == 2) {
                        feature_fail_once = false;
                        Queue(100, Ack({0x07, 0x02, uint8_t(n)}));
                        Queue(800, Ack({0x00, 0x01, uint8_t(n)}));
                    }
                    Queue(100, Ack({0x00, 0x02, uint8_t(n)}));
                    if (n < count) {
                        Queue(600, Ack({0x00, 0x03, uint8_t(n)}));
                    }
                }
                Queue(100, Ack({0x00, 0x04, 0xF0}));
                if (duplicate) {
                    Queue(100, Ack({0x27, 0x05, 0xF1}));
                    break;
                }
                Queue(100, Ack({0x00, 0x05, 0xF1}));
                Queue(100, Ack({0x00, 0x06, 0xF2}));
                enroll_target = id;
                break;
            }
            case kCmdAutoIdentify: {
                CHECK(param(1) == 0xFF && param(2) == 0xFF);
                if (stored.empty()) {
                    Queue(5, Ack({0x24, 0x00, 0, 0, 0, 0}));
                    break;
                }
                Queue(5, Ack({0x00, 0x00, 0, 0, 0, 0}));
                if (identify_timeout) {
                    Queue(5000, Ack({0x26, 0x00, 0, 0, 0, 0}));
                    break;
                }
                Queue(300, Ack({0x00, 0x01, 0, 0, 0, 0}));
                if (identify_match >= 0) {
                    Queue(200, Ack({0x00, 0x05, uint8_t(identify_match >> 8),
                                    uint8_t(identify_match), 0, 120}));
                } else {
                    Queue(200, Ack({0x09, 0x05, 0, 0, 0, 0}));
                }
                break;
            }
            default:
                Queue(5, Ack({0x01}));
        }
    }

    int Read(uint8_t* buffer, size_t size, int timeout_ms) override {
        const int64_t until = now + timeout_ms;
        if (pending.empty() || pending.front().at > until) {
            now = until;
            return 0;
        }
        if (pending.front().at > now) {
            now = pending.front().at;
        }
        size_t n = 0;
        while (n < size && !pending.empty() && pending.front().at <= now) {
            buffer[n++] = pending.front().byte;
            pending.pop_front();
            if (pending.empty() || pending.front().at > now) {
                break;
            }
        }
        // Completed enrollment is stored when its last byte has been delivered
        if (pending.empty() && enroll_target >= 0) {
            stored.insert(enroll_target);
            enroll_target = -1;
        }
        return static_cast<int>(n);
    }

    void DropInput() override {
        // Only what has already arrived
        while (!pending.empty() && pending.front().at <= now) {
            pending.pop_front();
        }
    }

    int64_t NowMs() override { return now; }

private:
    struct Byte {
        int64_t at;
        uint8_t byte;
    };
    std::deque<Byte> pending;
    int enroll_target = -1;
    int64_t last_at = 0;

    void Queue(int delay_ms, const std::vector<uint8_t>& bytes) {
        int64_t at = std::max(now, pending.empty() ? now : pending.back().at) + delay_ms;
        for (uint8_t b : bytes) {
            pending.push_back({at, b});
        }
    }
};

static void TestBuildAndChecksum() {
    // Examples printed in the Hi-Link manual
    auto hs = Build(kCmdHandShake);
    const std::vector<uint8_t> expect = {0xEF, 0x01, 0xFF, 0xFF, 0xFF, 0xFF,
                                         0x01, 0x00, 0x03, 0x35, 0x00, 0x39};
    CHECK(hs == expect);
    auto sleep = Build(kCmdSleep);
    CHECK(sleep[10] == 0x00 && sleep[11] == 0x37);
    auto empty = Build(kCmdEmpty);
    CHECK(empty[10] == 0x00 && empty[11] == 0x11);
    auto sys = Build(kCmdReadSysPara);
    CHECK(sys[10] == 0x00 && sys[11] == 0x13);
    auto count = Build(kCmdValidTempleteNum);
    CHECK(count[10] == 0x00 && count[11] == 0x21);
    // AutoEnroll: length 0008
    auto enroll = Build(kCmdAutoEnroll, {0x00, 0x03, 0x04, 0x00, 0x18});
    CHECK(enroll.size() == 17);
    CHECK(enroll[7] == 0x00 && enroll[8] == 0x08);
    const uint16_t sum = 0x01 + 0x08 + 0x31 + 0x03 + 0x04 + 0x18;
    CHECK(((enroll[15] << 8) | enroll[16]) == sum);
    // ControlBLN: length 0007
    auto led = Build(kCmdControlBLN, {kLedBreathe, kBlue, kBlue, 0});
    CHECK(led[7] == 0x00 && led[8] == 0x07);
    // Checksum keeps 16 bits only
    std::vector<uint8_t> many(300, 0xFF);
    CHECK(Checksum(many.data(), many.size()) == ((300 * 0xFF) & 0xFFFF));
}

static void TestParser() {
    Parser parser;
    Packet packet;
    // Garbage, a broken packet, then a good one
    std::vector<uint8_t> stream = {0x55, 0xEF, 0x00, 0xEF};
    auto bad = Ack({0x00, 0x01, 0x02});
    bad.back() ^= 0x01;
    stream.insert(stream.end(), bad.begin(), bad.end());
    auto good = Ack({0x00, 0x05, 0x00, 0x03, 0x00, 0x78});
    stream.insert(stream.end(), good.begin(), good.end());
    int found = 0;
    for (uint8_t b : stream) {
        if (parser.Feed(b, packet)) {
            found++;
        }
    }
    CHECK(found == 1);
    CHECK(parser.errors() == 1);
    CHECK(packet.pid == kPidAck);
    CHECK(packet.data.size() == 6);
    CHECK(packet.Word(2) == 3 && packet.Word(4) == 120);
    // Header "EF EF 01" resynchronises
    Parser p2;
    std::vector<uint8_t> s2 = {0xEF};
    auto ok = Ack({0x00});
    s2.insert(s2.end(), ok.begin(), ok.end());
    found = 0;
    for (uint8_t b : s2) {
        found += p2.Feed(b, packet) ? 1 : 0;
    }
    CHECK(found == 1 && packet.Confirm() == 0);
}

static void TestTracker() {
    EnrollTracker t;
    t.Start(3, 4);
    // Contract: at once id, step 1, place
    CHECK(t.progress().id == 3 && t.progress().step == 1 && t.progress().of == 4);
    CHECK(t.progress().state == EnrollState::kPlace);
    CHECK(!t.OnReply(0, 0, 0));
    CHECK(t.progress().state == EnrollState::kPlace && t.progress().step == 1);
    CHECK(!t.OnReply(0, 1, 1));
    CHECK(!t.OnReply(0, 2, 1));
    CHECK(t.progress().state == EnrollState::kLift);
    CHECK(!t.OnReply(0, 3, 1));
    CHECK(t.progress().state == EnrollState::kPlace && t.progress().step == 2);
    CHECK(!t.OnReply(0x07, 2, 2));
    CHECK(t.progress().state == EnrollState::kPlace && t.progress().msg == "Nochmal auflegen");
    CHECK(t.OnReply(0x26, 1, 2));
    CHECK(t.progress().state == EnrollState::kFail && t.progress().msg == "Zeit abgelaufen");
    t.Start(1, 4);
    CHECK(t.OnReply(0x0B, 0, 0));
    CHECK(t.progress().state == EnrollState::kFail);
}

static void TestAbsent() {
    SimSensor sim;
    sim.present = false;
    Core core(sim);
    CHECK(!core.Probe());
    CHECK(sim.writes == kProbeTries);
    // Short: the board does nothing more after this
    CHECK(sim.now <= kProbeTries * kProbeTimeoutMs);
    printf("absent: %d handshakes, %lld ms\n", sim.writes, (long long)sim.now);
    SimSensor warm;
    warm.present = false;
    Core core2(warm);
    CHECK(!core2.Probe(kProbeTriesWarm, kProbeTimeoutWarmMs));
    CHECK(warm.writes == kProbeTriesWarm);
    CHECK(warm.now <= kProbeTriesWarm * kProbeTimeoutWarmMs);
}

static void TestPresent() {
    SimSensor sim;
    sim.capacity = 300;
    sim.stored = {0, 3, 255, 256, 299};
    Core core(sim);
    CHECK(core.Probe());
    CHECK(core.ReadCapacity() == 300);
    std::vector<int> ids;
    CHECK(core.ReadIds(300, ids));
    CHECK((ids == std::vector<int>{0, 3, 255, 256, 299}));
    CHECK(core.Delete(3) == 0);
    CHECK(core.ReadIds(300, ids) && ids.size() == 4);
    CHECK(core.Led(kLedOn, kGreen) == 0);
    CHECK(sim.last_command[10] == kLedOn && sim.last_command[11] == kGreen);
    CHECK(core.Sleep() == 0);
    CHECK(core.Clear() == 0);
    CHECK(core.ReadIds(300, ids) && ids.empty());
}

static void TestEnroll() {
    SimSensor sim;
    sim.feature_fail_once = true;
    Core core(sim);
    std::vector<EnrollProgress> seen;
    auto result = core.Enroll(3, kEnrollCount, [] { return false; },
                              [&](const EnrollProgress& p) { seen.push_back(p); });
    CHECK(result.state == EnrollState::kDone);
    CHECK(result.step == kEnrollCount && result.of == kEnrollCount && result.id == 3);
    CHECK(sim.stored.count(3) == 1);
    // Saw place and lift for every capture, and the retry
    int lifts = 0;
    bool retry = false;
    int max_step = 0;
    for (auto& p : seen) {
        lifts += p.state == EnrollState::kLift && p.msg == "Finger anheben";
        retry |= p.msg == "Nochmal auflegen";
        max_step = std::max(max_step, p.step);
    }
    CHECK(lifts == kEnrollCount - 1);
    CHECK(retry);
    CHECK(max_step == kEnrollCount);
    printf("enroll: %zu updates, %lld ms\n", seen.size(), (long long)sim.now);
}

static void TestEnrollDuplicateAndRange() {
    SimSensor sim;
    sim.duplicate = true;
    Core core(sim);
    auto r = core.Enroll(1, kEnrollCount, nullptr, nullptr);
    CHECK(r.state == EnrollState::kFail && r.msg == "Finger schon angelernt");
    CHECK(sim.last_command[9] == kCmdCancel);  // Sensor is stopped after a failure
    SimSensor sim2;
    sim2.capacity = 10;
    Core core2(sim2);
    r = core2.Enroll(20, kEnrollCount, nullptr, nullptr);
    CHECK(r.state == EnrollState::kFail && r.msg == "Platz ungültig");
}

static void TestEnrollCancelAndSilence() {
    SimSensor sim;
    sim.never_lifted = true;
    Core core(sim);
    int polls = 0;
    auto r = core.Enroll(2, kEnrollCount, [&] { return ++polls > 30; }, nullptr);
    CHECK(r.state == EnrollState::kFail && r.msg == "Abgebrochen");
    CHECK(sim.last_command[9] == kCmdCancel);
    CHECK(sim.stored.empty());
    // Nobody cancels: Boo gives up after the silence limit
    SimSensor sim2;
    sim2.never_lifted = true;
    Core core2(sim2);
    r = core2.Enroll(2, kEnrollCount, nullptr, nullptr);
    CHECK(r.state == EnrollState::kFail && r.msg == "Zeit abgelaufen");
    CHECK(sim2.now >= kEnrollSilenceMs && sim2.now < kEnrollSilenceMs + 5000);
    // Answers keep coming but it never ends: total limit
    SimSensor sim4;
    sim4.endless_retries = true;
    Core core4(sim4);
    r = core4.Enroll(2, kEnrollCount, nullptr, nullptr);
    CHECK(r.state == EnrollState::kFail && r.msg == "Zeit abgelaufen");
    CHECK(sim4.now >= kEnrollTotalMs && sim4.now < kEnrollTotalMs + 3000);
    CHECK(sim4.last_command[9] == kCmdCancel);
    // Sensor gone in the middle: no first answer
    SimSensor sim3;
    sim3.present = false;
    Core core3(sim3);
    r = core3.Enroll(2, kEnrollCount, nullptr, nullptr);
    CHECK(r.state == EnrollState::kFail && r.msg == "Sensor antwortet nicht");
    CHECK(sim3.now < 3000);
}

static void TestIdentify() {
    SimSensor sim;
    sim.stored = {0, 3};
    sim.identify_match = 3;
    Core core(sim);
    auto r = core.Identify();
    CHECK(r.kind == IdentifyResult::kMatch && r.id == 3 && r.score == 120);
    CHECK(sim.last_command[10] == kIdentifyLevel);
    // Cancelled (an enrollment comes): nothing reported, sensor stopped
    int polls = 0;
    r = core.Identify([&] { return ++polls > 1; });
    CHECK(r.kind == IdentifyResult::kNothing);
    CHECK(sim.last_command[9] == kCmdCancel);
    sim.identify_match = -1;
    r = core.Identify();
    CHECK(r.kind == IdentifyResult::kUnknown);
    sim.identify_timeout = true;
    r = core.Identify();
    CHECK(r.kind == IdentifyResult::kNothing);
    sim.stored.clear();
    r = core.Identify();
    CHECK(r.kind == IdentifyResult::kUnknown);  // Nobody enrolled: unknown finger
    SimSensor gone;
    gone.present = false;
    Core core2(gone);
    r = core2.Identify();
    CHECK(r.kind == IdentifyResult::kError);
}

int main() {
    TestBuildAndChecksum();
    TestParser();
    TestTracker();
    TestAbsent();
    TestPresent();
    TestEnroll();
    TestEnrollDuplicateAndRange();
    TestEnrollCancelAndSilence();
    TestIdentify();
    if (failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d FAILURES\n", failures);
    return 1;
}
