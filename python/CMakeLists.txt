# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
# The memtex Python package. Build tree layout, next to the memtex libraries:
#   <build>/bin/<config>/python/memtex/{__init__.py, _memtex.*, materialx.py, _materialx.*}
# Install layout: <prefix>/lib/python/memtex.

set(MEMTEX_PYTHON_INSTALL_DIR ${CMAKE_INSTALL_LIBDIR}/python/memtex)
set(_package_dir ${CMAKE_BINARY_DIR}/bin/$<CONFIG>/python/memtex)

function(memtex_python_module target)
    cmake_parse_arguments(M "" "" "SOURCES;LIBS" ${ARGN})
    nanobind_add_module(${target} NB_STATIC ${M_SOURCES})
    target_link_libraries(${target} PRIVATE ${M_LIBS})
    set_target_properties(${target} PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY ${_package_dir}
        RUNTIME_OUTPUT_DIRECTORY ${_package_dir})
    # The installed module finds the memtex libraries (two directories up) and
    # the directories of the libraries it links without environment variables.
    if(APPLE)
        set_target_properties(${target} PROPERTIES INSTALL_RPATH "@loader_path/../..")
    elseif(UNIX)
        set_target_properties(${target} PROPERTIES INSTALL_RPATH "$ORIGIN/../..")
    endif()
    set_target_properties(${target} PROPERTIES INSTALL_RPATH_USE_LINK_PATH TRUE)
    install(TARGETS ${target} LIBRARY DESTINATION ${MEMTEX_PYTHON_INSTALL_DIR}
                              RUNTIME DESTINATION ${MEMTEX_PYTHON_INSTALL_DIR})
endfunction()

memtex_python_module(_memtex SOURCES src/module.cpp LIBS memtex)
set(_python_files memtex/__init__.py memtex/export.py)
if(TARGET memtexMaterialX)
    # memtex.materialx: registers the loader with MaterialX's Python image
    # handlers. Needs the MaterialX version of the MaterialX Python package.
    memtex_python_module(_materialx SOURCES src/materialx_module.cpp LIBS memtexMaterialX)
    target_include_directories(_materialx PRIVATE src)
    list(APPEND _python_files memtex/materialx.py)
endif()

if(TARGET memtexUsd)
    # memtex.usd: export_stage / export_layer (memtex/usd/export.h).
    memtex_python_module(_usd SOURCES src/usd_module.cpp LIBS memtexUsd)
    target_include_directories(_usd PRIVATE src)
    list(APPEND _python_files memtex/usd.py)
endif()

# memtex/_version.py is generated from the project version.
install(FILES ${CMAKE_BINARY_DIR}/generated/python/memtex/_version.py DESTINATION ${MEMTEX_PYTHON_INSTALL_DIR})
set(_copies COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_BINARY_DIR}/generated/python/memtex/_version.py ${_package_dir}/)
foreach(_file IN LISTS _python_files)
    list(APPEND _copies COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/${_file}
                                ${_package_dir}/)
    install(FILES ${_file} DESTINATION ${MEMTEX_PYTHON_INSTALL_DIR})
endforeach()
add_custom_target(memtex_python_files ALL ${_copies} VERBATIM)
add_dependencies(memtex_python_files _memtex)
if(TARGET _materialx)
    add_dependencies(memtex_python_files _materialx)
endif()
if(TARGET _usd)
    add_dependencies(memtex_python_files _usd)
endif()
