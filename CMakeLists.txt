# CMakeLists.txt
cmake_minimum_required(VERSION 3.22)
set(PICO_BOARD pico2_w)
include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)

project(pico_dolphinbar C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

add_executable(pico_dolphinbar
    main.c
    usb_descriptors.c
    bt_wiimote.c
    web_server.c
    # Copiez dhcpserver.c depuis pico-examples/pico_w/wifi/access_point/dhcpserver/
    dhcpserver/dhcpserver.c
)

target_include_directories(pico_dolphinbar PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}
    ${CMAKE_CURRENT_LIST_DIR}/dhcpserver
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

pico_enable_stdio_usb(pico_dolphinbar 0)
pico_enable_stdio_uart(pico_dolphinbar 1)
pico_add_extra_outputs(pico_dolphinbar)
