# Generated Cmake Pico project file

cmake_minimum_required(VERSION 3.24)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Initialise pico_sdk from installed location
# (note this can come from environment, CMake cache etc)

# == DO NOT EDIT THE FOLLOWING LINES for the Raspberry Pi Pico VS Code Extension to work ==
if(WIN32)
    set(USERHOME $ENV{USERPROFILE})
else()
    set(USERHOME $ENV{HOME})
endif()
set(sdkVersion 2.2.0)
set(toolchainVersion 14_2_Rel1)
set(picotoolVersion 2.2.0-a4)
set(picoVscode ${USERHOME}/.pico-sdk/cmake/pico-vscode.cmake)
if (EXISTS ${picoVscode})
    include(${picoVscode})
endif()
# ====================================================================================
set(PICO_BOARD pico2_w CACHE STRING "Board type")

# Pull in Raspberry Pi Pico SDK (must be before project)
include(pico_sdk_import.cmake)

set(FREERTOS_KERNEL_PATH ${CMAKE_CURRENT_LIST_DIR}/external/FreeRTOS-Kernel)
set(FREERTOS_CONFIG_FILE_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}/src)
project(memolink C CXX ASM)
if(PICO_PLATFORM STREQUAL "rp2040")
    set(MEMOLINK_FREERTOS_PORT RP2040)
elseif(PICO_PLATFORM STREQUAL "rp2350-arm-s")
    set(MEMOLINK_FREERTOS_PORT RP2350_ARM_NTZ)
else()
    message(FATAL_ERROR "MemoLink supports RP2040 and RP2350 Arm builds")
endif()
include(${FREERTOS_KERNEL_PATH}/portable/ThirdParty/GCC/${MEMOLINK_FREERTOS_PORT}/FreeRTOS_Kernel_import.cmake)

# Initialise the Raspberry Pi Pico SDK
set(PICO_MBEDTLS_CONFIG_FILE "memolink_mbedtls_config.h")
pico_sdk_init()

# Add executable. Default name is the project name, version 0.1

add_compile_definitions(PICO_PLATFORM=${PICO_PLATFORM} HAVE_CONFIG_H NO_SYS=0)
execute_process(COMMAND git describe --tags --always
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        OUTPUT_VARIABLE GIT_REPO_VERSION
        OUTPUT_STRIP_TRAILING_WHITESPACE)
add_compile_definitions(GIT_REPO_VERSION="${GIT_REPO_VERSION}")
add_subdirectory(external/libsmb2)
# The 68000 driver (scsiremote.inc) is built with the m68k toolchain.
# CROSS may be an absolute prefix, e.g. /opt/m68k/bin/m68k-xelf-
set(MEMOLINK_M68K_CROSS "m68k-xelf-" CACHE STRING "m68k toolchain prefix for the X68000 driver")
set(DRIVER_DIR ${CMAKE_CURRENT_LIST_DIR}/driver)
set(DRIVER_ENV)
if(MEMOLINK_M68K_CROSS MATCHES "/")
    get_filename_component(m68k_bindir "${MEMOLINK_M68K_CROSS}" DIRECTORY)
    set(DRIVER_ENV ${CMAKE_COMMAND} -E env "PATH=${m68k_bindir}:$ENV{PATH}")
endif()
file(GLOB TRANSPORT_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_LIST_DIR}/transport/*.c ${CMAKE_CURRENT_LIST_DIR}/transport/*.h)
set(DRIVER_SOURCES
    ${TRANSPORT_SOURCES}
    ${CMAKE_CURRENT_LIST_DIR}/include/vd_resident.h
    ${CMAKE_CURRENT_LIST_DIR}/include/vd_service.h
    ${DRIVER_DIR}/head.S
    ${DRIVER_DIR}/bootloader.S
    ${DRIVER_DIR}/scsiremote.c
    ${DRIVER_DIR}/fixupsys.py
    ${DRIVER_DIR}/bindump.py
    ${CMAKE_CURRENT_LIST_DIR}/include/config.h
    ${CMAKE_CURRENT_LIST_DIR}/include/vd_command.h
    ${CMAKE_CURRENT_LIST_DIR}/include/vd_scsi.h
    ${CMAKE_CURRENT_LIST_DIR}/include/vd_usb.h
    ${CMAKE_CURRENT_LIST_DIR}/external/x68kserremote/driver/remotedrv.c
    ${CMAKE_CURRENT_LIST_DIR}/external/x68kserremote/driver/remotedrv.h
    ${CMAKE_CURRENT_LIST_DIR}/external/x68kserremote/include/x68kremote.h)
add_custom_command(OUTPUT ${DRIVER_DIR}/scsiremote.inc ${DRIVER_DIR}/bootloader.inc
    COMMAND ${DRIVER_ENV} make -B -C ${DRIVER_DIR} scsiremote.inc bootloader.inc CROSS=${MEMOLINK_M68K_CROSS}
    DEPENDS ${DRIVER_SOURCES} ${DRIVER_DIR}/Makefile
    COMMENT "Building X68000 driver (scsiremote.inc, bootloader.inc)"
    VERBATIM)
add_custom_target(x68k_driver DEPENDS ${DRIVER_DIR}/scsiremote.inc ${DRIVER_DIR}/bootloader.inc)
# Package the Human68k tools with the firmware so setup works offline.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
file(GLOB_RECURSE MEMOLINK_TOOL_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_LIST_DIR}/tools/*.c ${CMAKE_CURRENT_LIST_DIR}/tools/*.h
    ${CMAKE_CURRENT_LIST_DIR}/tools/*.S ${CMAKE_CURRENT_LIST_DIR}/tools/Makefile
    ${CMAKE_CURRENT_LIST_DIR}/tools/zinetd/Makefile
    ${CMAKE_CURRENT_LIST_DIR}/include/*.h)
set(MEMOLINK_EMBED_TOOLS ${CMAKE_CURRENT_LIST_DIR}/tools/zremote.x)
if(EXISTS ${CMAKE_CURRENT_LIST_DIR}/tools/zinetd/Makefile)
    list(APPEND MEMOLINK_EMBED_TOOLS ${CMAKE_CURRENT_LIST_DIR}/tools/zinetd/zinetd.x)
endif()
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/tools_files.inc ${CMAKE_CURRENT_LIST_DIR}/tools/settingui.inc
    COMMAND ${DRIVER_ENV} make -C ${CMAKE_CURRENT_LIST_DIR}/tools CROSS=${MEMOLINK_M68K_CROSS}
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/tools/embed_tools.py
            ${CMAKE_CURRENT_BINARY_DIR}/tools_files.inc
            ${MEMOLINK_EMBED_TOOLS}
    DEPENDS ${MEMOLINK_TOOL_SOURCES} ${CMAKE_CURRENT_LIST_DIR}/tools/embed_tools.py
            ${TRANSPORT_SOURCES}
    COMMENT "Building and embedding Human68k tools"
    VERBATIM)
add_custom_target(x68k_tools DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/tools_files.inc)
add_executable(memolink src/main.c src/debug_log.c src/usb_msc.c src/usb_descriptors.c
    src/zusb_comm.c src/zusb_frame.c src/mimic_bridge.c src/config_file.c src/config_store.c src/flash_reset.c
    src/remote_service.c src/tools_drive.c src/volume.c src/storage.c src/remote_disk.c src/service.c src/net_service.c src/net_worker.c src/network.c src/smb2connect.c
    ${CMAKE_CURRENT_LIST_DIR}/external/x68kserremote/service/remoteserv.c
    ${CMAKE_CURRENT_LIST_DIR}/external/iconv/iconv_mini.c)
if(PICO_PLATFORM STREQUAL "rp2040")
    target_compile_definitions(memolink PRIVATE MEMOLINK_NO_SD MEMOLINK_NO_TLS)
else()
    # FatFs sources come from the Pico SDK's TinyUSB; only ffconf.h is local.
    # They are copied next to ffconf.h so that "ffconf.h" resolves to the local one.
    if(NOT PICO_TINYUSB_PATH)
        set(PICO_TINYUSB_PATH ${PICO_SDK_PATH}/lib/tinyusb)
    endif()
    set(FATFS_SRC_DIR ${PICO_TINYUSB_PATH}/lib/fatfs/source)
    set(FATFS_DIR ${CMAKE_BINARY_DIR}/fatfs)
    foreach(f ff.c ff.h ffunicode.c diskio.h)
        configure_file(${FATFS_SRC_DIR}/${f} ${FATFS_DIR}/${f} COPYONLY)
    endforeach()
    configure_file(${CMAKE_CURRENT_LIST_DIR}/src/ffconf.h ${FATFS_DIR}/ffconf.h COPYONLY)
    target_sources(memolink PRIVATE src/sd_spi.c ${FATFS_DIR}/ff.c ${FATFS_DIR}/ffunicode.c)
    target_include_directories(memolink PRIVATE ${FATFS_DIR})
    target_sources(memolink PRIVATE src/net_tls.c)
    target_link_libraries(memolink hardware_spi pico_mbedtls)
endif()

add_custom_target(memolink_version
    COMMAND ${CMAKE_COMMAND}
        -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
        -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/memolink_version.h
        -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/version.cmake
    BYPRODUCTS ${CMAKE_CURRENT_BINARY_DIR}/memolink_version.h
    VERBATIM)
add_dependencies(memolink x68k_driver x68k_tools memolink_version)
target_compile_definitions(memolink PRIVATE MEMOLINK_FIRMWARE_BUILD MEMOLINK_BOARD=\"${PICO_BOARD}\")
option(MEMOLINK_BLE_TRACE "Log BLE MIDI diagnostics to UART" OFF)
target_compile_definitions(memolink PRIVATE MEMOLINK_BLE_TRACE=$<BOOL:${MEMOLINK_BLE_TRACE}>)
option(MEMOLINK_NET_TRACE "Log network packet diagnostics to UART" OFF)
target_compile_definitions(memolink PRIVATE MEMOLINK_NET_TRACE=$<BOOL:${MEMOLINK_NET_TRACE}>)
option(MEMOLINK_USB_TRACE "Log USB request diagnostics to UART" OFF)
target_compile_definitions(memolink PRIVATE MEMOLINK_USB_TRACE=$<BOOL:${MEMOLINK_USB_TRACE}>)
target_compile_definitions(memolink PRIVATE PICO_HEAP_SIZE=0x17800)
pico_btstack_make_gatt_header(memolink PRIVATE ${CMAKE_CURRENT_LIST_DIR}/src/mimicx_ble_midi.gatt)
target_compile_definitions(memolink PRIVATE ENABLE_BLE=1)
target_sources(memolink PRIVATE
    ${PICO_BTSTACK_PATH}/src/ble/att_db.c
    ${PICO_BTSTACK_PATH}/src/ble/att_db_util.c
    ${PICO_BTSTACK_PATH}/src/ble/att_dispatch.c
    ${PICO_BTSTACK_PATH}/src/ble/att_server.c
    ${PICO_BTSTACK_PATH}/src/ble/le_device_db_memory.c
    ${PICO_BTSTACK_PATH}/src/ble/le_device_db_tlv.c
    ${PICO_BTSTACK_PATH}/src/ble/sm.c)

pico_set_program_name(memolink "memolink")
pico_set_program_version(memolink "0.2")

# Modify the below lines to enable/disable output over UART/USB
pico_enable_stdio_uart(memolink 1)
pico_enable_stdio_usb(memolink 0)

# Add the standard library to the build
target_link_libraries(memolink pico_stdlib hardware_flash pico_flash tinyusb_device pico_unique_id
    pico_cyw43_arch_lwip_sys_freertos pico_btstack_cyw43
    FreeRTOS-Kernel FreeRTOS-Kernel-Heap3 libsmb2)

# Add the standard include files to the build
target_include_directories(memolink PRIVATE
        ${CMAKE_CURRENT_BINARY_DIR}
        ${CMAKE_CURRENT_LIST_DIR}/src
        ${CMAKE_CURRENT_LIST_DIR}/include ${CMAKE_CURRENT_LIST_DIR}/driver ${CMAKE_CURRENT_LIST_DIR}/tools ${CMAKE_CURRENT_LIST_DIR}/external/iconv
        ${CMAKE_CURRENT_LIST_DIR}/external/x68kserremote/include ${CMAKE_CURRENT_LIST_DIR}/external/x68kserremote/service
        ${CMAKE_CURRENT_LIST_DIR}/external/libsmb2/include
        ${CMAKE_CURRENT_LIST_DIR}/external/libsmb2/include/smb2
        ${CMAKE_CURRENT_LIST_DIR}/external/libsmb2/include/picow
)

# Add any user requested libraries
pico_add_extra_outputs(memolink)

# Reserve two sectors for BLE bonds before the last two settings sectors.
if(PICO_BOARD STREQUAL "pico_w")
    set(MEMOLINK_FLASH_SIZE 2097152)
else()
    set(MEMOLINK_FLASH_SIZE 4194304)
endif()
math(EXPR MEMOLINK_FIRMWARE_LIMIT "${MEMOLINK_FLASH_SIZE} - 4 * 4096")
target_compile_definitions(memolink PRIVATE
    PICO_FLASH_BANK_STORAGE_OFFSET=${MEMOLINK_FIRMWARE_LIMIT})
add_custom_command(TARGET memolink POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DBIN=$<TARGET_FILE_DIR:memolink>/memolink.bin
            -DLIMIT=${MEMOLINK_FIRMWARE_LIMIT}
            -P ${CMAKE_CURRENT_LIST_DIR}/cmake/check_flash_size.cmake
    VERBATIM)

