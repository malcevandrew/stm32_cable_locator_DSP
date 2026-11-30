cmake_minimum_required(VERSION 3.22)

#
# This file is generated only once,
# and is not re-generated if converter is called multiple times.
#
# User is free to modify the file as much as necessary
#

# Setup compiler settings
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)


# Define the build type
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Debug")
endif()

# Set the project name
set(CMAKE_PROJECT_NAME STM32F4_Cable_locator_DSP)

# Enable compile command to ease indexing with e.g. clangd
set(CMAKE_EXPORT_COMPILE_COMMANDS TRUE)

# Core project settings
project(${CMAKE_PROJECT_NAME})
message("Build type: " ${CMAKE_BUILD_TYPE})

# Enable CMake support for ASM and C languages
enable_language(C ASM)

# Create an executable object type
add_executable(${CMAKE_PROJECT_NAME}
    Core/Inc/dsp_app.h
    Core/Src/dsp_app.c)

# Add STM32CubeMX generated sources
add_subdirectory(cmake/stm32cubemx)

# Link directories setup
target_link_directories(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined library search paths
)

# Add sources to executable
target_sources(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user sources here
)

# Add include paths
target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined include paths
     Drivers/CMSIS/DSP/Include
     Drivers/CMSIS/DSP/PrivateInclude
)

# Add project symbols (macros)
target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE
    # Аппаратный FPU и макросы для CMSIS-DSP
    ARM_MATH_CM4
    __FPU_PRESENT=1U
)

# Remove wrong libob.a library dependency when using cpp files
list(REMOVE_ITEM CMAKE_C_IMPLICIT_LINK_LIBRARIES ob)

# Add linked libraries
target_link_libraries(${CMAKE_PROJECT_NAME}
    stm32cubemx

    # Add user defined libraries
)


target_compile_options(${CMAKE_PROJECT_NAME} PRIVATE
    -mcpu=cortex-m4
    -mfpu=fpv4-sp-d16
    -mfloat-abi=hard
)

target_link_options(${CMAKE_PROJECT_NAME} PRIVATE
    -mcpu=cortex-m4
    -mfpu=fpv4-sp-d16
    -mfloat-abi=hard
)

# Подключаем только нужные модули CMSIS-DSP
set(DSP_SOURCES
    "Drivers/CMSIS/DSP/Source/BasicMathFunctions/arm_mult_f32.c"
    "Drivers/CMSIS/DSP/Source/ComplexMathFunctions/arm_cmplx_mag_f32.c"
    "Drivers/CMSIS/DSP/Source/StatisticsFunctions/arm_max_f32.c"
    "Drivers/CMSIS/DSP/Source/FilteringFunctions/arm_biquad_cascade_df1_init_f32.c"
    "Drivers/CMSIS/DSP/Source/FilteringFunctions/arm_biquad_cascade_df1_f32.c"
    "Drivers/CMSIS/DSP/Source/TransformFunctions/arm_rfft_fast_init_f32.c"
    "Drivers/CMSIS/DSP/Source/TransformFunctions/arm_rfft_fast_f32.c"
    "Drivers/CMSIS/DSP/Source/TransformFunctions/arm_cfft_f32.c"
    "Drivers/CMSIS/DSP/Source/TransformFunctions/arm_cfft_init_f32.c"
    "Drivers/CMSIS/DSP/Source/TransformFunctions/arm_cfft_radix8_f32.c"
    "Drivers/CMSIS/DSP/Source/TransformFunctions/arm_bitreversal2.c"
    "Drivers/CMSIS/DSP/Source/FastMathFunctions/arm_cos_f32.c"
    "Drivers/CMSIS/DSP/Source/CommonTables/arm_const_structs.c"
    "Drivers/CMSIS/DSP/Source/CommonTables/arm_common_tables.c"
)

target_sources(${CMAKE_PROJECT_NAME} PRIVATE ${DSP_SOURCES})