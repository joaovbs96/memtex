# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
# A downstream project that finds the installed package.
cmake_minimum_required(VERSION 3.22)
project(memtex_package_consumer LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_MAP_IMPORTED_CONFIG_RELWITHDEBINFO "RelWithDebInfo;Release;")
if(MSVC)
    set(CMAKE_VS_GLOBALS "VCPkgLocalAppDataDisabled=true" "VcpkgEnabled=false")
    add_compile_definitions(NOMINMAX)
endif()
# [doc]
find_package(memtex CONFIG REQUIRED)
add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE memtex::memtex memtex::arMemtex)
# [/doc]
target_compile_definitions(consumer PRIVATE "MEMTEX_PLUGIN_DIR=\"${MEMTEX_PLUGIN_DIR}\"")
