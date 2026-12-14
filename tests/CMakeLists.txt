# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
set(MEMTEX_TEST_DATA ${CMAKE_BINARY_DIR}/test_data)

# PATH ends up as: the build's bin directory, then MEMTEX_RUNTIME_DIRS in order.
# Outside Windows the shared libraries are found through LD_LIBRARY_PATH (and
# DYLD_LIBRARY_PATH on macOS): build-tree binaries and the package test's
# consumer need the runtime directories there.
set(_env_mod "OCIO=unset:")
set(_runtime_dirs ${MEMTEX_RUNTIME_DIRS})
list(REVERSE _runtime_dirs)
foreach(_dir IN LISTS _runtime_dirs)
    list(APPEND _env_mod "PATH=path_list_prepend:${_dir}")
    if(NOT WIN32)
        list(APPEND _env_mod "LD_LIBRARY_PATH=path_list_prepend:${_dir}")
        if(APPLE)
            list(APPEND _env_mod "DYLD_LIBRARY_PATH=path_list_prepend:${_dir}")
        endif()
    endif()
endforeach()
list(APPEND _env_mod "PATH=path_list_prepend:${CMAKE_BINARY_DIR}/bin/$<CONFIG>")

function(memtex_test name)
    cmake_parse_arguments(T "" "" "SOURCES;LIBS;ARGS;ENV" ${ARGN})
    add_executable(${name} ${T_SOURCES})
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(${name} PRIVATE memtex ${T_LIBS})
    add_test(NAME ${name} COMMAND ${name} ${T_ARGS})
    set_tests_properties(${name} PROPERTIES ENVIRONMENT_MODIFICATION "${_env_mod};${T_ENV}" TIMEOUT 300)
endfunction()

# make_texture reference images, written by a separate process.
add_executable(memtex_maketx_reference maketx_reference.cpp)
target_include_directories(memtex_maketx_reference PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(memtex_maketx_reference PRIVATE memtex)
add_test(NAME memtex_maketx_reference COMMAND memtex_maketx_reference ${MEMTEX_TEST_DATA}/maketx)
set_tests_properties(memtex_maketx_reference PROPERTIES ENVIRONMENT_MODIFICATION "${_env_mod}" TIMEOUT 120
                     FIXTURES_SETUP maketx_reference)

memtex_test(test_registry SOURCES test_registry.cpp)
memtex_test(test_mip_parity SOURCES test_mip_parity.cpp ARGS ${MEMTEX_TEST_DATA}/maketx)
set_tests_properties(test_mip_parity PROPERTIES FIXTURES_REQUIRED maketx_reference)
memtex_test(test_oiio_zero_copy SOURCES test_oiio_zero_copy.cpp ARGS ${MEMTEX_TEST_DATA}/oiio)
memtex_test(test_oiio_encoded SOURCES test_oiio_encoded.cpp ARGS ${MEMTEX_TEST_DATA}/maketx)
set_tests_properties(test_oiio_encoded PROPERTIES FIXTURES_REQUIRED maketx_reference)
memtex_test(test_inputs SOURCES test_inputs.cpp ARGS ${MEMTEX_TEST_DATA}/maketx)
set_tests_properties(test_inputs PROPERTIES FIXTURES_REQUIRED maketx_reference)
memtex_test(test_export_core SOURCES test_export_core.cpp ARGS ${MEMTEX_TEST_DATA}/export_core)
if(NOT MEMTEX_BUILD_USD)
    memtex_test(test_concurrency SOURCES test_concurrency.cpp ARGS 3)
endif()
# Documentation snippets (examples/snippets): the code blocks of README.md and
# docs/ are copies of these files (test_python_doc_snippets checks that). Each
# runs in its own directory, since some write files.
set(_snippets ${CMAKE_SOURCE_DIR}/examples/snippets)
function(memtex_snippet_dir name)
    file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/snippets/${name})
    set_tests_properties(${name} PROPERTIES WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/snippets/${name})
endfunction()
memtex_test(snippet_publish SOURCES ${_snippets}/publish.cpp)
memtex_test(snippet_readme_publish SOURCES ${_snippets}/readme_publish.cpp)
memtex_test(snippet_sources SOURCES ${_snippets}/sources.cpp)
memtex_test(snippet_oiio_texture_system SOURCES ${_snippets}/oiio_texture_system.cpp)
if(TARGET memtexMaterialX)
    memtex_test(snippet_materialx_image_handler SOURCES ${_snippets}/materialx_image_handler.cpp LIBS memtexMaterialX)
    memtex_test(snippet_materialx_export SOURCES ${_snippets}/materialx_export.cpp
                LIBS memtexMaterialX MaterialXFormat MaterialXCore)
    memtex_snippet_dir(snippet_materialx_export)
endif()

if(TARGET memtexMaterialX)
    memtex_test(test_materialx_loader SOURCES test_materialx_loader.cpp LIBS memtexMaterialX)
    memtex_test(test_materialx_export SOURCES test_materialx_export.cpp LIBS memtexMaterialX MaterialXFormat
                MaterialXCore ARGS ${MEMTEX_TEST_DATA}/export_mtlx)
endif()

if(MEMTEX_BUILD_USD)
    set(_usd_env "PXR_PLUGINPATH_NAME=set:${CMAKE_BINARY_DIR}/bin/$<CONFIG>/usd")
    memtex_test(test_ar_resolver SOURCES test_ar_resolver.cpp LIBS arMemtex ar tf plug sdf usd ENV ${_usd_env}
                ARGS env)
    # Registration from code instead of the environment, before and after the
    # first ArGetResolver() call.
    foreach(_mode runtime late)
        add_test(NAME test_ar_resolver_${_mode}
                 COMMAND test_ar_resolver ${_mode} ${CMAKE_BINARY_DIR}/bin/$<CONFIG>/usd)
        set_tests_properties(test_ar_resolver_${_mode} PROPERTIES
                             ENVIRONMENT_MODIFICATION "${_env_mod};PXR_PLUGINPATH_NAME=unset:" TIMEOUT 300)
    endforeach()
    memtex_test(test_hio_plugin SOURCES test_hio_plugin.cpp LIBS hio ar tf plug ENV ${_usd_env})
    memtex_test(test_concurrency SOURCES test_concurrency.cpp LIBS arMemtex hio ar tf ENV ${_usd_env} ARGS 3)
    target_compile_definitions(test_concurrency PRIVATE MEMTEX_TEST_USD)
    memtex_test(test_usd_stage SOURCES test_usd_stage.cpp
                LIBS arMemtex usd usdShade sdf sdr hd hdMtlx hio usdImaging ar tf MaterialXCore
                ENV ${_usd_env} ARGS ${MEMTEX_TEST_DATA}/usd_stage)
    memtex_test(test_export SOURCES test_export.cpp LIBS memtexUsd arMemtex usd usdShade usdGeom usdLux sdf tf vt
                ENV ${_usd_env} ARGS ${MEMTEX_TEST_DATA}/export)

    memtex_test(snippet_update_usd SOURCES ${_snippets}/update_usd.cpp LIBS arMemtex usd usdShade sdf ar tf vt
                ENV ${_usd_env})
    memtex_test(snippet_export_stage SOURCES ${_snippets}/export_stage.cpp LIBS memtexUsd usd usdShade sdf tf vt
                ENV ${_usd_env})
    memtex_snippet_dir(snippet_export_stage)
    # Registers the plugins from code: PXR_PLUGINPATH_NAME stays unset.
    memtex_test(snippet_register_plugins SOURCES ${_snippets}/register_plugins.cpp LIBS arMemtex plug ar tf
                ENV "PXR_PLUGINPATH_NAME=unset:" ARGS ${CMAKE_BINARY_DIR}/bin/$<CONFIG>/usd)

    # Storm renders: need a GPU and an OpenGL context, so they carry the "gpu"
    # label and a shared GPU resource lock (ctest -LE gpu skips them).
    if(TARGET usdImagingGL AND TARGET hdSt AND TARGET OpenGL::GL)
        option(MEMTEX_BUILD_GPU_TESTS "Build the Storm render tests (need a GPU)" ON)
    endif()
    if(MEMTEX_BUILD_GPU_TESTS)
        memtex_test(test_storm SOURCES test_storm.cpp
                    LIBS arMemtex usdImagingGL hdSt hdx hgi garch glf hd cameraUtil usd usdShade sdf gf tf
                    ENV ${_usd_env} ARGS ${MEMTEX_TEST_DATA}/storm)
        target_link_libraries(test_storm PRIVATE OpenGL::GL)
        if(WIN32)
            target_link_libraries(test_storm PRIVATE user32 gdi32)
        endif()
        set_tests_properties(test_storm PROPERTIES LABELS gpu RESOURCE_LOCK gpu TIMEOUT 600)
        # The same cases on HgiVulkan. Skipped (exit code 5) when the USD build
        # has no HgiVulkan or no Vulkan device is available.
        # HGI_ENABLE_VULKAN: without it Storm ignores the HgiVulkan driver and
        # creates HgiGL.
        add_test(NAME test_storm_vulkan COMMAND test_storm ${MEMTEX_TEST_DATA}/storm_vulkan vulkan)
        set_tests_properties(test_storm_vulkan PROPERTIES
                             ENVIRONMENT_MODIFICATION "${_env_mod};${_usd_env};HGI_ENABLE_VULKAN=set:1"
                             LABELS gpu RESOURCE_LOCK gpu TIMEOUT 600 SKIP_RETURN_CODE 5)
    endif()
    # MaterialX's GLSL TextureBaker saving baked textures into memtex (opens
    # its own OpenGL context).
    if(MEMTEX_BUILD_GPU_TESTS AND TARGET memtexMaterialX AND TARGET MaterialXRenderGlsl)
        memtex_test(test_materialx_bake SOURCES test_materialx_bake.cpp
                    LIBS memtexMaterialX MaterialXRenderGlsl MaterialXGenGlsl MaterialXFormat arMemtex ar tf
                    ENV ${_usd_env} ARGS ${MATERIALX_BASE_DIR})
        set_tests_properties(test_materialx_bake PROPERTIES LABELS gpu RESOURCE_LOCK gpu TIMEOUT 600)
    endif()
endif()

# The install tree as a downstream project sees it: find_package(memtex),
# link, register the installed plugins and resolve a memtex: asset.
if(MEMTEX_BUILD_USD)
    add_test(NAME test_package
             COMMAND ${CMAKE_COMMAND} -DBUILD_DIR=${CMAKE_BINARY_DIR} -DSOURCE_DIR=${CMAKE_SOURCE_DIR}
                     -DCONFIG=$<CONFIG> "-DGENERATOR=${CMAKE_GENERATOR}" "-DPLATFORM=${CMAKE_GENERATOR_PLATFORM}"
                     "-DPREFIX_PATH=${CMAKE_PREFIX_PATH}" -DPXR_DIR=${pxr_DIR} -DTBB_DIR=${TBB_DIR}
                     -DPYTHON3_ROOT_DIR=${Python3_ROOT_DIR} -DLIBDIR=${CMAKE_INSTALL_LIBDIR}
                     -DMATERIALX_DIR=${MaterialX_DIR} -DOPENSUBDIV_DIR=${OpenSubdiv_DIR}
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/package_test.cmake)
    set_tests_properties(test_package PROPERTIES ENVIRONMENT_MODIFICATION "${_env_mod}" TIMEOUT 600)
endif()

# Python tests (pytest), run with the built package and, for the USD tests,
# OpenUSD's Python modules. Windows does not search PATH for the DLLs of
# Python extensions: MEMTEX_DLL_PATH and PXR_USD_WINDOWS_DLL_PATH name them.
if(MEMTEX_BUILD_PYTHON)
    set(_py_env ${_env_mod} "PYTHONPATH=reset:" "PYTHONPATH=path_list_append:${CMAKE_BINARY_DIR}/bin/$<CONFIG>/python"
                "MEMTEX_DLL_PATH=reset:" "PXR_USD_WINDOWS_DLL_PATH=reset:" "PYTHONDONTWRITEBYTECODE=set:1")
    foreach(_dir IN ITEMS ${CMAKE_BINARY_DIR}/bin/$<CONFIG> ${MEMTEX_RUNTIME_DIRS})
        list(APPEND _py_env "MEMTEX_DLL_PATH=path_list_append:${_dir}" "PXR_USD_WINDOWS_DLL_PATH=path_list_append:${_dir}")
    endforeach()
    if(MEMTEX_BUILD_USD)
        set(_usd_python_default "")
        if(EXISTS ${pxr_DIR}/lib/python/pxr)
            set(_usd_python_default ${pxr_DIR}/lib/python)
        endif()
        set(MEMTEX_USD_PYTHON_DIR "${_usd_python_default}" CACHE PATH "Directory holding OpenUSD's pxr Python package")
        if(MEMTEX_USD_PYTHON_DIR)
            list(APPEND _py_env "PYTHONPATH=path_list_append:${MEMTEX_USD_PYTHON_DIR}" ${_usd_env})
        endif()
    endif()

    function(memtex_python_test name file)
        cmake_parse_arguments(T "" "" "LABELS" ${ARGN})
        add_test(NAME ${name}
                 COMMAND ${Python_EXECUTABLE} -m pytest -q -p no:cacheprovider ${CMAKE_CURRENT_SOURCE_DIR}/python/${file}
                 WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
        # pytest exits with 5 when a module skips itself (a missing optional
        # package) and nothing is collected: report that as skipped.
        set_tests_properties(${name} PROPERTIES ENVIRONMENT_MODIFICATION "${_py_env}" TIMEOUT 300
                             SKIP_RETURN_CODE 5)
        if(T_LABELS)
            set_tests_properties(${name} PROPERTIES LABELS "${T_LABELS}")
        endif()
        if(gpu IN_LIST T_LABELS)
            set_tests_properties(${name} PROPERTIES RESOURCE_LOCK gpu)
        endif()
    endfunction()

    # A Python script run as a test: exit code 0 passes, 5 skips (a missing
    # optional package).
    function(memtex_python_script name file)
        cmake_parse_arguments(T "" "" "ARGS;LABELS" ${ARGN})
        file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/snippets/${name})
        add_test(NAME ${name} COMMAND ${Python_EXECUTABLE} ${file} ${T_ARGS}
                 WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/snippets/${name})
        set_tests_properties(${name} PROPERTIES ENVIRONMENT_MODIFICATION "${_py_env}" TIMEOUT 300
                             SKIP_RETURN_CODE 5)
        if(T_LABELS)
            set_tests_properties(${name} PROPERTIES LABELS "${T_LABELS}")
        endif()
        if(gpu IN_LIST T_LABELS)
            set_tests_properties(${name} PROPERTIES RESOURCE_LOCK gpu)
        endif()
    endfunction()
    set(_examples ${CMAKE_SOURCE_DIR}/examples/python)

    memtex_python_test(test_python_registry test_registry.py)
    memtex_python_test(test_python_doc_snippets test_doc_snippets.py)
    memtex_python_script(example_publish_arrays ${_examples}/publish_arrays.py)
    memtex_python_script(snippet_python_core_check ${_snippets}/core_check.py)
    if(TARGET _materialx)
        # Needs MaterialX's Python package (pip "MaterialX") of the version
        # memtex was built with; skipped otherwise.
        memtex_python_test(test_python_materialx test_materialx.py)
        memtex_python_test(test_python_materialx_export test_materialx_export.py)
        memtex_python_script(snippet_python_materialx_export ${_snippets}/materialx_export.py)
    endif()
    if(MEMTEX_BUILD_USD AND MEMTEX_USD_PYTHON_DIR)
        memtex_python_test(test_python_usd test_usd.py)
        memtex_python_test(test_python_export test_export.py)
        memtex_python_script(snippet_python_quickstart ${_snippets}/quickstart.py)
        memtex_python_script(snippet_python_usdview_publish ${_snippets}/usdview_publish.py ARGS --no-ui)
        memtex_python_script(example_streaming_updates ${_examples}/streaming_updates.py)
        memtex_python_script(snippet_python_stage_texture ${_snippets}/stage_texture.py)
        memtex_python_script(snippet_python_export_stage ${_snippets}/export_stage.py)
        memtex_python_script(snippet_python_texture_usda ${_snippets}/open_texture_usda.py)
        memtex_python_script(example_usd_stage ${_examples}/usd_stage.py
                             ARGS ${CMAKE_CURRENT_BINARY_DIR}/snippets/example_usd_stage/out)
        if(MEMTEX_BUILD_GPU_TESTS)
            # Storm renders through UsdAppUtils.FrameRecorder in a PySide6
            # offscreen OpenGL context.
            memtex_python_test(test_python_storm test_storm.py LABELS gpu)
            if(TARGET _materialx)
                # MaterialX's GLSL TextureBaker from Python (its own OpenGL context).
                memtex_python_test(test_python_materialx_bake test_materialx_bake.py LABELS gpu)
                memtex_python_script(example_materialx_openpbr_bake ${_examples}/materialx_openpbr_bake.py
                                     LABELS gpu)
            endif()
        endif()
    endif()
endif()
