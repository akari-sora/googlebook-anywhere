// rh-health: android.hardware.health (AIDL V3) for the rehost boundary vendor layer. Reports the HOST battery
// (/sys/class/power_supply/battery, readable from the app sandbox on the Note9) or a plugged-in full battery.
// With ro.rh.battery=1: what the app says about the tablet's battery (rhbattery.h), and Android is told when it changes.
#include <aidl/android/hardware/health/BnHealth.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <android/log.h>
#include <sys/inotify.h>
#include <sys/system_properties.h>
#include <cerrno>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "rhbattery.h"

using namespace aidl::android::hardware::health;
using ndk::ScopedAStatus;
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "RhHealth", __VA_ARGS__)

static int readInt(const char* path, int def) {
    FILE* f = fopen(path, "r"); if (!f) return def;
    int v = def; if (fscanf(f, "%d", &v) != 1) v = def; fclose(f); return v;
}
static std::string readStr(const char* path) {
    FILE* f = fopen(path, "r"); if (!f) return ""; char b[64] = {0}; if (!fgets(b, sizeof b, f)) b[0] = 0; fclose(f);
    std::string s(b); while (!s.empty() && (s.back() == '\n' || s.back() == ' ')) s.pop_back(); return s;
}
static bool gFromApp;                       // ro.rh.battery=1
static std::mutex gShownLock;
static RhBattery gShown = kRhBatteryNone;   // written by takeState() only

static HealthInfo current() {
    const std::string ps = "/sys/class/power_supply/";
    HealthInfo h;
    int level;
    if (gFromApp) {
        std::lock_guard<std::mutex> l(gShownLock);
        level = gShown.level;
        h.chargerAcOnline = gShown.plugged;
        h.batteryStatus = BatteryStatus(gShown.status);
        h.batteryVoltageMillivolts = 4200;
        h.batteryTemperatureTenthsCelsius = 250;   // never the tablet's: above a limit Android shuts the guest down
        h.batteryCurrentMicroamps = 0;
    } else {
        level = readInt((ps + "battery/capacity").c_str(), 100);
        std::string st = readStr((ps + "battery/status").c_str());
        h.chargerAcOnline = readInt((ps + "ac/online").c_str(), 1) != 0;
        h.chargerUsbOnline = readInt((ps + "usb/online").c_str(), 0) != 0;
        h.batteryStatus = st == "Discharging" ? BatteryStatus::DISCHARGING : st == "Full" || level >= 100 ? BatteryStatus::FULL
                        : st == "Not charging" ? BatteryStatus::NOT_CHARGING : BatteryStatus::CHARGING;
        h.batteryVoltageMillivolts = readInt((ps + "battery/voltage_now").c_str(), 4200000) / 1000;
        h.batteryTemperatureTenthsCelsius = readInt((ps + "battery/temp").c_str(), 250);
        h.batteryCurrentMicroamps = readInt((ps + "battery/current_now").c_str(), 0);
    }
    h.batteryPresent = true;
    h.batteryLevel = level;
    h.batteryHealth = BatteryHealth::GOOD;
    h.batteryFullChargeUah = 4000000;
    h.batteryChargeCounterUah = 40000 * level;
    h.batteryTechnology = "Li-ion";
    h.batteryCapacityLevel = BatteryCapacityLevel::UNSUPPORTED;
    h.batteryChargeTimeToFullNowSeconds = HealthInfo::BATTERY_CHARGE_TIME_TO_FULL_NOW_SECONDS_UNSUPPORTED;
    h.batteryFullChargeDesignCapacityUah = 4000000;
    h.chargingState = BatteryChargingState::NORMAL;
    h.chargingPolicy = BatteryChargingPolicy::DEFAULT;
    return h;
}

// Reads the app's file. True if the guest has to be told.
static bool takeState() {
    static bool said;
    RhBattery b;
    bool ok = rhBatteryRead(kRhBatteryFile, &b);
    b = ok ? rhBatteryShown(b) : kRhBatteryNone;
    std::lock_guard<std::mutex> l(gShownLock);
    if (said && b == gShown) return false;
    said = true;
    gShown = b;
    LOGI("battery: level %d, status %d, charger %d (%s)", b.level, b.status, b.plugged, ok ? "the tablet's" : "no good file");
    return true;
}

class Health : public BnHealth {
    std::mutex mu; std::vector<std::shared_ptr<IHealthInfoCallback>> cbs;
    static ScopedAStatus unsupported() { return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION); }
  public:
    ScopedAStatus registerCallback(const std::shared_ptr<IHealthInfoCallback>& cb) override {
        if (!cb) return ScopedAStatus::fromExceptionCode(EX_NULL_POINTER);
        { std::lock_guard<std::mutex> l(mu); cbs.push_back(cb); }
        cb->healthInfoChanged(current());
        return ScopedAStatus::ok();
    }
    ScopedAStatus unregisterCallback(const std::shared_ptr<IHealthInfoCallback>& cb) override {
        std::lock_guard<std::mutex> l(mu);
        for (auto it = cbs.begin(); it != cbs.end(); ++it) if ((*it)->asBinder() == cb->asBinder()) { cbs.erase(it); return ScopedAStatus::ok(); }
        return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    ScopedAStatus update() override {
        auto h = current(); std::vector<std::shared_ptr<IHealthInfoCallback>> c; { std::lock_guard<std::mutex> l(mu); c = cbs; }
        for (auto& cb : c) cb->healthInfoChanged(h);
        return ScopedAStatus::ok();
    }
    ScopedAStatus getChargeCounterUah(int32_t* o) override { *o = current().batteryChargeCounterUah; return ScopedAStatus::ok(); }
    ScopedAStatus getCurrentNowMicroamps(int32_t* o) override { *o = current().batteryCurrentMicroamps; return ScopedAStatus::ok(); }
    ScopedAStatus getCurrentAverageMicroamps(int32_t*) override { return unsupported(); }
    ScopedAStatus getCapacity(int32_t* o) override { *o = current().batteryLevel; return ScopedAStatus::ok(); }
    ScopedAStatus getEnergyCounterNwh(int64_t*) override { return unsupported(); }
    ScopedAStatus getChargeStatus(BatteryStatus* o) override { *o = current().batteryStatus; return ScopedAStatus::ok(); }
    ScopedAStatus getStorageInfo(std::vector<StorageInfo>*) override { return unsupported(); }
    ScopedAStatus getDiskStats(std::vector<DiskStats>*) override { return unsupported(); }
    ScopedAStatus getHealthInfo(HealthInfo* o) override { *o = current(); return ScopedAStatus::ok(); }
    ScopedAStatus setChargingPolicy(BatteryChargingPolicy) override { return unsupported(); }
    ScopedAStatus getChargingPolicy(BatteryChargingPolicy* o) override { *o = BatteryChargingPolicy::DEFAULT; return ScopedAStatus::ok(); }
    ScopedAStatus getBatteryHealthData(BatteryHealthData*) override { return unsupported(); }
};

// Asleep until the app renames a new file into the folder; Android is told at most once a second.
static void watchState(int in, std::shared_ptr<Health> h) {
    alignas(inotify_event) char events[4096];
    for (;;) {
        if (takeState()) h->update();
        sleep(1);
        ssize_t n;
        while ((n = read(in, events, sizeof events)) < 0 && errno == EINTR) {}
        if (n <= 0) { LOGI("battery: the watch ended (%s)", strerror(errno)); return; }
    }
}

int main() {
    char v[PROP_VALUE_MAX] = "";
    int in = -1;
    if (__system_property_get("ro.rh.battery", v) == 1 && v[0] == '1') {
        gFromApp = true;
        in = inotify_init1(IN_CLOEXEC);
        if (in < 0 || inotify_add_watch(in, kRhBatteryDir, IN_MOVED_TO) < 0) {
            LOGI("battery: no watch (%s)", strerror(errno));
            if (in >= 0) close(in);
            in = -1;
        }
        takeState();
    }
    ABinderProcess_setThreadPoolMaxThreadCount(2);
    ABinderProcess_startThreadPool();
    auto h = ndk::SharedRefBase::make<Health>();
    const std::string name = std::string(Health::descriptor) + "/default";
    binder_status_t st = AServiceManager_addService(h->asBinder().get(), name.c_str());
    LOGI("%s registered: %d (level %d)", name.c_str(), st, current().batteryLevel);
    fprintf(stderr, "rhhealth: %s registered: %d\n", name.c_str(), st);
    if (in >= 0) std::thread(watchState, in, h).detach();
    ABinderProcess_joinThreadPool();
    return 1;
}
