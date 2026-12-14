# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
cmake_minimum_required(VERSION 3.22)

project(memtex VERSION 0.9.0 LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# One output directory per configuration, also for single-config generators,
# so the generated plugin layout below has one place to point at.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin/$<CONFIG>)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin/$<CONFIG>)
if(MSVC)
    # Keep a user-wide `vcpkg integrate install` out of the generated
    # projects: its include path would shadow the configured OpenImageIO
    # headers, and its post-build step copies vcpkg DLLs next to each target.
    set(CMAKE_VS_GLOBALS "VCPkgLocalAppDataDisabled=true" "VcpkgEnabled=false")
    add_compile_options(/W3 /permissive- /Zc:__cplusplus /utf-8 /bigobj /wd4251 /wd4275)
    add_compile_definitions(NOMINMAX _USE_MATH_DEFINES)
else()
    # Generated mip levels must match OpenImageIO's arithmetic exactly.
    add_compile_options(-Wall -ffp-contract=off)
endif()

# Imported targets: RelWithDebInfo uses the dependencies' release builds, never
# their debug ones.
set(CMAKE_MAP_IMPORTED_CONFIG_RELWITHDEBINFO "RelWithDebInfo;Release;")
set(CMAKE_MAP_IMPORTED_CONFIG_RELEASE "Release;RelWithDebInfo;")
set(CMAKE_MAP_IMPORTED_CONFIG_MINSIZEREL "Release;RelWithDebInfo;")

option(MEMTEX_BUILD_USD "Build the Ar resolver and Hio image plugins" ON)
option(MEMTEX_BUILD_MATERIALX "Build the MaterialXRender image loader (when MaterialX is found)" ON)
option(MEMTEX_BUILD_TESTS "Build the tests" ON)
option(MEMTEX_BUILD_PYTHON "Build the Python package (needs Python 3.10+ and nanobind)" ON)

find_package(TBB CONFIG REQUIRED)
find_package(OpenImageIO CONFIG REQUIRED)

# memtex/version.h (MEMTEX_VERSION_*) and the Python package's _version.py,
# from the project version.
configure_file(include/memtex/version.h.in ${CMAKE_BINARY_DIR}/generated/include/memtex/version.h @ONLY)
configure_file(python/memtex/_version.py.in ${CMAKE_BINARY_DIR}/generated/python/memtex/_version.py @ONLY)

set(_include_dirs $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
                  $<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/generated/include>
                  $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
set(MEMTEX_INSTALL_TARGETS memtex)

# --- core: registry, sources, mip generation, OpenImageIO binding
add_library(memtex SHARED
    src/core/registry.cpp
    src/core/sources.cpp
    src/core/mips.cpp
    src/core/oiio_cache.cpp
    src/core/export.cpp)
add_library(memtex::memtex ALIAS memtex)
target_include_directories(memtex PUBLIC ${_include_dirs})
target_compile_definitions(memtex PRIVATE MEMTEX_EXPORTS)
target_link_libraries(memtex PUBLIC OpenImageIO::OpenImageIO TBB::tbb)

if(MEMTEX_BUILD_USD)
    # The imaging targets of OpenUSD name OpenGL::GL in their link interface,
    # and Vulkan::Vulkan and Vulkan::shaderc_combined when it was built with
    # Vulkan (HgiVulkan): the imported targets must exist before pxr is found.
    # Optional here: a USD without Vulkan does not need them.
    find_package(OpenGL QUIET)
    find_package(Vulkan QUIET OPTIONAL_COMPONENTS shaderc_combined)
    find_package(pxr CONFIG REQUIRED)
    # USD plugins: arMemtex (Ar URI resolver for "memtex:") and hioMemtex (HioImage).
    add_library(arMemtex SHARED src/ar/resolver.cpp src/ar/asset.cpp)
    add_library(memtex::arMemtex ALIAS arMemtex)
    target_include_directories(arMemtex PUBLIC ${_include_dirs})
    target_compile_definitions(arMemtex PRIVATE ARMEMTEX_EXPORTS)
    target_link_libraries(arMemtex PUBLIC memtex ar tf)

    # memtexUsd: writes the textures a stage references to files and re-authors
    # the paths (memtex/usd/export.h).
    add_library(memtexUsd SHARED src/usd/export.cpp)
    add_library(memtex::memtexUsd ALIAS memtexUsd)
    target_include_directories(memtexUsd PUBLIC ${_include_dirs})
    target_compile_definitions(memtexUsd PRIVATE MEMTEXUSD_EXPORTS)
    target_link_libraries(memtexUsd PUBLIC memtex arMemtex sdf usd tf vt)
    list(APPEND MEMTEX_INSTALL_TARGETS memtexUsd)

    add_library(hioMemtex SHARED src/hio/image.cpp)
    add_library(memtex::hioMemtex ALIAS hioMemtex)
    target_link_libraries(hioMemtex PRIVATE memtex arMemtex hio ar tf gf vt)
    list(APPEND MEMTEX_INSTALL_TARGETS arMemtex)
    # hioMemtex is only loaded by USD's plugin system: installed, not exported
    # (it exports no symbols, so it has no import library to link).
    install(TARGETS hioMemtex RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})

    # USD's plugin layout: <dir>/plugInfo.json includes
    # <dir>/<plugin>/resources/plugInfo.json (one directory per plugin; plugins
    # sharing a resource directory are registered only once). LibraryPath is
    # relative to <dir>/<plugin>.
    set(MEMTEX_PLUGIN_DIR "${CMAKE_BINARY_DIR}/bin/$<CONFIG>/usd")
    set(_plugin_root_info "{\n    \"Includes\": [\"*/resources/\"]\n}\n")
    file(GENERATE OUTPUT ${MEMTEX_PLUGIN_DIR}/plugInfo.json CONTENT "${_plugin_root_info}")
    file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/install/$<CONFIG>/plugInfo.json CONTENT "${_plugin_root_info}")
    if(WIN32)
        set(_installed_library_dir ${CMAKE_INSTALL_BINDIR})
    else()
        set(_installed_library_dir ${CMAKE_INSTALL_LIBDIR})
    endif()
    set(MEMTEX_INSTALL_PLUGIN_DIR ${CMAKE_INSTALL_LIBDIR}/usd)
    foreach(_plugin ar hio)
        set(_name ${_plugin}Memtex)
        file(READ ${CMAKE_CURRENT_SOURCE_DIR}/src/${_plugin}/plugInfo.json.in _plug_info)
        string(REPLACE "@LIBRARY_PATH@" "../../$<TARGET_FILE_NAME:${_name}>" _build_info "${_plug_info}")
        file(GENERATE OUTPUT ${MEMTEX_PLUGIN_DIR}/${_name}/resources/plugInfo.json CONTENT "${_build_info}")
        file(RELATIVE_PATH _relative /prefix/${MEMTEX_INSTALL_PLUGIN_DIR}/${_name} /prefix/${_installed_library_dir})
        string(REPLACE "@LIBRARY_PATH@" "${_relative}/$<TARGET_FILE_NAME:${_name}>" _install_info "${_plug_info}")
        file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/install/$<CONFIG>/${_name}/plugInfo.json CONTENT "${_install_info}")
        install(FILES ${CMAKE_BINARY_DIR}/install/$<CONFIG>/${_name}/plugInfo.json
                DESTINATION ${MEMTEX_INSTALL_PLUGIN_DIR}/${_name}/resources)
    endforeach()
    install(FILES ${CMAKE_BINARY_DIR}/install/$<CONFIG>/plugInfo.json DESTINATION ${MEMTEX_INSTALL_PLUGIN_DIR})
endif()

if(MEMTEX_BUILD_MATERIALX)
    find_package(MaterialX CONFIG QUIET)
    if(MaterialX_FOUND AND TARGET MaterialXRender)
        # MaterialXRender ImageLoader for "memtex:" file names (renderers built on
        # MaterialX's own image handlers, outside USD).
        add_library(memtexMaterialX SHARED src/materialx/image_loader.cpp src/materialx/export.cpp)
        add_library(memtex::memtexMaterialX ALIAS memtexMaterialX)
        target_include_directories(memtexMaterialX PUBLIC ${_include_dirs})
        target_compile_definitions(memtexMaterialX PRIVATE MEMTEXMATERIALX_EXPORTS)
        target_link_libraries(memtexMaterialX PUBLIC memtex MaterialXRender MaterialXFormat MaterialXCore)
        list(APPEND MEMTEX_INSTALL_TARGETS memtexMaterialX)
    else()
        message(STATUS "memtex: MaterialX not found, the MaterialXRender image loader is not built")
        set(MEMTEX_BUILD_MATERIALX OFF)
    endif()
endif()

# --- Python package (nanobind)
if(MEMTEX_BUILD_PYTHON)
    find_package(Python 3.10 COMPONENTS Interpreter Development.Module QUIET)
    if(Python_FOUND AND NOT nanobind_DIR)
        # nanobind installed with pip: ask it for its CMake directory.
        execute_process(COMMAND ${Python_EXECUTABLE} -m nanobind --cmake_dir
                        OUTPUT_VARIABLE _nanobind_dir OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(_nanobind_dir)
            set(nanobind_DIR ${_nanobind_dir} CACHE PATH "nanobind CMake directory")
        endif()
    endif()
    if(Python_FOUND)
        find_package(nanobind CONFIG QUIET)
    endif()
    if(Python_FOUND AND nanobind_FOUND)
        add_subdirectory(python)
    else()
        message(STATUS "memtex: Python or nanobind not found, the Python package is not built")
        set(MEMTEX_BUILD_PYTHON OFF)
    endif()
endif()

# --- install and package config
# Installed libraries find each other and their dependencies' directories
# (the link paths) through an RPATH relative to their own location.
set(_rpath_targets ${MEMTEX_INSTALL_TARGETS})
if(TARGET hioMemtex)
    list(APPEND _rpath_targets hioMemtex) # installed, not exported
endif()
foreach(_target IN LISTS _rpath_targets)
    if(APPLE)
        set_target_properties(${_target} PROPERTIES INSTALL_RPATH "@loader_path")
    elseif(UNIX)
        set_target_properties(${_target} PROPERTIES INSTALL_RPATH "$ORIGIN")
    endif()
    set_target_properties(${_target} PROPERTIES INSTALL_RPATH_USE_LINK_PATH TRUE)
endforeach()
install(TARGETS ${MEMTEX_INSTALL_TARGETS} EXPORT memtexTargets
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
set(_headers include/memtex/export.h include/memtex/api.h include/memtex/texture.h include/memtex/mips.h include/memtex/oiio_cache.h)
list(APPEND _headers ${CMAKE_BINARY_DIR}/generated/include/memtex/version.h)
install(FILES ${_headers} DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/memtex)
if(MEMTEX_BUILD_USD)
    install(FILES include/memtex/usd/asset.h include/memtex/usd/export.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/memtex/usd)
endif()
if(MEMTEX_BUILD_MATERIALX)
    install(FILES include/memtex/materialx/image_loader.h include/memtex/materialx/export.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/memtex/materialx)
endif()
install(EXPORT memtexTargets NAMESPACE memtex:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/memtex)
configure_package_config_file(cmake/memtexConfig.cmake.in ${CMAKE_BINARY_DIR}/memtexConfig.cmake
                              INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/memtex
                              PATH_VARS CMAKE_INSTALL_LIBDIR)
write_basic_package_version_file(${CMAKE_BINARY_DIR}/memtexConfigVersion.cmake COMPATIBILITY SameMajorVersion)
install(FILES ${CMAKE_BINARY_DIR}/memtexConfig.cmake ${CMAKE_BINARY_DIR}/memtexConfigVersion.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/memtex)

if(MEMTEX_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
