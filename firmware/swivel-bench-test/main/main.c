// TV mount swivel: bench-test firmware for the Seeed XIAO ESP32C6.
//
// Drives the goBILDA Yellow Jacket (5203, 50.9:1, 12 V) through a Pololu DRV8874
// carrier in PH/EN mode, counts its encoder with the PCNT in 4x quadrature, and reads
// the driver's current sense. Commands arrive as text lines over the XIAO's USB-C
// (idf.py monitor works). It is a test tool for milestone M2, not the product firmware.
//
// Pins (firmware-plan.md section 6, the final design's map):
//   D0 (GPIO0)  <- DRV8874 CS (IPROPI, ~1.12 V/A through the carrier's 2.49 k)
//   D1 (GPIO1)  <- encoder A
//   D2 (GPIO2)  <- encoder B
//   D3 (GPIO21) -> DRV8874 EN/IN1 (20 kHz PWM)
//   D4 (GPIO22) -> DRV8874 PH/IN2 (direction)
//   D5 (GPIO23) -> DRV8874 SLEEP (high = awake)
//   PMODE must be wired to GND so the driver latches PH/EN mode.
//   D6-D10 unused (D6: boot ROM prints there; D7-D10: VEVOR lift).
//
// Safety: the limit switches are not in circuit on the bench, so the firmware stops on
//   - its own time cap (`set maxms`, 30 s by default),
//   - over-current: above `trip` mA (2500 by default) for 200 ms,
//   - stall or dead encoder: driving at 15 % or more with no counts for 400 ms,
//   - a move that runs the wrong way (encoder A/B swapped against PH),
//   - the XIAO's BOOT button, or `stop` (or an empty line) on the console.
// A stop is EN low, which brakes (both low-side FETs on). The worm then holds.

#include <ctype.h>
#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/pulse_cnt.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#define CS_ADC_CHAN    ADC_CHANNEL_0  // GPIO0, XIAO D0
#define ENC_A_GPIO     1              // XIAO D1
#define ENC_B_GPIO     2              // XIAO D2
#define EN_GPIO        21             // XIAO D3
#define PH_GPIO        22             // XIAO D4
#define SLEEP_GPIO     23             // XIAO D5
#define BOOT_GPIO      9              // BOOT button, low when pressed

#define PWM_HZ         20000
#define PWM_RES        LEDC_TIMER_10_BIT
#define PWM_MAX        1023
#define TICK_MS        10
#define LOG_EVERY      10             // ticks between live log lines (100 ms)
#define CS_MV_PER_A    1120.5f        // 450 uA/A x 2.49 k
#define STALL_MIN_DUTY 150            // permille
#define STALL_MS       400
#define TRIP_HOLD_MS   200
#define WRONG_WAY_CNT  200

// Settings, changeable with `set`.
static float s_cpr = 1425.1f;      // counts per motor-output-shaft turn (goBILDA: 28 x 50.9)
static float s_worm = 28.0f;       // worm gearbox ratio
static int s_ramp_ms = 400;        // 0 -> 100 % duty
static int s_trip_ma = 2500;
static int s_max_ms = 30000;
static int s_approach = 400;       // counts before a move's target where it drops to approach duty
static int s_approach_pct = 25;
static bool s_flip = false;        // swap what + means for PH
static bool s_log = true;

typedef enum { CMD_RUN, CMD_MOVE, CMD_STOP } cmd_kind_t;
typedef struct {
    cmd_kind_t kind;
    int duty;      // permille, signed for RUN, magnitude for MOVE
    int ms;        // RUN duration
    int64_t delta; // MOVE distance in counts
} cmd_t;

static QueueHandle_t s_cmds;
static pcnt_unit_handle_t s_pcnt;
static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_cali;
static int s_cs_offset_mv;

// Live state, written by the control task, read by `status`.
static volatile int s_duty;          // permille actually applied, signed
static volatile int64_t s_count;     // accumulated encoder counts
static volatile int s_ma;            // filtered current
static volatile float s_cps;         // counts per second, filtered
static volatile bool s_awake;
static volatile int s_cs_mv;         // last raw current-sense reading

static double now_s(void) { return esp_timer_get_time() / 1e6; }

// ---------- hardware ----------

static void driver_wake(bool on)
{
    if (on && !s_awake) {
        ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
        ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
        gpio_set_level(PH_GPIO, 0);
        gpio_set_level(SLEEP_GPIO, 1);
        vTaskDelay(pdMS_TO_TICKS(2));  // tWAKE is ~1 ms
    } else if (!on) {
        gpio_set_level(SLEEP_GPIO, 0);
    }
    s_awake = on;
}

static void apply_duty(int permille)
{
    if (permille > 1000) permille = 1000;
    if (permille < -1000) permille = -1000;
    bool fwd = permille >= 0;
    if (s_flip) fwd = !fwd;
    gpio_set_level(PH_GPIO, fwd ? 1 : 0);
    uint32_t d = (uint32_t)(abs(permille) * PWM_MAX / 1000);
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, d);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    s_duty = permille;
}

static int64_t read_count(void)
{
    int c = 0;
    pcnt_unit_get_count(s_pcnt, &c);
    return c;
}

static int read_cs_mv(void)
{
    int sum = 0;
    for (int i = 0; i < 8; i++) {
        int raw = 0, mv = 0;
        adc_oneshot_read(s_adc, CS_ADC_CHAN, &raw);
        if (s_cali && adc_cali_raw_to_voltage(s_cali, raw, &mv) == ESP_OK) {
            sum += mv;
        } else {
            sum += raw * 3100 / 4095;
        }
    }
    return sum / 8;
}

static void hw_init(void)
{
    const gpio_config_t out = {
        .pin_bit_mask = (1ULL << PH_GPIO) | (1ULL << SLEEP_GPIO),
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&out));
    gpio_set_level(PH_GPIO, 0);
    gpio_set_level(SLEEP_GPIO, 0);

    const gpio_config_t btn = {
        .pin_bit_mask = 1ULL << BOOT_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&btn));

    const ledc_timer_config_t t = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = PWM_RES,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = PWM_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&t));
    const ledc_channel_config_t ch = {
        .gpio_num = EN_GPIO,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
        .hpoint = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&ch));

    const pcnt_unit_config_t ucfg = {
        .low_limit = -30000,
        .high_limit = 30000,
        .flags.accum_count = 1,
    };
    ESP_ERROR_CHECK(pcnt_new_unit(&ucfg, &s_pcnt));
    const pcnt_glitch_filter_config_t filt = {.max_glitch_ns = 1000};
    ESP_ERROR_CHECK(pcnt_unit_set_glitch_filter(s_pcnt, &filt));
    const pcnt_chan_config_t a_cfg = {.edge_gpio_num = ENC_A_GPIO, .level_gpio_num = ENC_B_GPIO};
    const pcnt_chan_config_t b_cfg = {.edge_gpio_num = ENC_B_GPIO, .level_gpio_num = ENC_A_GPIO};
    pcnt_channel_handle_t ca, cb;
    ESP_ERROR_CHECK(pcnt_new_channel(s_pcnt, &a_cfg, &ca));
    ESP_ERROR_CHECK(pcnt_new_channel(s_pcnt, &b_cfg, &cb));
    ESP_ERROR_CHECK(pcnt_channel_set_edge_action(ca, PCNT_CHANNEL_EDGE_ACTION_DECREASE, PCNT_CHANNEL_EDGE_ACTION_INCREASE));
    ESP_ERROR_CHECK(pcnt_channel_set_level_action(ca, PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE));
    ESP_ERROR_CHECK(pcnt_channel_set_edge_action(cb, PCNT_CHANNEL_EDGE_ACTION_INCREASE, PCNT_CHANNEL_EDGE_ACTION_DECREASE));
    ESP_ERROR_CHECK(pcnt_channel_set_level_action(cb, PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE));
    ESP_ERROR_CHECK(pcnt_unit_add_watch_point(s_pcnt, ucfg.high_limit));
    ESP_ERROR_CHECK(pcnt_unit_add_watch_point(s_pcnt, ucfg.low_limit));
    // Pull-ups in case the encoder's outputs are open-drain; harmless if they push-pull at 3.3 V.
    gpio_pullup_en(ENC_A_GPIO);
    gpio_pullup_en(ENC_B_GPIO);
    ESP_ERROR_CHECK(pcnt_unit_enable(s_pcnt));
    ESP_ERROR_CHECK(pcnt_unit_clear_count(s_pcnt));
    ESP_ERROR_CHECK(pcnt_unit_start(s_pcnt));

    const adc_oneshot_unit_init_cfg_t acfg = {.unit_id = ADC_UNIT_1};
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&acfg, &s_adc));
    const adc_oneshot_chan_cfg_t ccfg = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    ESP_ERROR_CHECK(adc_oneshot_config_channel(s_adc, CS_ADC_CHAN, &ccfg));
    const adc_cali_curve_fitting_config_t cal = {
        .unit_id = ADC_UNIT_1, .chan = CS_ADC_CHAN, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    if (adc_cali_create_scheme_curve_fitting(&cal, &s_cali) != ESP_OK) {
        s_cali = NULL;
        printf("(ADC calibration unavailable; current readings are approximate)\n");
    }

    driver_wake(true);
    vTaskDelay(pdMS_TO_TICKS(20));
    s_cs_offset_mv = read_cs_mv();
}

// ---------- control task ----------

static float out_rpm(float cps) { return cps * 60.0f / s_cpr; }
static float hub_dps(float cps) { return cps / (s_cpr * s_worm / 360.0f); }

typedef struct {
    bool active;
    cmd_t cmd;
    int64_t t0_us;
    int64_t start_count;
    int64_t target;
    int peak_ma;
    int64_t ma_sum;
    int ma_n;
    int64_t last_move_us;
    int64_t over_since_us;
    int64_t stop_at_us; // RUN: when to start ramping down
} motion_t;

static void finish(motion_t *m, const char *why, bool brake_now)
{
    if (brake_now) apply_duty(0);
    // Let the motor come to rest so the count includes any coast.
    for (int i = 0; i < 30; i++) {
        apply_duty(0);
        vTaskDelay(pdMS_TO_TICKS(TICK_MS));
    }
    int64_t c = read_count();
    s_count = c;
    int64_t moved = c - m->start_count;
    double secs = (esp_timer_get_time() - m->t0_us) / 1e6;
    printf("[%9.3f s] DONE (%s) after %.2f s: moved %+" PRId64 " counts = %+.3f motor turns = %+.2f hub deg; "
           "current avg %d mA, peak %d mA; position %" PRId64 "\n",
           now_s(), why, secs, moved, moved / s_cpr, moved / (s_cpr * s_worm / 360.0f),
           m->ma_n ? (int)(m->ma_sum / m->ma_n) : 0, m->peak_ma, c);
    if (m->cmd.kind == CMD_MOVE) {
        printf("            target %" PRId64 ", ended %+" PRId64 " counts from it\n", m->target, c - m->target);
    }
    if (m->cmd.kind == CMD_RUN && llabs(moved) > 50) {
        bool agree = (moved > 0) == (m->cmd.duty > 0);
        printf("            direction: %s duty gave %s counts -> %s\n", m->cmd.duty > 0 ? "+" : "-",
               moved > 0 ? "+" : "-",
               agree ? "encoder agrees with PH, good" : "encoder runs backwards: swap the A and B wires (D1/D2)");
    }
    m->active = false;
}

static void control_task(void *arg)
{
    motion_t m = {0};
    int64_t prev_count = read_count();
    int tick = 0;
    int ramp_step = 1000 * TICK_MS / (s_ramp_ms > 0 ? s_ramp_ms : 1);
    TickType_t wake = xTaskGetTickCount();

    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(TICK_MS));
        int64_t now = esp_timer_get_time();
        int64_t c = read_count();
        float inst_cps = (float)(c - prev_count) * (1000.0f / TICK_MS);
        prev_count = c;
        s_count = c;
        s_cps = 0.8f * s_cps + 0.2f * inst_cps;
        s_cs_mv = read_cs_mv();
        int ma = (int)((s_cs_mv - s_cs_offset_mv) * 1000.0f / CS_MV_PER_A);
        if (ma < 0) ma = 0;
        s_ma = (s_ma * 3 + ma) / 4;

        cmd_t cmd;
        if (xQueueReceive(s_cmds, &cmd, 0) == pdTRUE) {
            if (cmd.kind == CMD_STOP) {
                if (m.active) finish(&m, "stop command", true);
                else apply_duty(0);
                continue;
            }
            if (m.active) finish(&m, "replaced by a new command", true);
            driver_wake(true);
            ramp_step = 1000 * TICK_MS / (s_ramp_ms > 0 ? s_ramp_ms : 1);
            memset(&m, 0, sizeof(m));
            m.active = true;
            m.cmd = cmd;
            m.t0_us = now;
            m.start_count = c;
            m.last_move_us = now;
            if (cmd.kind == CMD_MOVE) m.target = c + cmd.delta;
            if (cmd.kind == CMD_RUN) m.stop_at_us = now + (int64_t)cmd.ms * 1000;
        }
        if (!m.active) continue;

        if (gpio_get_level(BOOT_GPIO) == 0) {
            finish(&m, "BOOT button", true);
            continue;
        }
        if (now - m.t0_us > (int64_t)s_max_ms * 1000) {
            finish(&m, "time cap (set maxms)", true);
            continue;
        }

        // Current: trip if over the limit for TRIP_HOLD_MS.
        if (s_ma > m.peak_ma) m.peak_ma = s_ma;
        if (s_duty != 0) {
            m.ma_sum += s_ma;
            m.ma_n++;
        }
        if (s_ma > s_trip_ma) {
            if (!m.over_since_us) m.over_since_us = now;
            if (now - m.over_since_us > TRIP_HOLD_MS * 1000) {
                finish(&m, "OVER-CURRENT", true);
                continue;
            }
        } else {
            m.over_since_us = 0;
        }

        // Stall or dead encoder: driving hard enough, but no counts.
        if (inst_cps != 0) m.last_move_us = now;
        if (abs(s_duty) >= STALL_MIN_DUTY && now - m.last_move_us > STALL_MS * 1000) {
            finish(&m, s_ma > 300 ? "STALL: current but no counts (binding or jam)" : s_ma < 50 ? "NO CURRENT, NO COUNTS: motor power path open (12 V, OUT1/OUT2 leads, EN, SLP)" : "NO COUNTS: check encoder wiring/power", true);
            continue;
        }

        // Work out the duty we want this tick.
        int want = 0;
        if (m.cmd.kind == CMD_RUN) {
            want = now < m.stop_at_us ? m.cmd.duty : 0;
            if (now >= m.stop_at_us && s_duty == 0) {
                finish(&m, "time up", false);
                continue;
            }
        } else {
            int64_t rem = m.target - c;
            int64_t dir = m.cmd.delta >= 0 ? 1 : -1;
            if (rem * dir <= 0) {
                finish(&m, "reached target", true);
                continue;
            }
            if ((c - m.start_count) * dir < -WRONG_WAY_CNT) {
                finish(&m, "WRONG WAY: encoder counts against PH; swap A/B (D1/D2) or `set flip 1`", true);
                continue;
            }
            int mag = m.cmd.duty;
            if (llabs(rem) < s_approach && mag > s_approach_pct * 10) mag = s_approach_pct * 10;
            want = (int)(dir * mag);
        }

        // Ramp toward it (approach slow-downs and run ends ramp too).
        int d = s_duty;
        if (want > d) d = (want - d > ramp_step) ? d + ramp_step : want;
        else if (want < d) d = (d - want > ramp_step) ? d - ramp_step : want;
        apply_duty(d);

        if (s_log && ++tick % LOG_EVERY == 0) {
            printf("[%9.3f s] duty %+5.1f %%  pos %8" PRId64 "  %+7.0f cnt/s = %+6.1f motor rpm = %+5.1f hub deg/s  %5d mA\n",
                   now_s(), s_duty / 10.0, c, s_cps, out_rpm(s_cps), hub_dps(s_cps), s_ma);
        }
    }
}

// ---------- console ----------

static void send(cmd_t c) { xQueueSend(s_cmds, &c, portMAX_DELAY); }

static int pct_arg(const char *s, int dflt)
{
    if (!s) return dflt;
    int p = atoi(s);
    if (p > 100) p = 100;
    if (p < -100) p = -100;
    return p;
}

static void print_help(void)
{
    printf("Commands (+ means PH high, unless `set flip 1`):\n"
           "  run PCT [MS]        drive at PCT %% duty (-100..100) for MS ms (default 1000), ramped\n"
           "  rev N [PCT]         move N motor-output-shaft turns (e.g. rev 1, rev -0.5), default 30 %%\n"
           "  hub DEG [PCT]       move DEG degrees at the worm's output (hub), default 50 %%\n"
           "  counts N [PCT]      move N encoder counts, default 30 %%\n"
           "  stop                brake now (an empty line or the BOOT button also stops)\n"
           "  status              position, speed, current, raw encoder pins\n"
           "  zero                set the position to 0\n"
           "  sleep | wake        DRV8874 SLEEP low/high (motor coasts while asleep)\n"
           "  log on|off          live 100 ms lines while moving\n"
           "  set NAME VALUE      cpr %.1f, worm %.0f, ramp %d ms, trip %d mA, maxms %d,\n"
           "                      approach %d counts, apct %d %%, flip %d\n",
           s_cpr, s_worm, s_ramp_ms, s_trip_ma, s_max_ms, s_approach, s_approach_pct, s_flip);
}

static void handle_line(char *line)
{
    printf("> %s\n", line);
    char *cmd = strtok(line, " ");
    char *a1 = strtok(NULL, " ");
    char *a2 = strtok(NULL, " ");
    if (!cmd) return;

    if (!strcmp(cmd, "stop")) {
        send((cmd_t){.kind = CMD_STOP});
    } else if (!strcmp(cmd, "run") && a1) {
        int ms = a2 ? atoi(a2) : 1000;
        if (ms < 50) ms = 50;
        if (ms > s_max_ms) ms = s_max_ms;
        send((cmd_t){.kind = CMD_RUN, .duty = pct_arg(a1, 0) * 10, .ms = ms});
    } else if ((!strcmp(cmd, "rev") || !strcmp(cmd, "hub") || !strcmp(cmd, "counts")) && a1) {
        double v = atof(a1);
        double counts = !strcmp(cmd, "rev") ? v * s_cpr : !strcmp(cmd, "hub") ? v * s_cpr * s_worm / 360.0 : v;
        int pct = abs(pct_arg(a2, !strcmp(cmd, "hub") ? 50 : 30));
        if (fabs(counts) < 1) {
            printf("?? too small\n");
            return;
        }
        printf("move %+.0f counts at %d %%\n", counts, pct);
        send((cmd_t){.kind = CMD_MOVE, .duty = pct * 10, .delta = (int64_t)llround(counts)});
    } else if (!strcmp(cmd, "status")) {
        printf("[%9.3f s] pos %" PRId64 " (%.3f motor turns, %.2f hub deg)  duty %+.1f %%  %+.0f cnt/s  %d mA  "
               "CS %d mV (offset %d)  enc A=%d B=%d  driver %s\n",
               now_s(), s_count, s_count / s_cpr, s_count / (s_cpr * s_worm / 360.0f), s_duty / 10.0, s_cps, s_ma,
               s_cs_mv, s_cs_offset_mv, gpio_get_level(ENC_A_GPIO), gpio_get_level(ENC_B_GPIO),
               s_awake ? "awake" : "asleep");
    } else if (!strcmp(cmd, "zero")) {
        pcnt_unit_clear_count(s_pcnt);
        printf("position zeroed\n");
    } else if (!strcmp(cmd, "sleep")) {
        send((cmd_t){.kind = CMD_STOP});
        vTaskDelay(pdMS_TO_TICKS(400));
        driver_wake(false);
        printf("driver asleep (outputs open, motor coasts)\n");
    } else if (!strcmp(cmd, "wake")) {
        driver_wake(true);
        printf("driver awake\n");
    } else if (!strcmp(cmd, "log") && a1) {
        s_log = !strcmp(a1, "on");
        printf("log %s\n", s_log ? "on" : "off");
    } else if (!strcmp(cmd, "set") && a1 && a2) {
        double v = atof(a2);
        if (!strcmp(a1, "cpr") && v > 1) s_cpr = (float)v;
        else if (!strcmp(a1, "worm") && v >= 1) s_worm = (float)v;
        else if (!strcmp(a1, "ramp") && v >= 0) s_ramp_ms = (int)v;
        else if (!strcmp(a1, "trip") && v >= 100 && v <= 4000) s_trip_ma = (int)v;
        else if (!strcmp(a1, "maxms") && v >= 100 && v <= 60000) s_max_ms = (int)v;
        else if (!strcmp(a1, "approach") && v >= 0) s_approach = (int)v;
        else if (!strcmp(a1, "apct") && v >= 5 && v <= 100) s_approach_pct = (int)v;
        else if (!strcmp(a1, "flip")) s_flip = v != 0;
        else {
            printf("?? bad setting or value\n");
            return;
        }
        print_help();
    } else if (!strcmp(cmd, "help") || !strcmp(cmd, "?")) {
        print_help();
    } else {
        printf("?? bad command; type help\n");
    }
}

static void console_task(void *arg)
{
    char line[96];
    size_t n = 0;
    uint8_t prev = 0;
    for (;;) {
        uint8_t c;
        if (usb_serial_jtag_read_bytes(&c, 1, portMAX_DELAY) != 1) continue;
        bool crlf = (c == '\n' && prev == '\r');
        prev = c;
        if (crlf) continue;  // the \n of a \r\n pair is not a second (empty) line
        if (c == '\r' || c == '\n') {
            line[n] = 0;
            if (n == 0) {
                // A bare Enter is a panic stop.
                if (s_duty != 0) send((cmd_t){.kind = CMD_STOP});
            } else {
                for (size_t i = 0; i < n; i++) line[i] = (char)tolower((unsigned char)line[i]);
                handle_line(line);
            }
            n = 0;
        } else if (n < sizeof(line) - 1 && isprint(c)) {
            line[n++] = (char)c;
        }
    }
}

void app_main(void)
{
    usb_serial_jtag_driver_config_t usb_cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb_cfg));
    usb_serial_jtag_vfs_use_driver();
    setvbuf(stdout, NULL, _IONBF, 0);

    s_cmds = xQueueCreate(4, sizeof(cmd_t));
    hw_init();

    printf("\nTV mount swivel bench test (Yellow Jacket 50.9:1 + DRV8874)\n"
           "EN D3, PH D4, SLEEP D5, encoder D1/D2, current D0. PMODE must be on GND.\n"
           "Current-sense offset at rest: %d mV. Stops on: time cap, %d mA, stall, BOOT, Enter.\n\n",
           s_cs_offset_mv, s_trip_ma);
    print_help();

    xTaskCreate(control_task, "control", 4096, NULL, 10, NULL);
    xTaskCreate(console_task, "console", 4096, NULL, 5, NULL);
}
