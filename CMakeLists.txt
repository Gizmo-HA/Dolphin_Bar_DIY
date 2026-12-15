# CMakeLists.txt
cmake_minimum_required(VERSION 3.22)

# Default to Raspberry Pi Pico 2 W (RP2350 + CYW43439)
set(PICO_BOARD pico2_w CACHE STRING "Board type")

# Import the Raspberry Pi Pico SDK
include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)

project(pico_dolphinbar C CXX ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

pico_sdk_init()

# Locate Python 3 to pack and gzip web/index.html into a C header at build time
find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(GEN_WEB_DIR    ${CMAKE_CURRENT_BINARY_DIR}/generated)
set(GEN_WEB_HEADER ${GEN_WEB_DIR}/web_ui.h)

add_custom_command(
    OUTPUT  ${GEN_WEB_HEADER}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${GEN_WEB_DIR}
    COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_LIST_DIR}/tools/html_to_header.py
            ${CMAKE_CURRENT_LIST_DIR}/web/index.html
            ${GEN_WEB_HEADER}
    DEPENDS ${CMAKE_CURRENT_LIST_DIR}/web/index.html
            ${CMAKE_CURRENT_LIST_DIR}/tools/html_to_header.py
    COMMENT "Compressing web/index.html into gzipped C header (${GEN_WEB_HEADER})"
    VERBATIM
)

add_executable(pico_dolphinbar
    main.c
    usb_descriptors.c
    bt_wiimote.c
    web_server.c
    dhcpserver/dhcpserver.c
    ${GEN_WEB_HEADER}
)

target_include_directories(pico_dolphinbar PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}
    ${CMAKE_CURRENT_LIST_DIR}/dhcpserver
    ${GEN_WEB_DIR}
)

target_compile_definitions(pico_dolphinbar PRIVATE
    CYW43_ENABLE_BLUETOOTH=1
)

target_link_libraries(pico_dolphinbar PRIVATE
    pico_stdlib
    hardware_flash
    hardware_sync
    tinyusb_device
    tinyusb_board
    pico_cyw43_arch_lwip_threadsafe_background
    pico_btstack_classic
    pico_btstack_cyw43
)

# Free the native USB port exclusively for TinyUSB (DolphinBar HID emulation)
pico_enable_stdio_usb(pico_dolphinbar 0)
pico_enable_stdio_uart(pico_dolphinbar 1)

pico_add_extra_outputs(pico_dolphinbar)
