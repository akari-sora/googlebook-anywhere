// The tablet's battery for rh-health (guest property ro.rh.battery=1): the app writes one line, "rh1 LEVEL STATUS PLUGGED\n"
// (GuestBattery.java), and renames it into the folder below. Nothing here needs Android: test_battery.py runs it on the host.
#pragma once
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

static constexpr char kRhBatteryDir[] = "/data/rh/battery";
static constexpr char kRhBatteryFile[] = "/data/rh/battery/state";
static constexpr size_t kRhBatteryMost = 64;

// Android's numbers: 1 unknown, 2 charging, 3 discharging, 4 not charging, 5 full (the same in BatteryManager and in the HAL).
struct RhBattery {
    int level, status;
    bool plugged;
    bool operator==(const RhBattery& o) const { return level == o.level && status == o.status && plugged == o.plugged; }
};
// What the guest shows without the switch where /sys is closed to apps; also for a file that is missing, old or not whole.
static constexpr RhBattery kRhBatteryNone = {100, 5, true};

inline bool rhBatteryParse(const char* text, size_t n, RhBattery* out) {
    char t[kRhBatteryMost + 1], again[kRhBatteryMost + 1];
    if (n > kRhBatteryMost) return false;
    memcpy(t, text, n);
    t[n] = 0;
    int level, status, plugged;
    if (sscanf(t, "rh1 %3d %1d %1d", &level, &status, &plugged) != 3) return false;
    int m = snprintf(again, sizeof again, "rh1 %d %d %d\n", level, status, plugged);   // whole and in no other spelling
    if (m != int(n) || memcmp(again, text, n)) return false;
    if (level < 0 || level > 100 || status < 1 || status > 5 || plugged < 0 || plugged > 1) return false;
    *out = {level, status, plugged == 1};
    return true;
}

inline bool rhBatteryRead(const char* path, RhBattery* out) {
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    char b[kRhBatteryMost + 1];
    ssize_t n = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size <= off_t(kRhBatteryMost) ? read(fd, b, sizeof b) : -1;
    close(fd);
    return n > 0 && rhBatteryParse(b, size_t(n), out);
}

// What Android in the guest is told. Never level 0: without power it would shut the guest down.
// Without a charger the status is "unknown", not "discharging": Android's battery service then says "no charger" to everybody
// who shows the battery, and still "powered" to the power manager. "Discharging" would let the guest's screen go dark (its
// stay_on_while_plugged_in ends, the lock screen after a minute), and no touch on the tablet wakes a guest that sleeps.
inline RhBattery rhBatteryShown(const RhBattery& tablet) {
    int level = std::clamp(tablet.level, 1, 100);
    if (!tablet.plugged) return {level, 1, false};
    int status = tablet.status == 5 ? 5 : tablet.status == 3 || tablet.status == 4 ? 4 : 2;   // 3: more is used than the charger gives
    return {level, status, true};
}
