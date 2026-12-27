#include "bridge/Bridge.h"

#include "esp_log.h"
#include "esp_timer.h"

#include "util/DryOutStore.h"
#include "zigbee/ZbDevice.h"

namespace daibee {

static const char *TAG = "Bridge";

static uint64_t nowMs() { return static_cast<uint64_t>(esp_timer_get_time()) / 1000; }

static void logDryOut(const char *msg) { ESP_LOGI("DryOut", "%s", msg); }

Bridge::Bridge(IAircon &aircon)
    : aircon_(aircon), endpoint_([this](const AcCommand &cmd) { onZigbeeCommand(cmd); })
{
    runHours_.load();
    endpoint_.setRunHoursSink([this](const cluster::RunHoursWrite &w) {
        ZbDevice::post([this, w] {
            runHours_.set(w.counter, w.hours);
            publishedUnitHours_ = publishedCompressorHours_ = UINT32_MAX; // the write changed the attribute
            publishRunHours();
        });
    });

    dryOut_.setLogger(logDryOut);
    const DryOutSettings settings = DryOutStore::loadSettings();
    dryOut_.setEnabled(settings.enabled, 0);
    dryOut_.setMinutes(settings.minutes);
    storedDryOut_ = DryOutStore::loadActive();
    if (storedDryOut_) {
        // Resumed even if the feature was switched off since: the fan must not keep running.
        dryOut_.resume(*storedDryOut_);
    }
    endpoint_.setDryOutSink([this](const cluster::DryOutWrite &w) {
        ZbDevice::post([this, w] { onDryOutSetting(w); });
    });
}

void Bridge::startAircon()
{
    publishRunHours();
    endpoint_.publishDryOut(dryOut_.settings().enabled, dryOut_.settings().minutes, dryOut_.active());
    publishedDryOutActive_ = dryOut_.active();
    aircon_.start([this](const AcState &state) { onAcState(state); });
}

void Bridge::onAcState(const AcState &state)
{
    // Called from the aircon task: copy the state and publish it in the Zigbee task.
    ZbDevice::post([this, state] {
        runHours_.onState(state);
        endpoint_.publish(state);
        submit(dryOut_.onState(state, nowMs()), "dry-out");
        afterDryOut();
    });
}

void Bridge::tick()
{
    runHours_.tick();
    publishRunHours();
    submit(dryOut_.onTick(nowMs()), "dry-out");
    afterDryOut();
}

void Bridge::submit(const std::optional<AcCommand> &cmd, const char *what)
{
    if (cmd && !cmd->empty() && !aircon_.submit(*cmd)) {
        ESP_LOGW(TAG, "aircon command queue full, %s command dropped", what);
    }
}

void Bridge::afterDryOut()
{
    const std::optional<DryOutSaved> now = dryOut_.saved(nowMs());
    if (now != storedDryOut_) {
        DryOutStore::saveActive(now);
        storedDryOut_ = now;
    }
    if (publishedDryOutActive_ != dryOut_.active()) {
        endpoint_.publishDryOut(dryOut_.settings().enabled, dryOut_.settings().minutes, dryOut_.active());
        publishedDryOutActive_ = dryOut_.active();
    }
}

void Bridge::onDryOutSetting(const cluster::DryOutWrite &w)
{
    if (w.enabled) {
        submit(dryOut_.setEnabled(*w.enabled, nowMs()), "dry-out");
    }
    if (w.minutes) {
        dryOut_.setMinutes(*w.minutes);
    }
    DryOutStore::saveSettings(dryOut_.settings());
    endpoint_.publishDryOut(dryOut_.settings().enabled, dryOut_.settings().minutes, dryOut_.active());
    publishedDryOutActive_ = dryOut_.active();
    afterDryOut();
}

void Bridge::publishRunHours()
{
    const uint32_t unit = runHours_.unitHours();
    const uint32_t comp = runHours_.compressorHours();
    if (unit == publishedUnitHours_ && comp == publishedCompressorHours_) {
        return;
    }
    endpoint_.publishRunHours(unit, comp);
    publishedUnitHours_       = unit;
    publishedCompressorHours_ = comp;
}

void Bridge::onZigbeeCommand(const AcCommand &cmd)
{
    // Called from the Zigbee task: never block here, just queue for the aircon task.
    if (cmd.empty()) {
        return;
    }
    // A user command cancels a running dry-out (and switching off also restores the settings).
    const AcCommand out = dryOut_.onUserCommand(cmd);
    if (!aircon_.submit(out)) {
        ESP_LOGW(TAG, "aircon command queue full, command dropped");
    }
    // Inside the stack's write callback: persist/publish from the task queue instead.
    ZbDevice::post([this] { afterDryOut(); });
}

} // namespace daibee
