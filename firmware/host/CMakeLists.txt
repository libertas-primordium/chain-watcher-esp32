cmake_minimum_required(VERSION 3.20)
project(chain_watcher_firmware_host VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(CHAIN_WATCHER_WARNINGS_AS_ERRORS "Treat project warnings as errors" ON)

set(CHAIN_WATCHER_CORE_SOURCES
    ../src/config/config.cpp
    ../src/config/device_config.cpp
    ../src/config/tls_clock.cpp
    ../src/config/url.cpp
    ../src/model/state_engine.cpp
    ../src/model/types.cpp
    ../src/net/array_object_framer.cpp
    ../src/net/bounded_http_endpoint.cpp
    ../src/net/bounded_http_response.cpp
    ../src/net/bounded_json.cpp
    ../src/net/chunked_body_decoder.cpp
    ../src/net/device_payload_validation.cpp
    ../src/net/device_retry.cpp
    ../src/net/http.cpp
    ../src/net/mempool_payload.cpp
    ../src/net/request_deadline.cpp
    ../src/net/retry_after.cpp
    ../src/net/retry_policy.cpp
    ../src/net/streaming_json_validator.cpp
    ../src/origin/policy.cpp
    ../src/provisioning/bounded_http_request.cpp
    ../src/provisioning/probe_stage_policy.cpp
    ../src/render/layout.cpp
    ../src/render/renderer.cpp
    ../src/sources/deferred.cpp
    ../src/sources/coordinator.cpp
    ../src/sources/mempool_api.cpp
    ../src/sources/rpc_protocol.cpp
    ../src/sources/stratum_protocol.cpp)

add_library(chain-watcher-core STATIC ${CHAIN_WATCHER_CORE_SOURCES})
target_include_directories(chain-watcher-core PUBLIC ../include ../boards)
target_compile_options(
  chain-watcher-core
  PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow)
if(CHAIN_WATCHER_WARNINGS_AS_ERRORS)
  target_compile_options(chain-watcher-core PRIVATE -Werror)
endif()

add_library(chain-watcher-svg STATIC svg_canvas.cpp)
target_include_directories(chain-watcher-svg PUBLIC . ../include)
target_link_libraries(chain-watcher-svg PUBLIC chain-watcher-core)
target_compile_options(chain-watcher-svg PRIVATE -Wall -Wextra -Wpedantic)
if(CHAIN_WATCHER_WARNINGS_AS_ERRORS)
  target_compile_options(chain-watcher-svg PRIVATE -Werror)
endif()

add_executable(chain-watcher-sim simulator_main.cpp)
target_link_libraries(chain-watcher-sim PRIVATE chain-watcher-svg)
target_compile_options(chain-watcher-sim PRIVATE -Wall -Wextra -Wpedantic)
if(CHAIN_WATCHER_WARNINGS_AS_ERRORS)
  target_compile_options(chain-watcher-sim PRIVATE -Werror)
endif()

enable_testing()
add_executable(chain-watcher-tests
               ../test/test_core.cpp
               ../test/test_device_config.cpp
               ../test/test_parsers.cpp
               ../test/test_render.cpp)
target_include_directories(chain-watcher-tests PRIVATE . ../include ../test)
target_link_libraries(chain-watcher-tests PRIVATE chain-watcher-svg)
target_compile_definitions(
  chain-watcher-tests
  PRIVATE CHAIN_WATCHER_FIXTURE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/../../fixtures")
target_compile_options(chain-watcher-tests PRIVATE -Wall -Wextra -Wpedantic)
if(CHAIN_WATCHER_WARNINGS_AS_ERRORS)
  target_compile_options(chain-watcher-tests PRIVATE -Werror)
endif()
add_test(NAME chain-watcher-tests COMMAND chain-watcher-tests)
