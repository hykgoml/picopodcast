cmake_minimum_required(VERSION 3.20)

set(PICO_BOARD pico2_w CACHE STRING "Board type")
include(pico_sdk_import.cmake)

project(podcast_player C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

# A spoken test clip, converted the same way the Mac app converts episodes.
set(CLIP ${CMAKE_BINARY_DIR}/clip.mp3)
add_custom_command(OUTPUT ${CLIP}
    COMMAND ${CMAKE_CURRENT_LIST_DIR}/tools/make_clip.sh ${CLIP}
    DEPENDS tools/make_clip.sh)
file(WRITE ${CMAKE_BINARY_DIR}/clip.S
    ".section .rodata\n.global clip_start\n.global clip_end\n.balign 4\n"
    "clip_start:\n.incbin \"${CLIP}\"\nclip_end:\n")
set_source_files_properties(${CMAKE_BINARY_DIR}/clip.S PROPERTIES OBJECT_DEPENDS ${CLIP})

add_executable(player
    src/main.c src/built.c src/app.c src/headphones.c src/player.c src/decoder.c src/known.c
    src/ui.c src/gfx.c src/font_data.c src/logo.c src/logo_data.c src/display.c src/light.c src/spectrum.c src/platform.c
    src/card.c src/json.c src/disk.c src/usb_card.c src/usb_drive.c src/sd.c src/sd_port.c third_party/fatfs/ff.c third_party/fatfs/ffunicode.c ${CMAKE_BINARY_DIR}/clip.S)
file(GLOB BUILT_FROM CONFIGURE_DEPENDS src/*.c src/*.h third_party/*.h third_party/fatfs/*)
list(REMOVE_ITEM BUILT_FROM ${CMAKE_CURRENT_LIST_DIR}/src/built.c)
set_source_files_properties(src/built.c PROPERTIES OBJECT_DEPENDS "${BUILT_FROM}")
target_include_directories(player PRIVATE src)
target_include_directories(player SYSTEM PRIVATE third_party third_party/fatfs)
target_compile_options(player PRIVATE -Wall -Wextra)
target_compile_definitions(player PRIVATE
    CYW43_LWIP=0 # Bluetooth only, no Wi-Fi networking
    PICO_STDIO_USB_USE_DEFAULT_DESCRIPTORS=0 # they are in usb_drive.c
    PICO_STDIO_USB_STDOUT_TIMEOUT_US=10000) # never hold up the audio for a slow terminal
target_link_libraries(player PRIVATE
    pico_stdlib pico_multicore pico_flash hardware_spi hardware_dma hardware_pwm
    pico_cyw43_arch_poll pico_btstack_cyw43 pico_btstack_classic pico_btstack_sbc_encoder)
pico_enable_stdio_usb(player 1)
pico_enable_stdio_uart(player 0)
pico_add_extra_outputs(player)
