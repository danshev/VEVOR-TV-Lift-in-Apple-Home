// VEVOR TV lift: bus-test firmware for the Seeed XIAO ESP32C6 (CAPTURE_PLAN §4, tests 2-4).
//
// Sends handset command frames to the box and prints what the box reports back.
// Commands arrive as text lines over the XIAO's USB-C (tools/bus_test.py sends
// them). It is a test tool, not the product firmware.
//
// Safety, because the box latches E1/E2 and has no dead-man timeout (RESEARCH §4c):
//   - Guard: if the box reports moving `guard` ms after the last non-E3 command,
//     send E3 (Release). Default 3000 ms; the `guard` command changes it.
//   - Every stop re-sends E3 every 1.5 s until the box reports stopped. Never faster:
//     an E3 every 300 ms kept the box creeping at ~5 mm/s instead of stopping.
//   - Status frames stop arriving while moving: treat it as moving and stop.
//   - The XIAO's BOOT button (GPIO9) stops at any time.
//
// Wiring (notes/img/esp-wiring.svg): D9 (GPIO20) <- LV2/HV2 <- terminal 4 (box status),
// D8 (GPIO19) -> LV3/HV3 -> terminal 2 (commands to the box). D7/D10 are not used.
//
// Console commands (one per line):
//   op XX            send 55 AA XX XX XX (e.g. op E1)
//   send XX XX ...   send raw bytes (up to 32)
//   hello            send the handset's power-up hello: 55 AA AB AB AB x21, back to back
//   tap up|down MS   E1/E2, wait MS, then stop
//   stop             E3, repeated until the box reports stopped
//   guard MS         auto-stop after MS of motion without a new command (500-70000)
//   status           print the last status frame and settings

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/uart.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "vevor_proto.h"

#define LIFT_UART      UART_NUM_1
#define LIFT_RX_GPIO   20      // XIAO D9
#define LIFT_TX_GPIO   19      // XIAO D8
#define BOOT_GPIO      9       // XIAO BOOT button, low when pressed
#define LIFT_BAUD      9600
#define RX_BUF_SIZE    1024
#define GAP_RESYNC_US  (20 * 1000)
#define FRAME_STALE_US (500 * 1000)
#define STOP_RETRY_US  (1500 * 1000)  // the box needs ~0.6 s to stop; repeating E3 sooner keeps it creeping (test 2)
#define STOP_MAX_TRIES 6

static SemaphoreHandle_t s_tx_lock;

// Shared state. Written by the listen task (frames) and the command side (sends).
static volatile uint8_t s_ss;            // last status SS
static volatile uint16_t s_height;       // last status height
static volatile int64_t s_last_frame_us; // last status/heartbeat frame
static volatile int64_t s_last_go_us;    // last command other than E3
static volatile uint32_t s_guard_ms = 3000;
static volatile bool s_stopping;
static volatile int64_t s_last_e3_us;
static volatile int s_stop_tries;
static volatile int s_still_frames;      // consecutive not-moving frames while stopping

static double now_s(void)
{
    return esp_timer_get_time() / 1e6;
}

static bool moving(void)
{
    bool stale = esp_timer_get_time() - s_last_frame_us > FRAME_STALE_US;
    return (s_ss & 0x04) || (stale && s_last_go_us > 0);
}

static void tx(const uint8_t *b, size_t n, const char *why)
{
    xSemaphoreTake(s_tx_lock, portMAX_DELAY);
    uart_write_bytes(LIFT_UART, b, n);
    uart_wait_tx_done(LIFT_UART, pdMS_TO_TICKS(200));
    xSemaphoreGive(s_tx_lock);
    printf("[%9.3f s] TX   ", now_s());
    for (size_t i = 0; i < n && i < 16; i++) {
        printf(" %02X", b[i]);
    }
    if (n > 16) {
        printf(" ... (%u bytes)", (unsigned)n);
    }
    printf("%s%s\n", why ? "  " : "", why ? why : "");
}

static void send_op(uint8_t op, const char *why)
{
    const uint8_t f[5] = {0x55, 0xAA, op, op, op};
    if (op != 0xE3) {
        s_last_go_us = esp_timer_get_time();
        s_stopping = false;
    }
    tx(f, sizeof(f), why);
}

static void start_stop(const char *why)
{
    s_stop_tries = 1;
    s_still_frames = 0;
    s_last_e3_us = esp_timer_get_time();
    s_stopping = true;
    send_op(0xE3, why);
}

// Guard, stop retries and the BOOT button, every 20 ms.
static void guard_task(void *arg)
{
    bool button_was = false;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(20));
        int64_t t = esp_timer_get_time();
        bool button = gpio_get_level(BOOT_GPIO) == 0;
        if (button && !button_was) {
            start_stop("<- BOOT button");
        }
        button_was = button;

        if (s_stopping) {
            if (s_still_frames >= 2) {
                s_stopping = false;
                s_last_go_us = 0;
                printf("[%9.3f s] STOPPED at height %u (%.1f cm) after %d x E3\n", now_s(), s_height,
                       s_height / (double)VEVOR_COUNTS_PER_CM, s_stop_tries);
            } else if (t - s_last_e3_us > STOP_RETRY_US) {
                if (s_stop_tries >= STOP_MAX_TRIES) {
                    printf("[%9.3f s] !! STILL MOVING after %d x E3. Cut the lift's power.\n", now_s(),
                           s_stop_tries);
                    s_stop_tries = 0;  // keep trying, and keep shouting
                }
                s_stop_tries++;
                s_last_e3_us = t;
                send_op(0xE3, "(retry)");
            }
        } else if (s_last_go_us > 0 && moving() &&
                   t - s_last_go_us > (int64_t)s_guard_ms * 1000) {
            char why[64];
            snprintf(why, sizeof(why), "<- GUARD: moving %" PRIu32 " ms after the last command", s_guard_ms);
            start_stop(why);
        } else if (s_last_go_us > 0 && !moving() && t - s_last_go_us > 2000000) {
            s_last_go_us = 0;  // the box stopped by itself (limit or preset); nothing to guard
        }
    }
}

static void print_frame(const vevor_frame_t *f)
{
    switch (f->kind) {
    case VEVOR_STATUS:
        printf("[%9.3f s] RX   height %5u (%5.1f cm) | last dir %-4s | SS %02X %s\n", now_s(), f->height,
               f->height / (double)VEVOR_COUNTS_PER_CM, vevor_dir_name(f->tt), f->ss, vevor_state_name(f->ss));
        break;
    case VEVOR_HEARTBEAT:
        printf("[%9.3f s] RX   heartbeat TT %02X | last dir %-4s | SS %02X %s\n", now_s(), f->tt,
               vevor_dir_name(f->tt), f->ss, vevor_state_name(f->ss));
        break;
    default:
        printf("[%9.3f s] RX   %s frame | %02X %02X %02X %02X %02X %02X\n", now_s(),
               f->kind == VEVOR_BOOT ? "Dx reply" : "UNKNOWN", f->raw[0], f->raw[1], f->raw[2], f->raw[3],
               f->raw[4], f->raw[5]);
        break;
    }
}

static void listen_task(void *arg)
{
    QueueHandle_t events = (QueueHandle_t)arg;
    vevor_parser_t parser;
    vevor_parser_init(&parser);
    vevor_frame_t last_status = {0}, last_hb = {0};
    uint8_t buf[128];
    int64_t last_byte_us = 0;
    uint32_t junk_seen = 0;

    for (;;) {
        uart_event_t ev;
        if (!xQueueReceive(events, &ev, pdMS_TO_TICKS(100))) {
            continue;
        }
        if (ev.type != UART_DATA) {
            if (ev.type == UART_FIFO_OVF || ev.type == UART_BUFFER_FULL) {
                uart_flush_input(LIFT_UART);
                xQueueReset(events);
                vevor_parser_resync(&parser);
            }
            printf("[%9.3f s] RX   UART error (event %d)\n", now_s(), ev.type);
            continue;
        }
        int64_t t = esp_timer_get_time();
        if (t - last_byte_us > GAP_RESYNC_US) {
            vevor_parser_resync(&parser);
        }
        last_byte_us = t;
        size_t left = ev.size;
        while (left > 0) {
            int n = uart_read_bytes(LIFT_UART, buf, left < sizeof(buf) ? left : sizeof(buf), 0);
            if (n <= 0) {
                break;
            }
            left -= (size_t)n;
            for (int i = 0; i < n; i++) {
                vevor_frame_t f;
                if (!vevor_parser_feed(&parser, buf[i], &f)) {
                    continue;
                }
                bool changed = true;
                if (f.kind == VEVOR_STATUS) {
                    changed = memcmp(f.raw, last_status.raw, VEVOR_FRAME_LEN) != 0;
                    last_status = f;
                    s_height = f.height;
                } else if (f.kind == VEVOR_HEARTBEAT) {
                    changed = memcmp(f.raw, last_hb.raw, VEVOR_FRAME_LEN) != 0;
                    last_hb = f;
                }
                if (f.kind == VEVOR_STATUS || f.kind == VEVOR_HEARTBEAT) {
                    s_ss = f.ss;
                    s_last_frame_us = t;
                    s_still_frames = (f.ss & 0x04) ? 0 : s_still_frames + 1;
                }
                if (changed) {
                    print_frame(&f);
                }
            }
        }
        if (parser.junk != junk_seen) {
            printf("[%9.3f s] RX   %" PRIu32 " junk bytes\n", now_s(), parser.junk - junk_seen);
            junk_seen = parser.junk;
        }
    }
}

static int parse_hex_bytes(char *s, uint8_t *out, int max)
{
    int n = 0;
    for (char *tok = strtok(s, " ,"); tok && n < max; tok = strtok(NULL, " ,")) {
        char *end;
        long v = strtol(tok, &end, 16);
        if (*end || v < 0 || v > 0xFF) {
            return -1;
        }
        out[n++] = (uint8_t)v;
    }
    return n;
}

static void handle_line(char *line)
{
    char *cmd = strtok(line, " ");
    char *rest = strtok(NULL, "");
    if (!cmd) {
        return;
    }
    printf("[%9.3f s] CMD  %s%s%s\n", now_s(), cmd, rest ? " " : "", rest ? rest : "");
    if (!strcmp(cmd, "op") && rest) {
        uint8_t b;
        if (parse_hex_bytes(rest, &b, 1) == 1) {
            if (b == 0xE3) {
                start_stop(NULL);
            } else {
                send_op(b, NULL);
            }
            return;
        }
    } else if (!strcmp(cmd, "send") && rest) {
        uint8_t b[32];
        int n = parse_hex_bytes(rest, b, sizeof(b));
        if (n > 0) {
            s_last_go_us = esp_timer_get_time();
            s_stopping = false;
            tx(b, (size_t)n, NULL);
            return;
        }
    } else if (!strcmp(cmd, "hello")) {
        uint8_t b[21 * 5];
        for (int i = 0; i < 21; i++) {
            memcpy(&b[i * 5], (const uint8_t[]){0x55, 0xAA, 0xAB, 0xAB, 0xAB}, 5);
        }
        tx(b, sizeof(b), "(hello x21)");
        return;
    } else if (!strcmp(cmd, "tap") && rest) {
        char dir[8];
        int ms;
        if (sscanf(rest, "%7s %d", dir, &ms) == 2 && ms > 0 && ms <= 10000 &&
            (!strcmp(dir, "up") || !strcmp(dir, "down"))) {
            send_op(!strcmp(dir, "up") ? 0xE1 : 0xE2, NULL);
            vTaskDelay(pdMS_TO_TICKS(ms));
            start_stop(NULL);
            return;
        }
    } else if (!strcmp(cmd, "stop")) {
        start_stop(NULL);
        return;
    } else if (!strcmp(cmd, "guard") && rest) {
        int ms = atoi(rest);
        if (ms >= 500 && ms <= 70000) {
            s_guard_ms = (uint32_t)ms;
            printf("[%9.3f s] guard %" PRIu32 " ms\n", now_s(), s_guard_ms);
            return;
        }
    } else if (!strcmp(cmd, "status")) {
        printf("[%9.3f s] height %u (%.1f cm), SS %02X %s, guard %" PRIu32 " ms, %s\n", now_s(), s_height,
               s_height / (double)VEVOR_COUNTS_PER_CM, s_ss, vevor_state_name(s_ss), s_guard_ms,
               moving() ? "MOVING" : "still");
        return;
    }
    printf("[%9.3f s] ?? bad command. op XX | send XX.. | hello | tap up|down MS | stop | guard MS | status\n",
           now_s());
}

static void console_task(void *arg)
{
    char line[128];
    size_t n = 0;
    for (;;) {
        uint8_t c;
        if (usb_serial_jtag_read_bytes(&c, 1, portMAX_DELAY) != 1) {
            continue;
        }
        if (c == '\r' || c == '\n') {
            line[n] = 0;
            if (n > 0) {
                for (size_t i = 0; i < n; i++) {
                    line[i] = (char)tolower((unsigned char)line[i]);
                }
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

    printf("\nVEVOR lift bus-test firmware\n"
           "RX D9 (GPIO20) <- terminal 4, TX D8 (GPIO19) -> terminal 2, %d 8N1.\n"
           "Auto-stop (E3) after %" PRIu32 " ms of motion without a command; BOOT button stops.\n\n",
           LIFT_BAUD, s_guard_ms);

    s_tx_lock = xSemaphoreCreateMutex();
    const gpio_config_t btn = {
        .pin_bit_mask = 1ULL << BOOT_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&btn));

    const uart_config_t cfg = {
        .baud_rate = LIFT_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    QueueHandle_t events;
    ESP_ERROR_CHECK(uart_driver_install(LIFT_UART, RX_BUF_SIZE, 0, 20, &events, 0));
    ESP_ERROR_CHECK(uart_param_config(LIFT_UART, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(LIFT_UART, LIFT_TX_GPIO, LIFT_RX_GPIO, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    ESP_ERROR_CHECK(uart_set_rx_timeout(LIFT_UART, 3));

    xTaskCreate(listen_task, "listen", 4096, events, 12, NULL);
    xTaskCreate(guard_task, "guard", 3072, NULL, 11, NULL);
    xTaskCreate(console_task, "console", 4096, NULL, 5, NULL);
}
