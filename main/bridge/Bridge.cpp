#include "bridge/Bridge.h"

#include "esp_log.h"
#include "esp_timer.h"

#include "util/DryOutStore.h"
#include "zigbee/ZbDevice.h"

namespace daibee {

static const char *TAG = "Bridge";

static uint64_t nowMs() { return static_cast<uint64_t>(esp_timer_get_time()) / 1000; }

static void logDryOut(const char *msg) { ESP_LOGI("DryOut", "%s", msg); }
static void logSelfClean(const char *msg) { ESP_LOGI("SelfClean", "%s", msg); }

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
    selfClean_.setLogger(logSelfClean);
    const DryOutSettings settings = DryOutStore::loadSettings();
    dryOut_.setEnabled(settings.enabled, 0);
    dryOut_.setMinutes(settings.minutes);
    dryOut_.setSmart(settings.smart);
    storedSelfClean_ = DryOutStore::loadSelfClean();
    storedDryOut_    = DryOutStore::loadActive();
    if (storedSelfClean_) {
        // Never both at once; the program wins (it also restores the settings).
        selfClean_.resume(*storedSelfClean_);
        if (storedDryOut_) {
            DryOutStore::saveActive(std::nullopt);
            storedDryOut_.reset();
        }
    } else if (storedDryOut_) {
        // Resumed even if the feature was switched off since: the fan must not keep running.
        dryOut_.resume(*storedDryOut_);
    }
    endpoint_.setDryOutSink([this](const cluster::DryOutWrite &w) {
        ZbDevice::post([this, w] { onDryOutSetting(w); });
    });
    endpoint_.setSelfCleanSink([this](bool start) {
        ZbDevice::post([this, start] { onSelfCleanWrite(start); });
    });
}

void Bridge::startAircon()
{
    publishRunHours();
    publishDryOut();
    publishSelfClean();
    aircon_.start([this](const AcState &state) { onAcState(state); });
}

void Bridge::onAcState(const AcState &state)
{
    // Called from the aircon task: copy the state and publish it in the Zigbee task.
    ZbDevice::post([this, state] {
        runHours_.onState(state);
        endpoint_.publish(state);
        // Self clean first. No dry-out while it runs, nor from the state that ended it
        // (switching off during the program must not start a dry-out).
        const bool cleaning = selfClean_.active();
        submit(selfClean_.onState(state, nowMs()), "self clean");
        dryOut_.setInhibited(cleaning || selfClean_.active());
        submit(dryOut_.onState(state, nowMs()), "dry-out");
        afterAutomation();
    });
}

void Bridge::tick()
{
    runHours_.tick();
    publishRunHours();
    submit(selfClean_.onTick(nowMs()), "self clean");
    submit(dryOut_.onTick(nowMs()), "dry-out");
    afterAutomation();
}

void Bridge::submit(const std::optional<AcCommand> &cmd, const char *what)
{
    if (cmd && !cmd->empty() && !aircon_.submit(*cmd)) {
        ESP_LOGW(TAG, "aircon command queue full, %s command dropped", what);
    }
}

void Bridge::publishDryOut()
{
    const DryOutSettings &s = dryOut_.settings();
    endpoint_.publishDryOut(s.enabled, s.minutes, dryOut_.active(), s.smart);
    publishedDryOutActive_ = dryOut_.active();
}

void Bridge::publishSelfClean()
{
    endpoint_.publishSelfClean(selfClean_.active(), selfClean_.status());
    publishedSelfClean_ = selfClean_.status();
}

void Bridge::afterAutomation()
{
    const uint64_t now = nowMs();
    const std::optional<DryOutSaved> dry = dryOut_.saved(now);
    if (dry != storedDryOut_) {
        DryOutStore::saveActive(dry);
        storedDryOut_ = dry;
    }
    const std::optional<SelfCleanSaved> clean = selfClean_.saved(now);
    if (clean != storedSelfClean_) {
        DryOutStore::saveSelfClean(clean);
        storedSelfClean_ = clean;
    }
    if (publishedDryOutActive_ != dryOut_.active()) {
        publishDryOut();
    }
    if (publishedSelfClean_ != selfClean_.status()) {
        publishSelfClean();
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
    if (w.smart) {
        dryOut_.setSmart(*w.smart);
    }
    DryOutStore::saveSettings(dryOut_.settings());
    publishDryOut();
    afterAutomation();
}

void Bridge::onSelfCleanWrite(bool start)
{
    if (start) {
        if (!selfClean_.active()) {
            // A running dry-out is taken over; its settings are the ones to restore.
            if (!selfClean_.canStart()) {
                ESP_LOGW(TAG, "self clean not started: aircon not connected");
            } else {
                submit(selfClean_.start(nowMs(), dryOut_.takeOver()), "self clean");
            }
        }
    } else {
        submit(selfClean_.stop(nowMs()), "self clean");
    }
    // The written value stays in the attribute: always publish the real state.
    publishSelfClean();
    afterAutomation();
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
    // A user command cancels a running self clean or dry-out (switching off also restores
    // the settings). Only one of them runs at a time.
    const AcCommand out = dryOut_.onUserCommand(selfClean_.onUserCommand(cmd));
    if (!aircon_.submit(out)) {
        ESP_LOGW(TAG, "aircon command queue full, command dropped");
    }
    // Inside the stack's write callback: persist/publish from the task queue instead.
    ZbDevice::post([this] { afterAutomation(); });
}

} // namespace daibee
