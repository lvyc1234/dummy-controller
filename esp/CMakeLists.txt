cmake_minimum_required(VERSION 3.19)
set(versions_file "${CMAKE_CURRENT_SOURCE_DIR}/../release.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${versions_file}")
file(READ "${versions_file}" versions_json)
string(JSON PROJECT_VER GET "${versions_json}" esp32)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(dummy_secure)


# Build only the local dispatcher with an extra listening descriptor. Leave IDF intact.
idf_component_get_property(http_lib esp_http_server COMPONENT_LIB)
idf_component_get_property(http_dir esp_http_server COMPONENT_DIR)
set(dispatch "${http_dir}/src/httpd_main.c")
set(extension "${CMAKE_CURRENT_SOURCE_DIR}/dual_listener.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${dispatch}" "${extension}")
set(generated "${CMAKE_CURRENT_BINARY_DIR}/dual_httpd.c")
execute_process(COMMAND "${PYTHON}" "${extension}" "${dispatch}" "${generated}"
                COMMAND_ERROR_IS_FATAL ANY)
get_target_property(sources ${http_lib} SOURCES)
list(FILTER sources EXCLUDE REGEX "(^|/)httpd_main[.]c$")
set_property(TARGET ${http_lib} PROPERTY SOURCES "${sources};${generated}")
target_include_directories(${http_lib} PRIVATE "${http_dir}/src")
