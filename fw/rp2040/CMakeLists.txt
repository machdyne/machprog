# machprog firmware for the Werkzeug (RP2040): docs/boards/werkzeug.md
#
#   export PICO_SDK_PATH=/path/to/pico-sdk      # 2.1.0
#   cmake -B build && make -C build             # build/machprog-werkzeug.uf2
#
# A plain Pico SDK app: copy the .uf2 to the RPI-RP2 drive (BOOT held), or
# into the Toolbelt's apps/ folder.

cmake_minimum_required(VERSION 3.13)

include(pico_sdk_import.cmake)

project(machprog_werkzeug C CXX ASM)
set(CMAKE_C_STANDARD 11)

pico_sdk_init()

set(COMMON ${CMAKE_CURRENT_LIST_DIR}/../common)

add_executable(machprog-werkzeug
        main.c
        usb.c
        swio.c
        ${COMMON}/mpdev.c
        ${COMMON}/spicmds.c
        ${COMMON}/i2cm.c
        ${COMMON}/i2ccmds.c
        ${COMMON}/ch32dbg.c
        ${COMMON}/dbgcmds.c
        ${COMMON}/swio_link.c
        ${COMMON}/jtagcmds.c
        )

target_include_directories(machprog-werkzeug PRIVATE
        ${CMAKE_CURRENT_LIST_DIR}
        ${COMMON}
        ${CMAKE_CURRENT_LIST_DIR}/../../proto)

# mpdev.c: the USB side (core 0) and the commands (core 1) share a lock
target_compile_definitions(machprog-werkzeug PRIVATE MPDEV_PORT_LOCK=1)

# -DMP_SINGLE_CORE=ON: everything on core 0, for the emulator (rp2040js
# runs one core; test/emu). Not for the board.
option(MP_SINGLE_CORE "everything on core 0 (the emulator build)" OFF)
if (MP_SINGLE_CORE)
        target_compile_definitions(machprog-werkzeug PRIVATE MP_SINGLE_CORE=1)
        set_target_properties(machprog-werkzeug PROPERTIES OUTPUT_NAME machprog-werkzeug-emu)
endif()
target_compile_options(machprog-werkzeug PRIVATE -Wall -Wextra -Wno-unused-parameter)

target_link_libraries(machprog-werkzeug PRIVATE pico_stdlib pico_multicore
        pico_unique_id hardware_sync hardware_watchdog tinyusb_device tinyusb_board)

pico_set_program_name(machprog-werkzeug "machprog")
pico_set_program_description(machprog-werkzeug "Programmer for MMODs, Sechs, CH32V003 and JTAG, driven by machprog")
pico_set_program_version(machprog-werkzeug "1.0")
pico_set_program_url(machprog-werkzeug "https://github.com/machdyne/machprog (docs/boards/werkzeug.md)")

pico_enable_stdio_usb(machprog-werkzeug 0)
pico_enable_stdio_uart(machprog-werkzeug 0)

pico_add_extra_outputs(machprog-werkzeug)
