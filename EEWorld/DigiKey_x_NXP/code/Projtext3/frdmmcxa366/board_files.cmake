
# Copyright 2026 NXP
#
# SPDX-License-Identifier: BSD-3-Clause

mcux_add_configuration(
    CC "-DSDK_DEBUGCONSOLE=1"
    CX "-DSDK_DEBUGCONSOLE=1"
)


mcux_add_source(
    SOURCES frdmmcxa366/board.c
            frdmmcxa366/board.h
)

mcux_add_include(
    INCLUDES frdmmcxa366
)

mcux_add_source(
    SOURCES frdmmcxa366/clock_config.c
            frdmmcxa366/clock_config.h
)

mcux_add_include(
    INCLUDES frdmmcxa366
)

mcux_add_source(
    SOURCES pin_mux/pin_mux.c
            pin_mux/pin_mux.h
)

mcux_add_include(
    INCLUDES pin_mux
)

mcux_add_source(
    SOURCES led_blinky/app.h
            led_blinky/hardware_init.c
)

mcux_add_include(
    INCLUDES led_blinky
)
