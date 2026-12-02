#include "lift_service.h"

#include <stdlib.h>

#include <app-common/zap-generated/attributes/Accessors.h>
#include <esp_log.h>
#include <esp_matter.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <nvs.h>
#include <platform/PlatformManager.h>

#include <cstring>

#include "lift_io.h"

using namespace chip::app::Clusters;
using namespace chip::app::Clusters::WindowCovering;

static const char *TAG = "lift";

// Calibration, timeouts and the transport (simulated box or UART) come from the
// vevor_lift_io component; set them in menuconfig under "VEVOR lift I/O".
static lift_cfg_t kCfg;

// ---------------------------------------------------------------------------
// Shared state: written by the lift task, read by the Matter thread.
// ---------------------------------------------------------------------------
struct snapshot_t {
    bool have_frame;
    uint16_t height;
    uint8_t ss;
    lift_phase_t phase;
    lift_end_t last_end;
};

static SemaphoreHandle_t s_mutex;
static lift_ctrl_t s_ctrl;
static snapshot_t s_snap;
static chip::EndpointId s_endpoint;

static uint32_t now_ms()
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static int raised_pct(uint16_t closed100ths)
{
    return 100 - (closed100ths + 50) / 100;  // Apple Home's number
}

// ---------------------------------------------------------------------------
// Matter thread: copy the lift's state into the WindowCovering attributes.
// ---------------------------------------------------------------------------
static void sync_to_matter(intptr_t)
{
    snapshot_t s;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s = s_snap;
    xSemaphoreGive(s_mutex);
    if (!s.have_frame) {
        return;
    }

    NPercent100ths target;
    Attributes::TargetPositionLiftPercent100ths::Get(s_endpoint, target);
    uint16_t cur = lift_height_to_closed100ths(&kCfg, s.height);
    bool fix_target = false;

    if (s.phase == LIFT_IDLE) {
        bool near_target = !target.IsNull() &&
            abs((int)s.height - (int)lift_closed100ths_to_height(&kCfg, target.Value())) <= 2 * kCfg.tolerance;
        if (s.last_end == LIFT_END_ARRIVED && near_target) {
            cur = target.Value();  // report exactly what was asked for
        } else {
            fix_target = target.IsNull() || target.Value() != cur;  // stopped short, or moved by something else
        }
    }

    NPercent100ths current;
    Attributes::CurrentPositionLiftPercent100ths::Get(s_endpoint, current);
    if (current.IsNull() || current.Value() != cur) {
        LiftPositionSet(s_endpoint, NPercent100ths(cur));
    }
    if (fix_target) {
        Attributes::TargetPositionLiftPercent100ths::Set(s_endpoint, NPercent100ths(cur));
    }
}

// ---------------------------------------------------------------------------
// Matter thread: commands from Apple Home.
// ---------------------------------------------------------------------------
class LiftDelegate : public Delegate {
public:
    CHIP_ERROR HandleMovement(WindowCoveringType type) override
    {
        if (type != WindowCoveringType::Lift) {
            return CHIP_NO_ERROR;
        }
        NPercent100ths target;
        Attributes::TargetPositionLiftPercent100ths::Get(s_endpoint, target);
        if (target.IsNull()) {
            return CHIP_NO_ERROR;
        }
        uint16_t height = lift_closed100ths_to_height(&kCfg, target.Value());
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        bool ok = lift_ctrl_go_to(&s_ctrl, height, now_ms());
        lift_refuse_t why = s_ctrl.last_refusal;
        uint32_t used_ms = lift_ctrl_duty_used_ms(&s_ctrl, now_ms());
        uint32_t wait_ms = lift_ctrl_duty_wait_ms(&s_ctrl, height, now_ms());
        uint8_t ss = s_ctrl.ss;
        bool have_frame = s_ctrl.have_frame;
        uint16_t now_height = s_ctrl.height;
        xSemaphoreGive(s_mutex);
        if (ok) {
            ESP_LOGI(TAG, "Home: go to %d%% raised (height %u)", raised_pct(target.Value()), height);
            return CHIP_NO_ERROR;
        }
        if (why == LIFT_REFUSE_DUTY) {
            ESP_LOGW(TAG, "Home: go to %d%% refused, motor resting (duty cycle): %u s of %u s used, "
                          "try again in %u s",
                     raised_pct(target.Value()), (unsigned)(used_ms / 1000), (unsigned)(kCfg.duty_on_ms / 1000),
                     (unsigned)((wait_ms + 999) / 1000));
        } else {
            ESP_LOGW(TAG, "Home: go to %d%% refused, box not ready (%s, SS %02X)", raised_pct(target.Value()),
                     have_frame ? "rSt or error" : "no status frames", ss);
        }
        if (have_frame) {  // snap the target back to where the lift really is
            Attributes::TargetPositionLiftPercent100ths::Set(
                s_endpoint, NPercent100ths(lift_height_to_closed100ths(&kCfg, now_height)));
        }
        return CHIP_ERROR_INCORRECT_STATE;
    }

    CHIP_ERROR HandleStopMotion() override
    {
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        lift_ctrl_stop(&s_ctrl);
        xSemaphoreGive(s_mutex);
        ESP_LOGI(TAG, "Home: stop");
        return CHIP_NO_ERROR;  // the cluster then sets target = current
    }
};

static LiftDelegate s_delegate;

Delegate *lift_service_delegate()
{
    return &s_delegate;
}

// ---------------------------------------------------------------------------
// Duty-cycle allowance in flash, so a reboot doesn't reset it. Written after each
// move and once a minute while resting. With no clock across a reboot, rest while
// powered off isn't credited.
// ---------------------------------------------------------------------------
static const char *kNvsNs = "vevor_lift";
static const char *kNvsDuty = "duty_ms";

static uint32_t duty_load()
{
    nvs_handle_t h;
    uint32_t v = 0;
    if (nvs_open(kNvsNs, NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u32(h, kNvsDuty, &v);
        nvs_close(h);
    }
    return v;
}

static void duty_save(uint32_t used_ms)
{
    nvs_handle_t h;
    if (nvs_open(kNvsNs, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u32(h, kNvsDuty, used_ms);
        nvs_commit(h);
        nvs_close(h);
    }
}

// ---------------------------------------------------------------------------
// Lift task: the control loop.
// ---------------------------------------------------------------------------
static void lift_task(void *)
{
    TickType_t wake = xTaskGetTickCount();
    lift_phase_t logged_phase = LIFT_IDLE;
    lift_end_t logged_end = LIFT_END_NONE;
    uint32_t last_sync = 0;
    uint16_t synced_height = 0;
    bool frames_ok = false;
    uint32_t duty_saved_ms = 0xFFFFFFFF;  // last value written to flash
    uint32_t last_duty_check = 0;
    uint8_t logged_flags = 0;
    uint32_t last_boot_log = 0;

    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(20));
        uint32_t now = now_ms();

        xSemaphoreTake(s_mutex, portMAX_DELAY);
        vevor_frame_t f;
        bool got_boot = false;
        uint8_t boot_raw[VEVOR_FRAME_LEN] = {0};
        while (lift_io_poll(now, &f)) {  // drain: a stalled loop may have several queued
            if (f.kind == VEVOR_STATUS || f.kind == VEVOR_HEARTBEAT) {
                lift_ctrl_on_frame(&s_ctrl, f.kind == VEVOR_STATUS, f.height, f.ss, now);
            } else if (f.kind == VEVOR_BOOT && !got_boot) {
                got_boot = true;  // the box's 6x power-up reply; log it once per burst
                memcpy(boot_raw, f.raw, sizeof(boot_raw));
            }
        }
        lift_send_t out = lift_ctrl_tick(&s_ctrl, now);
        if (out != LIFT_SEND_NONE) {
            lift_io_send(out);
        }
        s_snap = {s_ctrl.have_frame, s_ctrl.height, s_ctrl.ss, s_ctrl.phase, s_ctrl.last_end};
        snapshot_t s = s_snap;
        uint16_t target = s_ctrl.target;
        uint32_t last_frame_ms_snapshot = s_ctrl.last_frame_ms;
        xSemaphoreGive(s_mutex);

        if (out != LIFT_SEND_NONE) {
            ESP_LOGI(TAG, "send %s at height %u", lift_io_send_name(out), s.height);
        }
        // Box-side events, for power cuts and rSt: frames lost or back, state flags, boot reply.
        if (got_boot && now - last_boot_log >= 2000) {
            last_boot_log = now;
            ESP_LOGW(TAG, "box: power-up reply %02X %02X %02X %02X %02X %02X", boot_raw[0], boot_raw[1],
                     boot_raw[2], boot_raw[3], boot_raw[4], boot_raw[5]);
        }
        bool fresh = s.have_frame && now - last_frame_ms_snapshot < 1000;
        if (fresh != frames_ok) {
            frames_ok = fresh;
            if (fresh) {
                ESP_LOGW(TAG, "box: status frames back (height %u, SS %02X %s)", s.height, s.ss, vevor_state_name(s.ss));
            } else {
                ESP_LOGW(TAG, "box: status frames lost (box powered off or unplugged?)");
            }
        }
        uint8_t flags = s.ss & (uint8_t)~0x04;  // everything but "moving"
        if (fresh && flags != logged_flags) {
            ESP_LOGW(TAG, "box: state SS %02X %s", s.ss, vevor_state_name(s.ss));
            logged_flags = flags;
        }
        bool phase_changed = s.phase != logged_phase;
        if (phase_changed) {
            ESP_LOGI(TAG, "%s -> %s (height %u, target %u)", lift_phase_name(logged_phase), lift_phase_name(s.phase),
                     s.height, target);
            if (s.phase == LIFT_IDLE) {
                ESP_LOGI(TAG, "move ended: %s at height %u (%d%% raised)", lift_end_name(s.last_end), s.height,
                         raised_pct(lift_height_to_closed100ths(&kCfg, s.height)));
                if (kCfg.duty_on_ms > 0) {
                    xSemaphoreTake(s_mutex, portMAX_DELAY);
                    uint32_t used = lift_ctrl_duty_used_ms(&s_ctrl, now);
                    xSemaphoreGive(s_mutex);
                    duty_save(used);
                    duty_saved_ms = used;
                    ESP_LOGI(TAG, "motor run time: %u s of %u s allowance used", (unsigned)(used / 1000),
                             (unsigned)(kCfg.duty_on_ms / 1000));
                }
            }
            logged_phase = s.phase;
        }
        if (s.last_end != logged_end && s.phase == LIFT_IDLE && !phase_changed) {
            ESP_LOGI(TAG, "request ended: %s", lift_end_name(s.last_end));  // e.g. refused, already there
        }
        logged_end = s.last_end;

        // While resting, save the allowance once a minute if it has drained by 5 s or
        // more. So a reboot only loses the last minute of rest (at most 12 writes per
        // 18-minute rest).
        if (kCfg.duty_on_ms > 0 && s.phase == LIFT_IDLE && now - last_duty_check >= 60000) {
            last_duty_check = now;
            xSemaphoreTake(s_mutex, portMAX_DELAY);
            uint32_t used = lift_ctrl_duty_used_ms(&s_ctrl, now);
            xSemaphoreGive(s_mutex);
            if (duty_saved_ms == 0xFFFFFFFF || used + 5000 <= duty_saved_ms) {
                duty_save(used);
                duty_saved_ms = used;
            }
        }

        // Push to Matter on any phase change, and at most every 250 ms while the height changes.
        bool height_changed = s.height != synced_height;
        if (s.have_frame && (phase_changed || (height_changed && now - last_sync >= 250) || now - last_sync >= 5000)) {
            synced_height = s.height;
            last_sync = now;
            if (chip::DeviceLayer::PlatformMgr().ScheduleWork(sync_to_matter, 0) != CHIP_NO_ERROR) {
                ESP_LOGW(TAG, "could not schedule a Matter update");
            }
        }
    }
}

void lift_service_init(chip::EndpointId endpoint)
{
    s_endpoint = endpoint;
    s_mutex = xSemaphoreCreateMutex();
    lift_io_ctrl_cfg(&kCfg);
    lift_ctrl_init(&s_ctrl, &kCfg);
    lift_io_init(now_ms());
    if (kCfg.duty_on_ms > 0) {
        uint32_t used = duty_load();
        lift_ctrl_duty_restore(&s_ctrl, used, now_ms());
        ESP_LOGI(TAG, "duty cycle: %u s on per %u s rest; %u s used at boot", (unsigned)(kCfg.duty_on_ms / 1000),
                 (unsigned)(kCfg.duty_off_ms / 1000), (unsigned)(used / 1000));
    }
    if (lift_io_simulated()) {
        ESP_LOGW(TAG, "SIMULATED lift: no UART, nothing is transmitted to a real box");
    } else {
        ESP_LOGW(TAG, "REAL lift over UART: Home commands move it. Keep the handset unplugged");
    }
}

void lift_service_start()
{
    xTaskCreate(lift_task, "lift", 4096, nullptr, 6, nullptr);
}
