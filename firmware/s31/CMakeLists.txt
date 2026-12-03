cmake_minimum_required(VERSION 3.20)

set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../common")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)

project(larkbridge_s31_gateway)

# ESP-IDF v6.1-rc1's preview S31 Bluedroid sources trigger GCC 15's
# stringop-truncation diagnostic. Keep -Werror for this project and relax only
# that known upstream warning on the SDK Bluetooth component.
idf_component_get_property(bt_component bt COMPONENT_LIB)
target_compile_options(${bt_component} PRIVATE -Wno-error=stringop-truncation)

# Work around the S31 controller assert in olc_acl_sniff.c:279: allow only
# role switch in the default link policy, so the phone link never enters sniff.
if(CONFIG_LARKBRIDGE_S31_DISABLE_SNIFF)
    target_compile_definitions(${bt_component} PRIVATE
        "BTA_DM_LINK_POLICY_SETTINGS=(HCI_ENABLE_MASTER_SLAVE_SWITCH)")
    message(STATUS "LarkBridge: Bluedroid link policy without sniff/hold/park")
endif()
