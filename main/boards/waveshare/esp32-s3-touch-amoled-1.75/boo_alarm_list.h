#ifndef BOO_ALARM_LIST_H
#define BOO_ALARM_LIST_H

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

// Reminders kept on the device, without any hardware access so it can be tested on a PC.
// Times are seconds on the device clock, which runs in local time.
class BooAlarmList {
public:
    enum class Repeat { kNone, kDaily, kWeekdays, kWeekly };
    struct Alarm {
        int id = 0;
        int64_t at = 0;
        std::string text;
        Repeat repeat = Repeat::kNone;
    };
    struct Fired {
        int id = 0;
        int64_t when = 0;
    };

    static constexpr size_t kMaxAlarms = 10;
    static constexpr size_t kMaxFired = 16;
    static constexpr int64_t kSameOccurrence = 3 * 3600;

    static int64_t Next(int64_t at, Repeat repeat, int64_t now) {
        const int64_t step = repeat == Repeat::kWeekly ? 7 * 86400 : 86400;
        do {
            at += step;
        } while (at <= now || (repeat == Repeat::kWeekdays && !IsWeekday(at)));
        return at;
    }

    // The server list replaces the local one. Reminders that already rang are not repeated,
    // even if the server has not noticed yet.
    void Replace(std::vector<Alarm> incoming, int64_t now) {
        std::vector<Alarm> result;
        for (auto& alarm : incoming) {
            const auto fired = std::find_if(fired_.begin(), fired_.end(),
                                            [&](const Fired& f) { return f.id == alarm.id; });
            if (fired != fired_.end()) {
                if (alarm.repeat == Repeat::kNone) {
                    continue;
                }
                if (alarm.at <= now && now - fired->when < kSameOccurrence) {
                    alarm.at = Next(alarm.at, alarm.repeat, now);
                }
            }
            if (result.size() < kMaxAlarms) {
                result.push_back(std::move(alarm));
            }
        }
        alarms_ = std::move(result);
        Sort();
    }

    const Alarm* Due(int64_t now) const {
        return !alarms_.empty() && alarms_.front().at <= now ? &alarms_.front() : nullptr;
    }

    // 0 if there is none
    int64_t NextAt() const { return alarms_.empty() ? 0 : alarms_.front().at; }

    void MarkFired(int id, int64_t now) {
        std::erase_if(fired_, [id](const Fired& f) { return f.id == id; });
        fired_.push_back({id, now});
        if (fired_.size() > kMaxFired) {
            fired_.erase(fired_.begin());
        }
        for (auto it = alarms_.begin(); it != alarms_.end(); ++it) {
            if (it->id == id) {
                if (it->repeat == Repeat::kNone) {
                    alarms_.erase(it);
                } else {
                    it->at = Next(it->at, it->repeat, now);
                }
                break;
            }
        }
        Sort();
    }

    std::vector<Alarm>& alarms() { return alarms_; }
    std::vector<Fired>& fired() { return fired_; }

private:
    std::vector<Alarm> alarms_;
    std::vector<Fired> fired_;

    static bool IsWeekday(int64_t at) {
        const int day = static_cast<int>((at / 86400 + 4) % 7);  // 0 is Sunday
        return day != 0 && day != 6;
    }

    void Sort() {
        std::stable_sort(alarms_.begin(), alarms_.end(),
                         [](const Alarm& a, const Alarm& b) { return a.at < b.at; });
    }
};

#endif  // BOO_ALARM_LIST_H
