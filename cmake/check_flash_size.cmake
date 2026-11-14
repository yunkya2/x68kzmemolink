# Fails if the firmware overlaps the settings area at the end of the flash.
# Usage: cmake -DBIN=<file> -DLIMIT=<bytes> -P check_flash_size.cmake
file(SIZE "${BIN}" size)
if(size GREATER LIMIT)
    message(FATAL_ERROR "Firmware (${size} bytes) overlaps the settings area (limit ${LIMIT} bytes)")
endif()
