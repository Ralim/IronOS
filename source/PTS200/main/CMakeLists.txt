get_filename_component(SOURCE "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(CORE "${SOURCE}/Core")
set(BSP "${CORE}/BSP/PTS200")
get_filename_component(TRANSLATIONS "${SOURCE}/../Translations" ABSOLUTE)
file(GLOB TRANSLATION_FILES "${TRANSLATIONS}/translation_*.json")
set(DEFAULT_LANGUAGES DE EN)
foreach(translation IN LISTS TRANSLATION_FILES)
    get_filename_component(code "${translation}" NAME_WE)
    string(REGEX REPLACE "^translation_" "" code "${code}")
    if(NOT code IN_LIST DEFAULT_LANGUAGES)
        list(APPEND DEFAULT_LANGUAGES "${code}")
    endif()
endforeach()
set(IRONOS_LANGUAGES "${DEFAULT_LANGUAGES}" CACHE STRING "Semicolon-separated IronOS translation codes")
set(TRANSLATION_DEPENDS)
foreach(code IN LISTS IRONOS_LANGUAGES)
    list(APPEND TRANSLATION_DEPENDS "${TRANSLATIONS}/translation_${code}.json")
endforeach()
list(LENGTH IRONOS_LANGUAGES LANGUAGE_COUNT)
if(LANGUAGE_COUNT GREATER 1)
    set(LANG_SUPPORT lang_multi.cpp)
else()
    set(LANG_SUPPORT lang_single.cpp)
endif()
set(GEN "${CMAKE_CURRENT_BINARY_DIR}/generated")
# ESP-IDF first reads this file in script mode to discover requirements.
if(NOT CMAKE_SCRIPT_MODE_FILE)
    set(SOURCE_GLOB_WATCH CONFIGURE_DEPENDS)
endif()
file(GLOB_RECURSE THREADS ${SOURCE_GLOB_WATCH} "${CORE}/Threads/*.cpp")
list(FILTER THREADS EXCLUDE REGEX "/mono_96x16/")
list(FILTER THREADS EXCLUDE REGEX "/POWThread[.]cpp$")
file(GLOB BOARD_SOURCES ${SOURCE_GLOB_WATCH} "${BSP}/*.cpp")
idf_component_register(
    SRCS ${BOARD_SOURCES} ${THREADS} "${GEN}/settings.cpp" "${GEN}/translation.cpp"
         "${CORE}/BSP/BSP_Common.c"
         "${CORE}/Drivers/BootLogo.cpp" "${CORE}/Drivers/Buttons.cpp" "${CORE}/Drivers/LIS2DH12.cpp"
         "${CORE}/Drivers/OLED.cpp" "${CORE}/Drivers/TipThermoModel.cpp" "${CORE}/Drivers/Utils.cpp"
         "${CORE}/LangSupport/${LANG_SUPPORT}" "${CORE}/brieflz/depack.c"
         "${CORE}/Src/ScrollMessage.cpp" "${CORE}/Src/Settings.cpp" "${CORE}/Src/Translation.cpp"
         "${CORE}/Src/power.cpp" "${CORE}/Src/settingsGUI.cpp"
    INCLUDE_DIRS "${BSP}" "${BSP}/rtos" "${CORE}/BSP" "${CORE}/Drivers" "${CORE}/Inc"
                 "${CORE}/Threads" "${CORE}/Threads/UI/drawing" "${CORE}/Threads/UI/logic" "${CORE}/Threads/UI/logic/utils" "${CORE}/brieflz"
    REQUIRES esp_adc esp_driver_gpio esp_driver_i2c esp_driver_ledc esp_driver_rmt esp_hw_support esp_timer esp_vfs_console nvs_flash
    PRIV_REQUIRES json usb espressif__tinyusb espressif__esp_tinyuf2)

if(CMAKE_BUILD_EARLY_EXPANSION)
    return()
endif()
# Translation conditions are evaluated from the board configuration, as in source/Makefile.
file(GENERATE OUTPUT "${GEN}/macros.c" CONTENT "#include <configuration.h>\n")
file(GLOB SETTINGS_LIB "${SOURCE}/Settings/lib/*.py")
add_custom_command(OUTPUT "${GEN}/settings.cpp"
    COMMAND "${PYTHON}" "${SOURCE}/Settings/generate_settings.py" PTS200 "${SOURCE}/Settings/settings.yaml" "${GEN}/settings.cpp"
    DEPENDS "${SOURCE}/Settings/generate_settings.py" "${SOURCE}/Settings/settings.yaml"
            "${SOURCE}/Settings/settings_gen.cpp.template" "${SOURCE}/Settings/config_parser.py" ${SETTINGS_LIB}
    VERBATIM)
add_custom_command(OUTPUT "${GEN}/translation.cpp"
    COMMAND "${CMAKE_C_COMPILER}" -I "${BSP}" -D MODEL_PTS200 -dM -E "${GEN}/macros.c" -o "${GEN}/macros.txt"
    COMMAND "${PYTHON}" "${TRANSLATIONS}/make_translation.py" --macros "${GEN}/macros.txt"
            -o "${GEN}/translation.cpp" ${IRONOS_LANGUAGES}
    WORKING_DIRECTORY "${SOURCE}"
    DEPENDS "${GEN}/macros.c" "${BSP}/configuration.h" "${SOURCE}/version.h"
            "${TRANSLATIONS}/make_translation.py" "${TRANSLATIONS}/font_tables.py"
            "${TRANSLATIONS}/translations_definitions.json" ${TRANSLATION_DEPENDS}
            "${TRANSLATIONS}/wqy-bitmapsong/wenquanyi_9pt.bdf"
    VERBATIM)

target_compile_options(${COMPONENT_LIB} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++17> -fsigned-char)
target_compile_definitions(${COMPONENT_LIB} PRIVATE MODEL_PTS200)

# Use one TinyUSB stack for the normal CDC interface and the TinyUF2 update drive.
idf_component_get_property(TINYUSB_LIB espressif__tinyusb COMPONENT_LIB)
target_compile_definitions(${TINYUSB_LIB} PRIVATE CFG_TUSB_CONFIG_FILE="${BSP}/UsbTinyConfig.h")
target_compile_definitions(${COMPONENT_LIB} PRIVATE CFG_TUSB_CONFIG_FILE="${BSP}/UsbTinyConfig.h")
target_link_options(${COMPONENT_LIB} INTERFACE
    "-Wl,--wrap=tud_descriptor_device_cb"
    "-Wl,--wrap=tud_descriptor_configuration_cb"
    "-Wl,--wrap=tud_descriptor_string_cb")
