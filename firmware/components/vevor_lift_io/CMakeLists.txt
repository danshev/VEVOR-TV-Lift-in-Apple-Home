# The lift's I/O: one transport interface, either a simulated box or the UART
# to the real box on D8/D9, chosen in menuconfig ("VEVOR lift I/O"). Also holds the
# calibration, so every app that embeds the lift gets it from one place.
idf_component_register(SRCS "lift_io.c"
                       INCLUDE_DIRS "include"
                       REQUIRES vevor_lift esp_driver_uart)
