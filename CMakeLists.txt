# tlv320dac3100-driver — TI TLV320DAC3100 audio DAC (headphones + class-D speaker) over I2C.
cmake_minimum_required(VERSION 3.13)
project(tlv320dac3100_driver C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# The library: pure C, no platform dependencies. Implement dac3100_bus_t for your MCU and
# send the chip I2S yourself; see README.md.
add_library(tlv320dac3100 STATIC src/tlv320dac3100.c)
target_include_directories(tlv320dac3100 PUBLIC include)

# Host unit test against a fake chip. Opt out with -DDAC3100_BUILD_TESTS=OFF.
option(DAC3100_BUILD_TESTS "Build the host unit test" ON)
if(DAC3100_BUILD_TESTS)
    enable_testing()
    add_executable(test_tlv320dac3100 test/test_tlv320dac3100.c)
    target_link_libraries(test_tlv320dac3100 PRIVATE tlv320dac3100)
    target_include_directories(test_tlv320dac3100 PRIVATE test)
    if(NOT MSVC)
        target_compile_options(test_tlv320dac3100 PRIVATE -Wall -Wextra -Wpedantic)
        target_compile_options(tlv320dac3100 PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME test_tlv320dac3100 COMMAND test_tlv320dac3100)
endif()
