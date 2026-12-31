cmake_minimum_required(VERSION 3.16)
project(m5_boundary_oracle LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
add_compile_definitions(MELONDS_ORACLE_HOOKS)
get_filename_component(ROOT "../.." ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
set(MELONDS_DIR "${ROOT}/vendor/ndsrecomp/third_party/melonDS")
set(BUILD_QT_SDL OFF CACHE BOOL "" FORCE)
set(ENABLE_OGLRENDERER OFF CACHE BOOL "" FORCE)
set(ENABLE_GDBSTUB OFF CACHE BOOL "" FORCE)
set(ENABLE_JIT OFF CACHE BOOL "" FORCE)
set(ENABLE_LTO OFF CACHE BOOL "" FORCE)
set(ENABLE_LTO_RELEASE OFF CACHE BOOL "" FORCE)
# Do not enable MELONDS_ORACLE_HOOKS: the upstream full-boot patch set
# is incomplete at this pin. Bounded single-instruction execution needs none.
add_subdirectory("${MELONDS_DIR}" melonDS)
add_executable(m5_boundary_oracle replay.cpp
    "${ROOT}/vendor/ndsrecomp/oracle/shim/platform_oracle.cpp"
    capture_hooks.cpp)
target_compile_definitions(core PRIVATE MELONDS_ORACLE_BREAK=0)
target_link_libraries(m5_boundary_oracle PRIVATE core)
add_executable(m5_image_capture image_capture.cpp
    "${ROOT}/vendor/ndsrecomp/oracle/shim/platform_oracle.cpp"
    capture_hooks.cpp)
target_link_libraries(m5_image_capture PRIVATE core)
add_executable(m5_audio_capture audio_capture.cpp
    "${ROOT}/vendor/ndsrecomp/oracle/shim/platform_oracle.cpp"
    capture_hooks.cpp)
target_link_libraries(m5_audio_capture PRIVATE core)
