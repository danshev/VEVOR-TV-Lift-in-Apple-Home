#include "lift_io.h"

#include <stddef.h>

#include "sdkconfig.h"

static const uint8_t kOpcode[] = {0x00, 0xE1, 0xE2, 0xE3};  // indexed by lift_send_t
static const char *kSendName[] = {"", "UP (E1)", "DOWN (E2)", "RELEASE (E3)"};

void lift_io_ctrl_cfg(lift_cfg_t *out)
{
    *out = (lift_cfg_t){
        .bottom = CONFIG_VEVOR_LIFT_BOTTOM,
        .top = CONFIG_VEVOR_LIFT_TOP,
        .coast = CONFIG_VEVOR_LIFT_COAST,
        .tolerance = 22,           // ~5 mm
        .frame_timeout_ms = 400,   // ~5 missed frames
        .start_timeout_ms = 1500,
        .stall_ms = 1200,
        .max_move_ms = 65000,      // full stroke down is ~50.5 s on our unit
        .release_retry_ms = 1500,  // the box takes ~0.6 s to stop; a faster E3 keeps it creeping
        .settle_ms = 250,
        .duty_on_ms = (uint32_t)CONFIG_VEVOR_LIFT_DUTY_ON_S * 1000,
        .duty_off_ms = (uint32_t)CONFIG_VEVOR_LIFT_DUTY_OFF_S * 1000,
        .speed_up_cps = 114,   // measured average over a full stroke (RESEARCH §4c)
        .speed_down_cps = 88,
    };
}

const char *lift_io_send_name(lift_send_t cmd)
{
    return (unsigned)cmd < sizeof(kSendName) / sizeof(kSendName[0]) ? kSendName[cmd] : "?";
}

#if CONFIG_VEVOR_LIFT_SIMULATED

static lift_sim_t s_sim;

void lift_io_init(uint32_t now_ms)
{
    const uint32_t span = CONFIG_VEVOR_LIFT_TOP - CONFIG_VEVOR_LIFT_BOTTOM;
    const lift_sim_cfg_t cfg = {
        .bottom = CONFIG_VEVOR_LIFT_BOTTOM,
        .top = CONFIG_VEVOR_LIFT_TOP,
        .start_height = (uint16_t)(CONFIG_VEVOR_LIFT_BOTTOM + span * CONFIG_VEVOR_LIFT_SIM_START_PCT / 100),
        .speed_cps = (uint32_t)CONFIG_VEVOR_LIFT_SIM_SPEED_MM_S * VEVOR_COUNTS_PER_CM / 10,
        .speed_down_cps = (uint32_t)CONFIG_VEVOR_LIFT_SIM_DOWN_SPEED_MM_S * VEVOR_COUNTS_PER_CM / 10,
        .coast = CONFIG_VEVOR_LIFT_COAST,
        .frame_period_ms = 75,
#if CONFIG_VEVOR_LIFT_SIM_START_IN_RST
        .start_in_rst = true,
#else
        .start_in_rst = false,
#endif
        .start_delay_ms = CONFIG_VEVOR_LIFT_SIM_START_DELAY_MS,
        .start_ack_ms = 90,  // ours shows moving ~90 ms after E1/E2 and ignores an earlier E3
    };
    lift_sim_init(&s_sim, &cfg, now_ms);
}

void lift_io_send(lift_send_t cmd)
{
    if (cmd != LIFT_SEND_NONE) {
        lift_sim_command(&s_sim, kOpcode[cmd]);
    }
}

bool lift_io_poll(uint32_t now_ms, vevor_frame_t *out)
{
    return lift_sim_step(&s_sim, now_ms, out);
}

bool lift_io_simulated(void)
{
    return true;
}

lift_sim_t *lift_io_sim(void)
{
    return &s_sim;
}

#elif CONFIG_VEVOR_LIFT_UART

// The real box, through the BSS138 level shifter (notes/img/esp-wiring.svg):
//   TX D8 (GPIO19) -> LV3/HV3 -> terminal 2, the handset's command line
//   RX D9 (GPIO20) <- LV2/HV2 <- terminal 4, the box's status frames
// The handset must be unplugged: it drives terminal 2 too. The box obeys these
// frames directly, with no hello or wake first (RESEARCH.md §4d).

#include "driver/uart.h"
#include "esp_log.h"

#define LIFT_UART    UART_NUM_1
#define LIFT_TX_GPIO 19
#define LIFT_RX_GPIO 20
#define LIFT_BAUD    9600

static const char *TAG = "lift_io";
static vevor_parser_t s_parser;
static bool s_uart_ok;

void lift_io_init(uint32_t now_ms)
{
    (void)now_ms;
    vevor_parser_init(&s_parser);
    const uart_config_t cfg = {
        .baud_rate = LIFT_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    // 1 KB of RX buffer holds ~13 s of frames if the control loop stalls.
    esp_err_t err = uart_driver_install(LIFT_UART, 1024, 0, 0, NULL, 0);
    if (err == ESP_OK) err = uart_param_config(LIFT_UART, &cfg);
    if (err == ESP_OK) err = uart_set_pin(LIFT_UART, LIFT_TX_GPIO, LIFT_RX_GPIO, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    s_uart_ok = err == ESP_OK;
    if (s_uart_ok) {
        ESP_LOGI(TAG, "UART to the box: TX D8 (GPIO%d) -> terminal 2, RX D9 (GPIO%d) <- terminal 4, %d 8N1",
                 LIFT_TX_GPIO, LIFT_RX_GPIO, LIFT_BAUD);
    } else {
        // Without frames lift_ctrl refuses every move, so failing here is safe.
        ESP_LOGE(TAG, "UART setup failed: %s", esp_err_to_name(err));
    }
}

void lift_io_send(lift_send_t cmd)
{
    if (cmd == LIFT_SEND_NONE || !s_uart_ok) {
        return;
    }
    const uint8_t op = kOpcode[cmd];
    const uint8_t frame[5] = {0x55, 0xAA, op, op, op};
    uart_write_bytes(LIFT_UART, frame, sizeof(frame));  // into the TX FIFO; returns at once
}

bool lift_io_poll(uint32_t now_ms, vevor_frame_t *out)
{
    (void)now_ms;
    if (!s_uart_ok) {
        return false;
    }
    // One byte at a time, so bytes after a complete frame stay queued for the next call.
    // The parser re-hunts for 55 AA after junk, so no gap timing is needed.
    uint8_t b;
    while (uart_read_bytes(LIFT_UART, &b, 1, 0) == 1) {
        if (vevor_parser_feed(&s_parser, b, out)) {
            return true;
        }
    }
    return false;
}

bool lift_io_simulated(void)
{
    return false;
}

lift_sim_t *lift_io_sim(void)
{
    return NULL;
}

#endif
