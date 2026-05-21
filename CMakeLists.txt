cmake_minimum_required(VERSION 3.10)
project(els C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

find_package(CURL REQUIRED)
find_package(Threads REQUIRED)

set(ELS_SOURCES
    src/json.c
    src/queue.c
    src/transport.c
    src/worker.c
    src/els.c
)

add_library(els STATIC ${ELS_SOURCES})
target_include_directories(els PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_link_libraries(els PUBLIC CURL::libcurl Threads::Threads)
target_compile_options(els PRIVATE -Wall -Wextra)

option(ELS_BUILD_EXAMPLES "Build ELS examples" ON)
if(ELS_BUILD_EXAMPLES)
    foreach(ex basic message_levels high_throughput graceful_shutdown
               sync_critical health_and_stats user_context custom_config)
        add_executable(els_example_${ex} examples/${ex}.c)
        target_link_libraries(els_example_${ex} PRIVATE els)
    endforeach()
endif()

install(TARGETS els ARCHIVE DESTINATION lib)
install(FILES include/els.h DESTINATION include)
