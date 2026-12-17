cmake_minimum_required(VERSION 3.20)
project(mt7921u_wificx_host C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_library(mt7921u_hw STATIC
    src/hw/usb_proto.c
    src/hw/fw_format.c
    src/hw/mcu.c
    src/hw/mac_desc.c
    src/hw/wdi_tlv.c
    src/hw/radio_caps.c
    src/hw/scan.c
    src/hw/mlme.c
    src/hw/datapath.c
)

target_include_directories(mt7921u_hw PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

if (MSVC)
    target_compile_options(mt7921u_hw PRIVATE /W4 /WX)
else()
    target_compile_options(mt7921u_hw PRIVATE
        -Wall -Wextra -Werror -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion
    )
endif()

enable_testing()

add_executable(test_hw_core tests/test_hw_core.c)
target_link_libraries(test_hw_core PRIVATE mt7921u_hw)
if (MSVC)
    target_compile_options(test_hw_core PRIVATE /W4 /WX)
else()
    target_compile_options(test_hw_core PRIVATE
        -Wall -Wextra -Werror -Wpedantic -Wshadow
    )
endif()

add_test(NAME hw_core_unit_tests COMMAND test_hw_core)

add_executable(test_phase2 tests/test_phase2.c)
target_link_libraries(test_phase2 PRIVATE mt7921u_hw)
if (MSVC)
    target_compile_options(test_phase2 PRIVATE /W4 /WX)
else()
    target_compile_options(test_phase2 PRIVATE
        -Wall -Wextra -Werror -Wpedantic -Wshadow
    )
endif()

add_test(NAME phase2_unit_tests COMMAND test_phase2)

add_executable(test_phase3 tests/test_phase3.c)
target_link_libraries(test_phase3 PRIVATE mt7921u_hw)
if (MSVC)
    target_compile_options(test_phase3 PRIVATE /W4 /WX)
else()
    target_compile_options(test_phase3 PRIVATE
        -Wall -Wextra -Werror -Wpedantic -Wshadow
    )
endif()

add_test(NAME phase3_unit_tests COMMAND test_phase3)

add_executable(test_phase4 tests/test_phase4.c)
target_link_libraries(test_phase4 PRIVATE mt7921u_hw)
if (MSVC)
    target_compile_options(test_phase4 PRIVATE /W4 /WX)
else()
    target_compile_options(test_phase4 PRIVATE
        -Wall -Wextra -Werror -Wpedantic -Wshadow
    )
endif()

add_test(NAME phase4_unit_tests COMMAND test_phase4)

add_executable(test_phase5 tests/test_phase5.c)
target_link_libraries(test_phase5 PRIVATE mt7921u_hw)
if (MSVC)
    target_compile_options(test_phase5 PRIVATE /W4 /WX)
else()
    target_compile_options(test_phase5 PRIVATE
        -Wall -Wextra -Werror -Wpedantic -Wshadow
    )
endif()

add_test(NAME phase5_unit_tests COMMAND test_phase5)
