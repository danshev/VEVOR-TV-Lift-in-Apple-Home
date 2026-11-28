// VEVOR TV lift as a Matter Window Covering, over Thread, on a Seeed XIAO ESP32C6.
//
// Apple Home shows it as a window covering: 100 % = TV fully raised, 0 % =
// fully lowered, with up / down / stop and a position slider.
//
// Status: the lift is SIMULATED (see lift_service.cpp, LIFT_SIMULATED). The real
// UART transport replaces the simulator once the replacement lift is measured.
//
// Pairing: the setup QR code / manual code is printed on the USB console at
// boot. This build uses Matter's development test credentials, so Apple Home
// warns about an "Uncertified Accessory"; choose "Add Anyway".
// Factory reset: hold the XIAO's BOOT button for 5 s, then release.

#include <driver/gpio.h>
#include <esp_err.h>
#include <esp_log.h>
#include <nvs_flash.h>

#include <esp_matter.h>
#include <esp_matter_console.h>

#include <app_reset.h>
#include <button_gpio.h>
#include <common_macros.h>
#include <iot_button.h>

#include <app/server/CommissioningWindowManager.h>
#include <app/server/Server.h>
#include <esp_openthread_types.h>
#include <platform/ESP32/OpenthreadLauncher.h>
#include <setup_payload/OnboardingCodesUtil.h>

#include "lift_service.h"

static const char *TAG = "app_main";

using namespace esp_matter;
using namespace esp_matter::attribute;
using namespace esp_matter::endpoint;
using namespace chip::app::Clusters;

// The XIAO ESP32C6 routes its antenna through an RF switch (Seeed wiki):
// GPIO3 low enables the switch, GPIO14 low selects the built-in ceramic antenna.
static void xiao_antenna_init()
{
    const gpio_config_t io = {
        .pin_bit_mask = (1ULL << GPIO_NUM_3) | (1ULL << GPIO_NUM_14),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);
    gpio_set_level(GPIO_NUM_3, 0);
    gpio_set_level(GPIO_NUM_14, 0);
}

// BOOT button (GPIO9, active low): hold 5 s and release for a Matter factory reset.
static void reset_button_init()
{
    const button_config_t btn_cfg = {0};
    const button_gpio_config_t gpio_cfg = {.gpio_num = GPIO_NUM_9, .active_level = 0};
    button_handle_t handle = nullptr;
    if (iot_button_new_gpio_device(&btn_cfg, &gpio_cfg, &handle) == ESP_OK) {
        app_reset_button_register(handle);
    } else {
        ESP_LOGE(TAG, "BOOT button init failed; factory reset only via console");
    }
}

static void app_event_cb(const ChipDeviceEvent *event, intptr_t arg)
{
    switch (event->Type) {
    case chip::DeviceLayer::DeviceEventType::kCommissioningComplete:
        ESP_LOGI(TAG, "Commissioning complete: the lift is in Apple Home");
        break;
    case chip::DeviceLayer::DeviceEventType::kFailSafeTimerExpired:
        ESP_LOGW(TAG, "Commissioning failed (fail-safe timer expired)");
        break;
    case chip::DeviceLayer::DeviceEventType::kCommissioningWindowOpened:
        ESP_LOGI(TAG, "Commissioning window open: ready to pair");
        break;
    case chip::DeviceLayer::DeviceEventType::kThreadConnectivityChange:
        ESP_LOGI(TAG, "Thread connectivity changed");
        break;
    case chip::DeviceLayer::DeviceEventType::kFabricRemoved:
        ESP_LOGI(TAG, "Fabric removed");
        if (chip::Server::GetInstance().GetFabricTable().FabricCount() == 0) {
            auto &cw = chip::Server::GetInstance().GetCommissioningWindowManager();
            if (!cw.IsCommissioningWindowOpen()) {
                CHIP_ERROR err = cw.OpenBasicCommissioningWindow(chip::System::Clock::Seconds16(300),
                                                                 chip::CommissioningWindowAdvertisement::kDnssdOnly);
                if (err != CHIP_NO_ERROR) {
                    ESP_LOGE(TAG, "Could not reopen the commissioning window: %" CHIP_ERROR_FORMAT, err.Format());
                }
            }
        }
        break;
    default:
        break;
    }
}

static esp_err_t app_identification_cb(identification::callback_type_t type, uint16_t endpoint_id, uint8_t effect_id,
                                       uint8_t effect_variant, void *priv_data)
{
    ESP_LOGI(TAG, "Identify requested (type %u, effect %u)", type, effect_id);
    return ESP_OK;
}

static esp_err_t app_attribute_update_cb(attribute::callback_type_t type, uint16_t endpoint_id, uint32_t cluster_id,
                                         uint32_t attribute_id, esp_matter_attr_val_t *val, void *priv_data)
{
    return ESP_OK;  // movement is driven by the WindowCovering delegate, not attribute writes
}

extern "C" void app_main()
{
    nvs_flash_init();
    xiao_antenna_init();
    reset_button_init();

    node::config_t node_config;
    node_t *node = node::create(&node_config, app_attribute_update_cb, app_identification_cb);
    ABORT_APP_ON_FAILURE(node != nullptr, ESP_LOGE(TAG, "Failed to create Matter node"));

    window_covering::config_t wc;
    wc.window_covering.type = 0x09;           // ProjectorScreen: the closest Matter type to a TV lift
    wc.window_covering.config_status = 0x09;  // Operational | LiftPositionAware
    wc.window_covering.feature_flags =
        cluster::window_covering::feature::lift::get_id() | cluster::window_covering::feature::position_aware_lift::get_id();
    wc.window_covering.delegate = lift_service_delegate();
    endpoint_t *ep = window_covering::create(node, &wc, ENDPOINT_FLAG_NONE, nullptr);
    ABORT_APP_ON_FAILURE(ep != nullptr, ESP_LOGE(TAG, "Failed to create window covering endpoint"));
    uint16_t ep_id = endpoint::get_id(ep);
    lift_service_delegate()->SetEndpoint(ep_id);
    ESP_LOGI(TAG, "Window covering on endpoint %u", ep_id);

    // Positions change many times a second while moving: keep them out of flash until things settle.
    for (uint32_t attr : {WindowCovering::Attributes::CurrentPositionLiftPercent100ths::Id,
                          WindowCovering::Attributes::TargetPositionLiftPercent100ths::Id,
                          WindowCovering::Attributes::CurrentPositionLiftPercentage::Id}) {
        attribute_t *a = attribute::get(ep_id, WindowCovering::Id, attr);
        if (a && (attribute::get_flags(a) & ATTRIBUTE_FLAG_NONVOLATILE)) {
            attribute::set_deferred_persistence(a);
        }
    }

    lift_service_init(ep_id);

    esp_openthread_platform_config_t ot = {
        .radio_config = {.radio_mode = RADIO_MODE_NATIVE},
        .host_config = {.host_connection_mode = HOST_CONNECTION_MODE_NONE},
        .port_config = {.storage_partition_name = "nvs", .netif_queue_size = 10, .task_queue_size = 10},
    };
    set_openthread_platform_config(&ot);

    esp_err_t err = esp_matter::start(app_event_cb);
    ABORT_APP_ON_FAILURE(err == ESP_OK, ESP_LOGE(TAG, "Failed to start Matter, err:%d", err));

    lift_service_start();

    // Print the pairing codes (QR payload + 11-digit manual code) on the console.
    PrintOnboardingCodes(chip::RendezvousInformationFlags(chip::RendezvousInformationFlag::kBLE));

#if CONFIG_ENABLE_CHIP_SHELL
    esp_matter::console::diagnostics_register_commands();
    esp_matter::console::factoryreset_register_commands();
    esp_matter::console::attribute_register_commands();
#if CONFIG_OPENTHREAD_CLI
    esp_matter::console::otcli_register_commands();  // "matter esp otcli ipaddr", "... netdata show", "... ping <addr>"
#endif
    esp_matter::console::init();
#endif
}
