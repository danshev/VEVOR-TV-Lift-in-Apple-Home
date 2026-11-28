// Bridges the Matter Window Covering cluster and the lift controller.
//
//   Apple Home -> Matter WindowCovering server -> LiftDelegate -> lift_ctrl
//   lift task (every 20 ms): box frames -> lift_ctrl -> commands back to the box
//   lift task -> ScheduleWork -> Matter attributes (current/target position)
//
// The controller runs in its own FreeRTOS task, so its safety checks (watchdog,
// stall, release retries) don't depend on the Matter stack being responsive.
//
// Position convention: Matter 0 = fully open = TV fully raised; 10000 = lowered.
// Apple Home shows that as 100 % = raised.
#pragma once

#include <app/clusters/window-covering-server/window-covering-server.h>
#include <lib/core/DataModelTypes.h>

// The delegate the WindowCovering cluster calls on Up/Down/GoTo/Stop.
chip::app::Clusters::WindowCovering::Delegate *lift_service_delegate();

// Set up the controller (and simulator). Call before esp_matter::start().
void lift_service_init(chip::EndpointId endpoint);

// Start the lift task. Call after esp_matter::start().
void lift_service_start();
