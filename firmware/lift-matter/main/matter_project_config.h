// Matter project configuration for the VEVOR TV lift accessory.
// Included by the CHIP build via CONFIG_CHIP_PROJECT_CONFIG (sdkconfig.defaults).
//
// These are what Apple Home shows under the accessory's details. The vendor and
// product IDs stay at Matter's test values (0xFFF1/0x8001), which the built-in
// development credentials require; Home will still say "Uncertified Accessory".
#pragma once

#define CHIP_DEVICE_CONFIG_DEVICE_VENDOR_NAME "Open-source DIY"     // Home: Manufacturer (max 32)
#define CHIP_DEVICE_CONFIG_DEVICE_PRODUCT_NAME "VEVOR TV Lift"       // Home: Model (max 32)
#define CHIP_DEVICE_CONFIG_DEFAULT_DEVICE_HARDWARE_VERSION_STRING "Seeed XIAO ESP32C6"
#define CHIP_DEVICE_CONFIG_DEVICE_SOFTWARE_VERSION_STRING "0.1.0"   // Home: Firmware
