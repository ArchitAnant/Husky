cmake_minimum_required(VERSION 3.15)

if(NOT DEFINED ENV{PICO_SDK_PATH})
    set(ENV{PICO_SDK_PATH} "${CMAKE_CURRENT_LIST_DIR}/pico-sdk")
endif()

# Include Pico SDK
include(pico_sdk_import.cmake OPTIONAL)
set(PICOTOOL_FORCE_FETCH_FROM_GIT ON)

project(my_riscv_os LANGUAGES C ASM CXX)

if (COMMAND pico_sdk_init)
    pico_sdk_init()
endif()

# Output executables to the root directory
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# Recursively find all C and Assembly source files in the src/ directory
file(GLOB_RECURSE SRC_FILES "src/*.c")# "src/*.S")

add_executable(os_elf ${SRC_FILES})

# Include directories
target_include_directories(os_elf PRIVATE src)

# Link against pico_stdlib
if (COMMAND pico_sdk_init)
    target_link_libraries(os_elf pico_stdlib pico_stdio_usb hardware_irq)
    pico_enable_stdio_usb(os_elf 1)  # CHANGE THIS TO 1 to enable USB!
    pico_enable_stdio_uart(os_elf 1) # Keep UART enabled as well
    pico_add_extra_outputs(os_elf)
endif()

