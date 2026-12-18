cmake_minimum_required(VERSION 3.20)
project(tiny_agent LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Флаги выбора модулей при компиляции
option(ENABLE_METRICS "Включить модуль сбора метрик" ON)
option(ENABLE_LOGS    "Включить модуль сбора логов" ON)
option(ENABLE_TRACES  "Включить модуль сбора трейсов" OFF)

# Санитайзеры для отлова утечек памяти при вайбкодинге (в Debug режиме)
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    add_compile_options(-fsanitize=address,undefined -g -O1)
    add_link_options(-fsanitize=address,undefined)
endif()

include(FetchContent)

# Подтягиваем nlohmann/json
FetchContent_Declare(
    json
    URL https://github.com
)
FetchContent_MakeAvailable(json)

# Подтягиваем cpp-httplib (один заголовок, без лишних зависимостей)
FetchContent_Declare(
    httplib
    GIT_REPOSITORY https://github.com
    GIT_TAG v0.15.3
)
FetchContent_MakeAvailable(httplib)

add_executable(tiny_agent
    src/main.cpp
    src/config_manager.cpp
)

target_include_directories(tiny_agent PRIVATE include modules)
target_link_libraries(tiny_agent PRIVATE nlohmann_json::nlohmann_json httplib::httplib pthread)

# Передаем макросы в C++ код в зависимости от выбранных опций
if(ENABLE_METRICS)
    target_compile_definitions(tiny_agent PRIVATE MODULE_METRICS_ENABLED)
endif()

if(ENABLE_LOGS)
    target_compile_definitions(tiny_agent PRIVATE MODULE_LOGS_ENABLED)
endif()

if(ENABLE_TRACES)
    target_compile_definitions(tiny_agent PRIVATE MODULE_TRACES_ENABLED)
endif()
