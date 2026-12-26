// Pieces shared by the clock and the calendar.
#pragma once
#include <ctime>

#include "../simple.h"

namespace pos {

bool landscape();
// True while an alarm or timer covers the screen; games pause themselves then.
bool alert_open();

tm local_time(int64_t t);
int64_t day_start(int year, int month, int day);  // local midnight; month 1-12, day may overflow
std::string time_label(int hour, int minute);     // follows the 12/24 h setting

// Hour and minute pickers with large arrows; hold to repeat. `changed` may be null.
struct TimeValue { int hour = 0, minute = 0; };
lv_obj_t *time_picker(lv_obj_t *parent, std::shared_ptr<TimeValue> value, ui::Fn changed = nullptr);
lv_obj_t *stepper(lv_obj_t *parent, int value, int count, std::function<std::string(int)> text, std::function<void(int)> changed);

// Calls `due` once for every wall-clock minute that passed since the last call,
// with the minute as unix time. Large jumps (first sync) are not replayed.
class MinuteWatch {
public:
    void poll(const std::function<void(int64_t)> &due);
private:
    int64_t last_ = 0;
};

}  // namespace pos
