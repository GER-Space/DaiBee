#include "ac/S21Aircon.h"

#include "esp_log.h"
#include "sdkconfig.h"

namespace daibee {

static const char *TAG = "S21Aircon";

#ifdef CONFIG_DAIBEE_S21_POLL_MS
static constexpr TickType_t kPollPeriod = pdMS_TO_TICKS(CONFIG_DAIBEE_S21_POLL_MS);
#else
static constexpr TickType_t kPollPeriod = pdMS_TO_TICKS(3000);
#endif

// Mark the aircon offline after this many poll cycles without any valid answer.
static constexpr int kOfflineAfterFailedPolls = 3;
// A query is dropped from the poll set after this many NAKs in a row.
static constexpr int kNaksUntilUnsupported = 3;
// Short pause between frames so the unit's queue is never flooded.
static constexpr TickType_t kInterFrameDelay = pdMS_TO_TICKS(20);

// Poll set. Order matters: G1 before SG (quiet fan), RH/Ra before G9 (precision).
static S21Aircon::Query s_queries[] = {
    {'F', '1', false, 0, false}, // power, mode, setpoint, fan
    {'F', '5', false, 0, false}, // swing
    {'F', '6', false, 0, false}, // powerful (+ other special modes)
    {'F', '7', false, 0, false}, // econo
    {'R', 'H', false, 0, false}, // room temperature
    {'R', 'a', false, 0, false}, // outdoor temperature
    {'R', 'I', false, 0, false}, // coil temperature
    {'R', 'd', false, 0, false}, // compressor frequency
    {'R', 'G', false, 0, false}, // fan setting incl. quiet
    {'F', '9', true, 0, false},  // 0.5 C temperatures, only if RH/Ra are missing
};

void S21Aircon::start(StateListener listener)
{
    listener_ = std::move(listener);
    queue_    = xQueueCreate(8, sizeof(AcCommand));
    configASSERT(queue_);

    if (!link_.init(cfg_)) {
        ESP_LOGE(TAG, "S21 link not available, backend stays offline");
    }
    xTaskCreate(&S21Aircon::taskEntry, "s21", 4096, this, 5, nullptr);
}

bool S21Aircon::submit(const AcCommand &cmd)
{
    return queue_ && xQueueSend(queue_, &cmd, 0) == pdTRUE;
}

void S21Aircon::taskEntry(void *self)
{
    static_cast<S21Aircon *>(self)->run();
}

void S21Aircon::run()
{
    publishIfChanged(); // report "offline" right away

    TickType_t lastPoll = xTaskGetTickCount() - kPollPeriod;
    AcCommand  cmd;
    for (;;) {
        TickType_t elapsed = xTaskGetTickCount() - lastPoll;
        TickType_t wait    = elapsed >= kPollPeriod ? 0 : kPollPeriod - elapsed;

        // Commands wake the task immediately; otherwise poll on schedule.
        if (xQueueReceive(queue_, &cmd, wait) == pdTRUE) {
            send(cmd);
        }
        poll(); // after a command this reads back what the unit applied
        lastPoll = xTaskGetTickCount();
    }
}

bool S21Aircon::supported(char c0, char c1) const
{
    for (const Query &q : s_queries) {
        if (q.c0 == c0 && q.c1 == c1) {
            return !q.unsupported;
        }
    }
    return false;
}

bool S21Aircon::query(Query &q)
{
    S21Frame  rsp;
    S21Result res = link_.transact(S21Frame::make(q.c0, q.c1), rsp);
    vTaskDelay(kInterFrameDelay);

    if (res == S21Result::Nak) {
        if (++q.naks >= kNaksUntilUnsupported && !q.unsupported) {
            q.unsupported = true;
            ESP_LOGW(TAG, "%c%c not supported by this unit, no longer polled", q.c0, q.c1);
        }
        return false;
    }
    if (res != S21Result::Ok) {
        ESP_LOGD(TAG, "%c%c: %s", q.c0, q.c1, toString(res));
        return false;
    }
    q.naks = 0;
    if (!codec_.decode(rsp, state_)) {
        ESP_LOGW(TAG, "%c%c: unexpected reply %c%c (%u bytes)", q.c0, q.c1, rsp.cmd[0], rsp.cmd[1],
                 static_cast<unsigned>(rsp.length));
        return false;
    }
    return true;
}

void S21Aircon::poll()
{
    const bool needF9 = !supported('R', 'H') || !supported('R', 'a');

    bool anyOk = false;
    for (Query &q : s_queries) {
        if (q.unsupported || (q.fallback && !needF9)) {
            continue;
        }
        anyOk |= query(q);
    }

    if (anyOk) {
        if (!state_.online) {
            ESP_LOGI(TAG, "aircon online");
        }
        failedPolls_  = 0;
        state_.online = true;
    } else if (++failedPolls_ >= kOfflineAfterFailedPolls && state_.online) {
        ESP_LOGW(TAG, "aircon offline (no answer)");
        state_.online = false;
    }
    publishIfChanged();
}

bool S21Aircon::write(const S21Frame &frame)
{
    S21Frame  ignored;
    S21Result res = link_.transact(frame, ignored, /*expectResponse=*/false);
    vTaskDelay(kInterFrameDelay);
    if (res != S21Result::Ok) {
        ESP_LOGW(TAG, "%c%c write failed: %s", frame.cmd[0], frame.cmd[1], toString(res));
        return false;
    }
    return true;
}

void S21Aircon::send(const AcCommand &cmd)
{
    // Publish for sure on the second poll after this: a unit that applies a write with
    // a delay would otherwise flash the old value in HA right after the command.
    forcePublishIn_ = 2;

    AcState target = state_;
    cmd.applyTo(target);
    target.setpoint = clampSetpoint(target.setpoint);

    if (cmd.power || cmd.mode || cmd.setpoint || cmd.fan) {
        ESP_LOGI(TAG, "D1: power=%d mode=%s setpoint=%d fan=%s", target.power, toString(target.mode), target.setpoint,
                 toString(target.fan));
        write(codec_.encodeD1(target));
    }
    if (cmd.swingV || cmd.swingH) {
        write(codec_.encodeD5(target));
    }
    if (cmd.powerful) {
        if (auto f = codec_.encodeD6(target)) {
            write(*f);
        } else {
            ESP_LOGW(TAG, "powerful: unit did not report F6 yet");
        }
    }
    if (cmd.econo) {
        if (auto f = codec_.encodeD7(target)) {
            write(*f);
        } else {
            ESP_LOGW(TAG, "econo: unit did not report F7 yet");
        }
    }
}

void S21Aircon::publishIfChanged()
{
    const bool force = forcePublishIn_ > 0 && --forcePublishIn_ == 0;
    if (havePublished_ && published_ == state_ && !force) {
        return;
    }
    published_     = state_;
    havePublished_ = true;
    if (listener_) {
        listener_(state_);
    }
}

} // namespace daibee
