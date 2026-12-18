cmake_minimum_required(VERSION 3.20)
project(tiny_agent LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Флаги выбора модулей при компиляции
option(ENABLE_METRICS "Включить модуль сбора метрик" ON)
option(ENABLE_LOGS    "Включить модуль сбора логов" ON)
option(ENABLE_TRACES  "Включить модуль сбора трейсов" OFF)
option(BUILD_TESTS    "Собирать тесты" ON)

if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    add_compile_options(-fsanitize=address,undefined -g -O1 -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

find_package(nlohmann_json 3.2.0 REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(Threads REQUIRED)
find_library(SNAPPY_LIBRARY NAMES snappy REQUIRED)

include(FetchContent)

# cpp-httplib (header-only)
FetchContent_Declare(
    httplib
    GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
    GIT_TAG v0.15.3
)
FetchContent_MakeAvailable(httplib)

add_library(tiny_agent_core STATIC
    src/river_parser.cpp
    src/prometheus_protocol.cpp
    src/linux_metrics.cpp
    src/metrics_module.cpp
    src/config_engine.cpp
)

target_include_directories(tiny_agent_core PUBLIC include modules)
target_compile_definitions(tiny_agent_core PUBLIC CPPHTTPLIB_OPENSSL_SUPPORT)
target_compile_options(tiny_agent_core PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(tiny_agent_core PUBLIC
    nlohmann_json::nlohmann_json
    httplib::httplib
    OpenSSL::SSL
    OpenSSL::Crypto
    ${SNAPPY_LIBRARY}
    Threads::Threads
)

if(ENABLE_METRICS)
    target_compile_definitions(tiny_agent_core PUBLIC MODULE_METRICS_ENABLED)
endif()

if(ENABLE_LOGS)
    target_compile_definitions(tiny_agent_core PUBLIC MODULE_LOGS_ENABLED)
endif()

if(ENABLE_TRACES)
    target_compile_definitions(tiny_agent_core PUBLIC MODULE_TRACES_ENABLED)
endif()

add_executable(tiny_agent src/main.cpp)
target_link_libraries(tiny_agent PRIVATE tiny_agent_core)

if(BUILD_TESTS)
    enable_testing()
    add_executable(tiny_agent_tests tests/test_main.cpp)
    target_link_libraries(tiny_agent_tests PRIVATE tiny_agent_core)
    add_test(NAME tiny_agent_tests COMMAND tiny_agent_tests)
endif()
