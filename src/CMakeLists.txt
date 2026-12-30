# Minimal ESP-IDF component registration for PlatformIO (Tier 6c).
FILE(GLOB_RECURSE app_sources ${CMAKE_SOURCE_DIR}/src/*.*)
idf_component_register(SRCS ${app_sources})
