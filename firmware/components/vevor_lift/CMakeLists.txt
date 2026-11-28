# Shared, hardware-independent lift logic: frame parser, motion controller and
# simulator. Plain C with no ESP-IDF calls, so test/ builds it on a desktop too.
idf_component_register(SRCS "src/vevor_proto.c" "src/lift_ctrl.c" "src/lift_sim.c"
                       INCLUDE_DIRS "include")
