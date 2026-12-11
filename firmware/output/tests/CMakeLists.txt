cmake_minimum_required(VERSION 3.20)
project(larkbridge_output_policy_tests LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_executable(output_policy_tests
    test_output_policy.c
    ../main/output_policy.c
)
target_include_directories(output_policy_tests PRIVATE
    ../main
    ../../common/include
)

if(MSVC)
    target_compile_options(output_policy_tests PRIVATE /W4 /WX)
else()
    target_compile_options(output_policy_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

enable_testing()
add_test(NAME output_policy_tests COMMAND output_policy_tests)

add_executable(output_sbc_tests test_output_sbc.c)
target_include_directories(output_sbc_tests PRIVATE ../main)
if(MSVC)
    target_compile_options(output_sbc_tests PRIVATE /W4 /WX)
else()
    target_compile_options(output_sbc_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME output_sbc_tests COMMAND output_sbc_tests)

add_executable(output_sink_policy_tests test_sink_policy.c ../main/output_sink_policy.c)
target_include_directories(output_sink_policy_tests PRIVATE ../main)
if(MSVC)
    target_compile_options(output_sink_policy_tests PRIVATE /W4 /WX)
else()
    target_compile_options(output_sink_policy_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME output_sink_policy_tests COMMAND output_sink_policy_tests)

add_executable(output_meta_cache_tests test_meta_cache.c ../main/output_meta_cache.c
               ../../common/src/bridge_meta.c ../../common/src/bridge_link.c)
target_include_directories(output_meta_cache_tests PRIVATE ../main ../../common/include)
if(MSVC)
    target_compile_options(output_meta_cache_tests PRIVATE /W4 /WX)
else()
    target_compile_options(output_meta_cache_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME output_meta_cache_tests COMMAND output_meta_cache_tests)

add_executable(output_fake_call_tests test_fake_call.c ../main/output_fake_call.c)
target_include_directories(output_fake_call_tests PRIVATE ../main)
if(MSVC)
    target_compile_options(output_fake_call_tests PRIVATE /W4 /WX)
else()
    target_compile_options(output_fake_call_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME output_fake_call_tests COMMAND output_fake_call_tests)
