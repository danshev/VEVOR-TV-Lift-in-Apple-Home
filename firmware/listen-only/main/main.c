// VEVOR TV lift: listen-only firmware for the Seeed XIAO ESP32C6.
//
// Reads the box's status frames through the level shifter and prints them over
// the XIAO's USB-C (USB Serial/JTAG). It NEVER transmits: no TX pin is assigned,
// and the Up/Down line pins (D7/GPIO17, D10/GPIO18) and the TX pin (D8/GPIO19)
// are never configured, so they stay high-impedance.
//
// Wiring (notes/img/esp-wiring.svg): breakout terminal 4 (purple) -> shifter HV2,
// shifter LV2 -> D9 (GPIO20). Shifter HV = terminal 5, LV = 3V3, GND both sides.

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "driver/uart.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "vevor_proto.h"

#define LIFT_UART      UART_NUM_1
#define LIFT_RX_GPIO   20      // XIAO D9
#define LIFT_BAUD      9600
#define RX_BUF_SIZE    1024
#define STATS_PERIOD_US (5 * 1000 * 1000)
#define GAP_RESYNC_US  (20 * 1000)  // frames are 74.6 ms apart; bytes ~1 ms apart

static double now_s(void)
{
    return esp_timer_get_time() / 1e6;
}

static void print_frame(const vevor_frame_t *f)
{
    switch (f->kind) {
    case VEVOR_STATUS:
        printf("[%9.3f s] height %5u (%5.1f cm) | last dir %-4s | SS %02X %s\n", now_s(),
               f->height, f->height / (double)VEVOR_COUNTS_PER_CM, vevor_dir_name(f->tt), f->ss,
               vevor_state_name(f->ss));
        break;
    case VEVOR_HEARTBEAT:
        printf("[%9.3f s] heartbeat TT %02X  | last dir %-4s | SS %02X %s\n", now_s(), f->tt,
               vevor_dir_name(f->tt), f->ss, vevor_state_name(f->ss));
        break;
    case VEVOR_BOOT:
        printf("[%9.3f s] box boot frame   | %02X %02X %02X %02X %02X %02X\n", now_s(), f->raw[0],
               f->raw[1], f->raw[2], f->raw[3], f->raw[4], f->raw[5]);
        break;
    default:
        printf("[%9.3f s] UNKNOWN frame    | %02X %02X %02X %02X %02X %02X\n", now_s(), f->raw[0],
               f->raw[1], f->raw[2], f->raw[3], f->raw[4], f->raw[5]);
        break;
    }
}

typedef struct {
    uint32_t status, heartbeat, boot, other, uart_errors;
    int64_t first_us, last_us;  // frame arrival times, for the average interval
} stats_t;

static void print_stats(stats_t *s, uint32_t junk)
{
    uint32_t frames = s->status + s->heartbeat + s->boot + s->other;
    printf("[%9.3f s] -- last 5 s: %" PRIu32 " status, %" PRIu32 " heartbeat, %" PRIu32
           " boot, %" PRIu32 " unknown, %" PRIu32 " junk bytes, %" PRIu32 " UART errors",
           now_s(), s->status, s->heartbeat, s->boot, s->other, junk, s->uart_errors);
    if (frames > 1) {
        printf(", avg interval %.1f ms", (s->last_us - s->first_us) / 1000.0 / (frames - 1));
    }
    printf("\n");
    if (frames == 0 && junk == 0) {
        printf("             No data on D9 (GPIO20). Is the lift box powered? Check terminal 4 -> HV2,\n"
               "             LV2 -> D9, blue (terminal 5) -> HV, 3V3 -> LV, and both GNDs.\n");
    } else if (junk > 10 || s->uart_errors > 0 || s->other > 0) {
        printf("             Data looks garbled. Check the grounds (gray terminal 3 and XIAO GND)\n"
               "             and that HV reads ~5 V and LV ~3.3 V.\n");
    }
    memset(s, 0, sizeof(*s));
}

static void listen_task(void *arg)
{
    QueueHandle_t events = (QueueHandle_t)arg;
    vevor_parser_t parser;
    vevor_parser_init(&parser);
    stats_t stats = {0};

    // Only print what changed, so a still lift prints one line, not 13 per second.
    vevor_frame_t last_status = {0}, last_hb = {0};
    bool have_status = false, have_hb = false;

    uint8_t buf[128];
    int64_t last_byte_us = 0, next_stats_us = esp_timer_get_time() + STATS_PERIOD_US;
    uint32_t junk_reported = 0;

    for (;;) {
        uart_event_t ev;
        if (xQueueReceive(events, &ev, pdMS_TO_TICKS(100))) {
            switch (ev.type) {
            case UART_DATA: {
                int64_t t = esp_timer_get_time();
                if (t - last_byte_us > GAP_RESYNC_US) {
                    vevor_parser_resync(&parser);  // a gap means any partial frame is stale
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
                        if (stats.first_us == 0) {
                            stats.first_us = t;
                        }
                        stats.last_us = t;
                        bool changed = true;
                        switch (f.kind) {
                        case VEVOR_STATUS:
                            stats.status++;
                            changed = !have_status || memcmp(f.raw, last_status.raw, VEVOR_FRAME_LEN) != 0;
                            last_status = f;
                            have_status = true;
                            break;
                        case VEVOR_HEARTBEAT:
                            stats.heartbeat++;
                            changed = !have_hb || memcmp(f.raw, last_hb.raw, VEVOR_FRAME_LEN) != 0;
                            last_hb = f;
                            have_hb = true;
                            break;
                        case VEVOR_BOOT:
                            stats.boot++;
                            break;
                        default:
                            stats.other++;
                            break;
                        }
                        if (changed) {
                            print_frame(&f);
                        }
                    }
                }
                break;
            }
            case UART_FIFO_OVF:
            case UART_BUFFER_FULL:
                stats.uart_errors++;
                uart_flush_input(LIFT_UART);
                xQueueReset(events);
                vevor_parser_resync(&parser);
                break;
            case UART_FRAME_ERR:
            case UART_PARITY_ERR:
            case UART_BREAK:
                stats.uart_errors++;
                break;
            default:
                break;
            }
        }
        if (esp_timer_get_time() >= next_stats_us) {
            print_stats(&stats, parser.junk - junk_reported);
            junk_reported = parser.junk;
            next_stats_us += STATS_PERIOD_US;
        }
    }
}

void app_main(void)
{
    printf("\nVEVOR lift listen-only firmware\n"
           "UART1 RX on D9 (GPIO20), %d 8N1. No TX pin: this firmware never transmits.\n"
           "Prints each status change, plus a summary every 5 s.\n\n",
           LIFT_BAUD);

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
    // RX only. TX, RTS and CTS are left unassigned, so no pin is ever driven.
    ESP_ERROR_CHECK(uart_set_pin(LIFT_UART, UART_PIN_NO_CHANGE, LIFT_RX_GPIO, UART_PIN_NO_CHANGE,
                                 UART_PIN_NO_CHANGE));
    // Deliver data ~3 byte-times after the line goes quiet, i.e. once per frame.
    ESP_ERROR_CHECK(uart_set_rx_timeout(LIFT_UART, 3));

    xTaskCreate(listen_task, "listen", 4096, events, 10, NULL);
}
