#ifndef BOO_FINGER_CORE_H
#define BOO_FINGER_CORE_H

// Protocol of the Hi-Link HLK-ZW fingerprint modules (ZW101, ZW0623, ZW0922, ...), without any
// ESP-IDF dependency so that it can be tested on the PC (tests/boo_finger_test.cc).
//
// Bestaetigt aus dem Hi-Link-Handbuch "Fingerprint module product user manual, V1.1
// (communication protocol)" (Shenzhen Hi-Link), mitgeliefert in
// github.com/GavinnnTann/HLK-ZW-Fingerprint-Sensor/extras:
//  - Paket: EF 01 | Adresse FF FF FF FF | Kennung (01 Befehl, 07 Antwort) | Laenge (2 Byte,
//    zaehlt Befehl/Daten + 2 Byte Pruefsumme) | Daten | Pruefsumme (2 Byte). Alles big endian.
//  - Pruefsumme = Summe aller Bytes von der Kennung bis vor die Pruefsumme, nur 16 Bit.
//    (Beispiele im Handbuch: HandShake 35H -> 0039H, Sleep 33H -> 0037H, Empty 0DH -> 0011H.)
//  - PS_HandShake 35H, PS_ReadSysPara 0FH (16 Byte, Kapazitaet bei Offset 4), PS_ReadIndexTable
//    1FH (Seite n = Plaetze 256n..256n+255, 32 Byte), PS_DeletChar 0CH (Platz, Anzahl),
//    PS_Empty 0DH, PS_ValidTempleteNum 1DH, PS_Sleep 33H, PS_Cancel 30H.
//  - PS_AutoEnroll 31H (Platz 2 Byte, Anzahl 1 Byte, Schalter 2 Byte). Antworten jeweils
//    Bestaetigung, Param1 (Schritt), Param2 (Durchgang n oder F0/F1/F2):
//    00 00 00 geprueft; 00 01 n Bild; 00 02 n Merkmale (07 02 n: nochmal); 00 03 n Finger weg;
//    00 04 F0 zusammengefuehrt; 00 05 F1 nicht doppelt (27 05 F1 doppelt); 00 06 F2 gespeichert.
//  - PS_AutoIdentify 32H (Stufe 1 Byte, Platz 2 Byte, FFFF = alle, Schalter 2 Byte). Antworten
//    Bestaetigung, Param, Platz (2), Wert (2): 00 00 geprueft; 00 01 Bild; 00 05 gefunden,
//    09 05 unbekannt; 24 00 leere Datenbank; 26 Zeitueberschreitung.
//  - PS_ControlBLN 3CH (Funktion 1 Atmen, 2 Blinken, 3 an, 4 aus, 5 auf-, 6 abblenden;
//    Startfarbe, Endfarbe, Wiederholungen); Farbe bit0 blau, bit1 gruen, bit2 rot.
//  - 57600 Baud 8N1 ab Werk; nach dem Einschalten sendet das Modul ein 0x55.
//  - WAKEUP/TOUCH_OUT: 1 = Finger liegt auf, 0 = kein Finger (HLK-ZW101-Datenblatt, Pin 2,
//    "Wake-up IRQ (true:1, false:0)"). Laut Handbuch 4.5 wirkt der Pin erst, nachdem das Modul
//    mit PS_Sleep schlafen gelegt wurde.
// Laut der Community-Bibliothek (GavinnnTann) ist in der Index-Tabelle Byte i/8, Bit i%8
// (niedrigstes Bit zuerst) der Platz i; das Handbuch sagt nur "1 Bit je Platz".
//
// Unbestaetigt (Konstanten unten):
//  - Ob ein schlafendes Modul (MCU_3.3V bleibt an) auf UART aufwacht. Boo schickt deshalb vor
//    jedem Befehl einige Handshakes (kWakeTries).
//  - Die "Stufe" bei PS_AutoIdentify (kIdentifyLevel): das Handbuch nennt dort nur "Score level"
//    ohne Wertebereich; der Systemparameter ScoreLevel hat 28 Stufen (1..28), ab Werk 0x12 = 18.
//    Boo nimmt deshalb 18. (M5Stack laesst bei seinem Modul nur 0..1 zu.)
//  - Die interne Zeitgrenze der Auto-Befehle (Boo bricht nach kEnrollSilenceMs ohne Antwort
//    bzw. kEnrollTotalMs insgesamt selbst ab).
//  - Speziell fuer den ZW0922 gibt es kein eigenes Protokollhandbuch, er gehoert laut Hi-Link
//    zur selben Familie.

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace BooFingerProto {

constexpr uint8_t kPidCommand = 0x01;
constexpr uint8_t kPidAck = 0x07;

constexpr uint8_t kCmdDeletChar = 0x0C;
constexpr uint8_t kCmdEmpty = 0x0D;
constexpr uint8_t kCmdReadSysPara = 0x0F;
constexpr uint8_t kCmdValidTempleteNum = 0x1D;
constexpr uint8_t kCmdReadIndexTable = 0x1F;
constexpr uint8_t kCmdCancel = 0x30;
constexpr uint8_t kCmdAutoEnroll = 0x31;
constexpr uint8_t kCmdAutoIdentify = 0x32;
constexpr uint8_t kCmdSleep = 0x33;
constexpr uint8_t kCmdHandShake = 0x35;
constexpr uint8_t kCmdControlBLN = 0x3C;

// Confirmation codes used below
constexpr uint8_t kOk = 0x00;
constexpr uint8_t kErrFeature = 0x07;
constexpr uint8_t kErrNotFound = 0x09;
constexpr uint8_t kErrIdRange = 0x0B;
constexpr uint8_t kErrFlash = 0x18;
constexpr uint8_t kErrFull = 0x1F;
constexpr uint8_t kErrSlotUsed = 0x22;
constexpr uint8_t kErrTemplateEmpty = 0x23;
constexpr uint8_t kErrDatabaseEmpty = 0x24;
constexpr uint8_t kErrCount = 0x25;
constexpr uint8_t kErrTimeout = 0x26;
constexpr uint8_t kErrDuplicate = 0x27;

// LED (PS_ControlBLN)
constexpr uint8_t kLedBreathe = 1;
constexpr uint8_t kLedFlash = 2;
constexpr uint8_t kLedOn = 3;
constexpr uint8_t kLedOff = 4;
constexpr uint8_t kBlue = 0x01;
constexpr uint8_t kGreen = 0x02;
constexpr uint8_t kRed = 0x04;

// Settings
constexpr int kDefaultCapacity = 50;  // If PS_ReadSysPara gives nothing usable
constexpr int kMaxCapacity = 1024;
constexpr int kEnrollCount = 4;  // Captures per finger
// bit3 overwrite a used slot (the app picks the slot), bit4 refuse a finger that is already
// stored; finger has to be lifted between captures, report every step, LED stays as set by Boo
constexpr uint16_t kEnrollFlags = (1 << 3) | (1 << 4);
constexpr uint16_t kIdentifyFlags = 0x0000;
constexpr uint8_t kIdentifyLevel = 18;  // unbestaetigt, siehe oben
// After power on the sensor is awake. After a restart or deep sleep it may still sleep from
// before (its supply stays on), so try longer then.
constexpr int kProbeTries = 3;
constexpr int kProbeTimeoutMs = 150;
constexpr int kProbeTriesWarm = 8;
constexpr int kProbeTimeoutWarmMs = 200;
constexpr int kWakeTries = 4;  // unbestaetigt, siehe oben
constexpr int kReplyTimeoutMs = 300;
constexpr int kEnrollSilenceMs = 60000;
constexpr int kEnrollTotalMs = 100000;  // The server gives up after 120 s
constexpr int kIdentifyTimeoutMs = 12000;
constexpr int kCancelTimeoutMs = 1000;

inline uint16_t Checksum(const uint8_t* bytes, size_t size) {
    uint32_t sum = 0;
    for (size_t i = 0; i < size; i++) {
        sum += bytes[i];
    }
    return static_cast<uint16_t>(sum & 0xFFFF);
}

// Command packet with header, address, length and checksum
inline std::vector<uint8_t> Build(uint8_t command, const std::vector<uint8_t>& params = {}) {
    const uint16_t length = static_cast<uint16_t>(1 + params.size() + 2);
    std::vector<uint8_t> packet = {0xEF, 0x01, 0xFF, 0xFF, 0xFF, 0xFF, kPidCommand,
                                   static_cast<uint8_t>(length >> 8),
                                   static_cast<uint8_t>(length & 0xFF), command};
    packet.insert(packet.end(), params.begin(), params.end());
    const uint16_t sum = Checksum(packet.data() + 6, packet.size() - 6);
    packet.push_back(static_cast<uint8_t>(sum >> 8));
    packet.push_back(static_cast<uint8_t>(sum & 0xFF));
    return packet;
}

struct Packet {
    uint8_t pid = 0;
    std::vector<uint8_t> data;  // Confirmation code and parameters, without the checksum
    uint8_t Confirm() const { return data.empty() ? 0xFF : data[0]; }
    uint8_t At(size_t i) const { return i < data.size() ? data[i] : 0; }
    uint16_t Word(size_t i) const { return static_cast<uint16_t>((At(i) << 8) | At(i + 1)); }
};

// Finds packets in the byte stream. Stray bytes (like the 0x55 after power on) are skipped,
// packets with a wrong checksum dropped.
class Parser {
public:
    // Returns true when a complete, valid packet was read into "out"
    bool Feed(uint8_t byte, Packet& out) {
        switch (pos_) {
            case 0:
                pos_ = byte == 0xEF ? 1 : 0;
                return false;
            case 1:
                pos_ = byte == 0x01 ? 2 : (byte == 0xEF ? 1 : 0);
                return false;
            case 2:
            case 3:
            case 4:
            case 5:
                pos_ = byte == 0xFF ? pos_ + 1 : (byte == 0xEF ? 1 : 0);
                return false;
            case 6:
                pid_ = byte;
                pos_ = 7;
                return false;
            case 7:
                length_ = byte << 8;
                pos_ = 8;
                return false;
            case 8:
                length_ |= byte;
                if (length_ < 3 || length_ > 300) {
                    errors_++;
                    pos_ = 0;
                    return false;
                }
                body_.clear();
                pos_ = 9;
                return false;
            default:
                body_.push_back(byte);
                if (body_.size() < length_) {
                    return false;
                }
                pos_ = 0;
                {
                    uint32_t sum = pid_ + (length_ >> 8) + (length_ & 0xFF);
                    for (size_t i = 0; i + 2 < body_.size(); i++) {
                        sum += body_[i];
                    }
                    const uint16_t sent =
                        static_cast<uint16_t>((body_[body_.size() - 2] << 8) | body_.back());
                    if ((sum & 0xFFFF) != sent) {
                        errors_++;
                        return false;
                    }
                }
                out.pid = pid_;
                out.data.assign(body_.begin(), body_.end() - 2);
                return true;
        }
    }

    void Reset() { pos_ = 0; }
    int errors() const { return errors_; }

private:
    int pos_ = 0;
    uint8_t pid_ = 0;
    uint16_t length_ = 0;
    std::vector<uint8_t> body_;
    int errors_ = 0;
};

// The serial line. On the device a UART, in the test a simulated sensor.
class Link {
public:
    virtual ~Link() = default;
    virtual void Write(const std::vector<uint8_t>& bytes) = 0;
    // Waits up to timeout_ms for at least one byte, returns the number read (0 on timeout)
    virtual int Read(uint8_t* buffer, size_t size, int timeout_ms) = 0;
    virtual void DropInput() = 0;
    virtual int64_t NowMs() = 0;
};

enum class EnrollState { kIdle, kPlace, kLift, kDone, kFail };

inline const char* StateName(EnrollState state) {
    switch (state) {
        case EnrollState::kPlace:
            return "place";
        case EnrollState::kLift:
            return "lift";
        case EnrollState::kDone:
            return "done";
        case EnrollState::kFail:
            return "fail";
        default:
            return "idle";
    }
}

inline std::string ErrorText(uint8_t code) {
    switch (code) {
        case kErrIdRange:
            return "Platz ungültig";
        case kErrFlash:
            return "Speicherfehler";
        case kErrFull:
            return "Speicher voll";
        case kErrSlotUsed:
            return "Platz belegt";
        case kErrCount:
            return "Falsche Anzahl";
        case kErrTimeout:
            return "Zeit abgelaufen";
        case kErrDuplicate:
            return "Finger schon angelernt";
        case 0x0A:
            return "Zusammenführen fehlgeschlagen";
        case 0x31:
            return "Nicht erlaubt";
        default: {
            char text[24];
            snprintf(text, sizeof(text), "Fehler 0x%02X", code);
            return text;
        }
    }
}

// What the enroll answers of the sensor mean for the person in front of it
struct EnrollProgress {
    int id = -1;
    int step = 0;  // The capture that is running, 1..of; "of" when done
    int of = 0;
    EnrollState state = EnrollState::kIdle;
    std::string msg;
};

class EnrollTracker {
public:
    void Start(int id, int of) {
        progress_ = EnrollProgress();
        progress_.id = id;
        progress_.of = of;
        // As the contract asks: at once step 1, "place", never an old final state
        progress_.step = 1;
        progress_.state = EnrollState::kPlace;
        progress_.msg = "Finger auflegen";
    }

    void Fail(const std::string& msg) {
        progress_.state = EnrollState::kFail;
        progress_.msg = msg;
    }

    // Returns true once the enrollment has ended, successfully or not
    bool OnReply(uint8_t confirm, uint8_t step, uint8_t value) {
        auto& p = progress_;
        const int n = value >= 1 && value <= p.of ? value : p.step;
        switch (step) {
            case 0x00:
                if (confirm != kOk) {
                    Fail(ErrorText(confirm));
                    return true;
                }
                p.step = 1;
                p.state = EnrollState::kPlace;
                p.msg = "Finger auflegen";
                return false;
            case 0x01:  // Image taken
                if (confirm == kErrFeature) {
                    p.msg = "Nochmal auflegen";
                    return false;
                }
                if (confirm != kOk) {
                    Fail(ErrorText(confirm));
                    return true;
                }
                p.step = n;
                p.state = EnrollState::kPlace;
                p.msg = "Halten";
                return false;
            case 0x02:  // Features
                if (confirm == kErrFeature) {
                    p.step = n;
                    p.state = EnrollState::kPlace;
                    p.msg = "Nochmal auflegen";
                    return false;
                }
                if (confirm != kOk) {
                    Fail(ErrorText(confirm));
                    return true;
                }
                p.step = n;
                p.state = EnrollState::kLift;
                p.msg = n >= p.of ? "Speichern" : "Finger anheben";
                return false;
            case 0x03:  // Finger has left
                if (confirm != kOk) {
                    Fail(ErrorText(confirm));
                    return true;
                }
                if (n < p.of) {
                    p.step = n + 1;
                    p.state = EnrollState::kPlace;
                    p.msg = "Finger wieder auflegen";
                } else {
                    p.step = p.of;
                    p.state = EnrollState::kLift;
                    p.msg = "Speichern";
                }
                return false;
            case 0x04:  // Merged
            case 0x05:  // Duplicate check
                if (confirm != kOk) {
                    Fail(ErrorText(confirm));
                    return true;
                }
                p.step = p.of;
                p.state = EnrollState::kLift;
                p.msg = "Speichern";
                return false;
            case 0x06:  // Stored
                if (confirm != kOk) {
                    Fail(ErrorText(confirm == 0x01 ? kErrFlash : confirm));
                    return true;
                }
                p.step = p.of;
                p.state = EnrollState::kDone;
                p.msg = "Fertig";
                return true;
            default:
                if (confirm != kOk) {
                    Fail(ErrorText(confirm));
                    return true;
                }
                return false;
        }
    }

    const EnrollProgress& progress() const { return progress_; }

private:
    EnrollProgress progress_;
};

struct IdentifyResult {
    enum Kind { kNothing, kMatch, kUnknown, kError } kind = kNothing;
    int id = -1;
    int score = 0;
};

// Commands and multi-answer sequences on top of a Link. Not thread safe: one task owns it.
class Core {
public:
    explicit Core(Link& link) : link_(link) {}

    // Waits for the next valid answer packet
    bool Receive(Packet& packet, int timeout_ms) {
        const int64_t deadline = link_.NowMs() + timeout_ms;
        while (true) {
            while (buffered_pos_ < buffered_.size()) {
                if (parser_.Feed(buffered_[buffered_pos_++], packet) && packet.pid == kPidAck) {
                    return true;
                }
            }
            const int64_t left = deadline - link_.NowMs();
            if (left <= 0) {
                return false;
            }
            buffered_.resize(64);
            buffered_pos_ = 0;
            const int got = link_.Read(buffered_.data(), buffered_.size(),
                                       static_cast<int>(left));
            buffered_.resize(got > 0 ? got : 0);
        }
    }

    void Send(uint8_t command, const std::vector<uint8_t>& params = {}) {
        link_.Write(Build(command, params));
    }

    // Sends a command and returns its confirmation code, -1 without answer
    int Command(uint8_t command, const std::vector<uint8_t>& params = {},
                Packet* reply = nullptr, int timeout_ms = kReplyTimeoutMs) {
        Discard();
        Send(command, params);
        Packet packet;
        if (!Receive(packet, timeout_ms)) {
            return -1;
        }
        if (reply != nullptr) {
            *reply = packet;
        }
        return packet.Confirm();
    }

    // Is a sensor there? Short, so that Boo starts as fast as without one.
    bool Probe(int tries = kProbeTries, int timeout_ms = kProbeTimeoutMs) {
        for (int i = 0; i < tries; i++) {
            if (Command(kCmdHandShake, {}, nullptr, timeout_ms) == kOk) {
                return true;
            }
        }
        return false;
    }

    // Before a command after PS_Sleep
    bool Wake() {
        for (int i = 0; i < kWakeTries; i++) {
            if (Command(kCmdHandShake, {}, nullptr, kProbeTimeoutMs) == kOk) {
                return true;
            }
        }
        return false;
    }

    int ReadCapacity() {
        Packet reply;
        if (Command(kCmdReadSysPara, {}, &reply) != kOk || reply.data.size() < 17) {
            return kDefaultCapacity;
        }
        const int capacity = reply.Word(1 + 4);
        return capacity > 0 && capacity <= kMaxCapacity ? capacity : kDefaultCapacity;
    }

    bool ReadIds(int capacity, std::vector<int>& ids) {
        std::vector<int> found;
        for (int page = 0; page * 256 < capacity; page++) {
            Packet reply;
            if (Command(kCmdReadIndexTable, {static_cast<uint8_t>(page)}, &reply) != kOk ||
                reply.data.size() < 33) {
                return false;
            }
            for (int bit = 0; bit < 256 && page * 256 + bit < capacity; bit++) {
                if (reply.data[1 + bit / 8] & (1 << (bit % 8))) {
                    found.push_back(page * 256 + bit);
                }
            }
        }
        ids = found;
        return true;
    }

    int Delete(int id) {
        return Command(kCmdDeletChar, {static_cast<uint8_t>(id >> 8), static_cast<uint8_t>(id),
                                       0x00, 0x01},
                       nullptr, 1000);
    }

    int Clear() { return Command(kCmdEmpty, {}, nullptr, 3000); }

    int Sleep() { return Command(kCmdSleep); }

    int Led(uint8_t mode, uint8_t color, uint8_t loops = 0) {
        return Command(kCmdControlBLN, {mode, color, color, loops});
    }

    // Runs PS_AutoEnroll to the end. cancelled() is asked about every 100 ms,
    // progress() gets every change.
    EnrollProgress Enroll(int id, int of, const std::function<bool()>& cancelled,
                          const std::function<void(const EnrollProgress&)>& progress) {
        EnrollTracker tracker;
        tracker.Start(id, of);
        Discard();
        Send(kCmdAutoEnroll, {static_cast<uint8_t>(id >> 8), static_cast<uint8_t>(id),
                              static_cast<uint8_t>(of), static_cast<uint8_t>(kEnrollFlags >> 8),
                              static_cast<uint8_t>(kEnrollFlags & 0xFF)});
        int64_t last_answer = link_.NowMs();
        const int64_t give_up = last_answer + kEnrollTotalMs;
        bool first = true;
        while (true) {
            if (cancelled && cancelled()) {
                StopAuto();
                tracker.Fail("Abgebrochen");
                break;
            }
            if (link_.NowMs() >= give_up) {
                StopAuto();
                tracker.Fail("Zeit abgelaufen");
                break;
            }
            Packet packet;
            if (!Receive(packet, 100)) {
                const int64_t silent = link_.NowMs() - last_answer;
                if ((first && silent > 2 * kReplyTimeoutMs + 400) || silent > kEnrollSilenceMs) {
                    StopAuto();
                    tracker.Fail(first ? "Sensor antwortet nicht" : "Zeit abgelaufen");
                    break;
                }
                continue;
            }
            first = false;
            last_answer = link_.NowMs();
            if (packet.data.size() < 3) {
                // Short answer: the command itself was refused
                tracker.Fail(ErrorText(packet.Confirm()));
                break;
            }
            const bool ended = tracker.OnReply(packet.At(0), packet.At(1), packet.At(2));
            if (progress) {
                progress(tracker.progress());
            }
            if (ended) {
                if (tracker.progress().state == EnrollState::kFail) {
                    StopAuto();  // Make sure the sensor does not wait for a finger any more
                }
                break;
            }
        }
        if (progress) {
            progress(tracker.progress());
        }
        return tracker.progress();
    }

    IdentifyResult Identify(const std::function<bool()>& cancelled = nullptr) {
        IdentifyResult result;
        Discard();
        Send(kCmdAutoIdentify, {kIdentifyLevel, 0xFF, 0xFF,
                                static_cast<uint8_t>(kIdentifyFlags >> 8),
                                static_cast<uint8_t>(kIdentifyFlags & 0xFF)});
        const int64_t deadline = link_.NowMs() + kIdentifyTimeoutMs;
        bool first = true;
        const int64_t start = link_.NowMs();
        while (link_.NowMs() < deadline) {
            if (cancelled && cancelled()) {
                StopAuto();
                return result;
            }
            Packet packet;
            if (!Receive(packet, 100)) {
                if (first && link_.NowMs() - start > 2 * kReplyTimeoutMs + 400) {
                    result.kind = IdentifyResult::kError;
                    return result;
                }
                continue;
            }
            first = false;
            const uint8_t confirm = packet.Confirm();
            const uint8_t step = packet.At(1);
            if (confirm == kErrDatabaseEmpty || (step == 0x05 && confirm == kErrNotFound) ||
                (confirm == kErrNotFound)) {
                result.kind = IdentifyResult::kUnknown;
                return result;
            }
            if (step == 0x05 && confirm == kOk) {
                result.kind = IdentifyResult::kMatch;
                result.id = packet.Word(2);
                result.score = packet.Word(4);
                return result;
            }
            if (confirm == kErrTimeout) {
                return result;  // Nobody put a finger on it
            }
            if (confirm != kOk) {
                result.kind = IdentifyResult::kError;
                return result;
            }
        }
        StopAuto();
        return result;
    }

    int parse_errors() const { return parser_.errors(); }

private:
    // PS_Cancel, then wait for its own short answer; the auto command may answer first
    void StopAuto() {
        Send(kCmdCancel);
        const int64_t deadline = link_.NowMs() + kCancelTimeoutMs;
        Packet packet;
        while (link_.NowMs() < deadline) {
            if (Receive(packet, 100) && packet.data.size() == 1) {
                break;
            }
        }
        Discard();
    }

    void Discard() {
        link_.DropInput();
        buffered_.clear();
        buffered_pos_ = 0;
        parser_.Reset();
    }

    Link& link_;
    Parser parser_;
    std::vector<uint8_t> buffered_;
    size_t buffered_pos_ = 0;
};

}  // namespace BooFingerProto

#endif  // BOO_FINGER_CORE_H
