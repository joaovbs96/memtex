# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
# Installs the build, then configures, builds and runs tests/package against
# the install. Arguments: BUILD_DIR, SOURCE_DIR, CONFIG, GENERATOR, PLATFORM, PREFIX_PATH,
# PXR_DIR, TBB_DIR, MATERIALX_DIR, OPENSUBDIV_DIR, PYTHON3_ROOT_DIR, LIBDIR.
set(_install ${BUILD_DIR}/package_test/install)
set(_consumer ${BUILD_DIR}/package_test/consumer)
file(REMOVE_RECURSE ${BUILD_DIR}/package_test)
execute_process(COMMAND ${CMAKE_COMMAND} --install ${BUILD_DIR} --config ${CONFIG} --prefix ${_install}
                RESULT_VARIABLE rv)
if(rv)
    message(FATAL_ERROR "install failed: ${rv}")
endif()
if(NOT LIBDIR)
    set(LIBDIR lib)
endif()
foreach(_file ${LIBDIR}/usd/plugInfo.json ${LIBDIR}/usd/arMemtex/resources/plugInfo.json
              ${LIBDIR}/usd/hioMemtex/resources/plugInfo.json ${LIBDIR}/cmake/memtex/memtexConfig.cmake
              include/memtex/texture.h)
    if(NOT EXISTS ${_install}/${_file})
        message(FATAL_ERROR "missing from the install: ${_file}")
    endif()
endforeach()
set(_platform)
set(_python)
if(PYTHON3_ROOT_DIR)
    set(_python -DPython3_ROOT_DIR=${PYTHON3_ROOT_DIR})
endif()
if(PLATFORM)
    set(_platform -A ${PLATFORM})
endif()
execute_process(COMMAND ${CMAKE_COMMAND} -S ${SOURCE_DIR}/tests/package -B ${_consumer} -G ${GENERATOR} ${_platform}
                        "-DCMAKE_PREFIX_PATH=${_install};${PREFIX_PATH}" -Dpxr_DIR=${PXR_DIR} -DTBB_DIR=${TBB_DIR}
                        -DMaterialX_DIR=${MATERIALX_DIR} -DOpenSubdiv_DIR=${OPENSUBDIV_DIR}
                        -Dmemtex_DIR=${_install}/${LIBDIR}/cmake/memtex ${_python}
                RESULT_VARIABLE rv)
if(rv)
    message(FATAL_ERROR "configuring the consumer failed: ${rv}")
endif()
execute_process(COMMAND ${CMAKE_COMMAND} --build ${_consumer} --config ${CONFIG} RESULT_VARIABLE rv)
if(rv)
    message(FATAL_ERROR "building the consumer failed: ${rv}")
endif()
# The consumer runs with the installed libraries first on the search path.
if(WIN32)
    set(ENV{PATH} "${_install}/bin;$ENV{PATH}")
else()
    set(ENV{LD_LIBRARY_PATH} "${_install}/${LIBDIR}:$ENV{LD_LIBRARY_PATH}")
    set(ENV{DYLD_LIBRARY_PATH} "${_install}/${LIBDIR}:$ENV{DYLD_LIBRARY_PATH}")
endif()
set(ENV{PXR_PLUGINPATH_NAME} "")
file(GLOB_RECURSE _exe ${_consumer}/consumer ${_consumer}/consumer.exe)
execute_process(COMMAND ${_exe} RESULT_VARIABLE rv)
if(rv)
    message(FATAL_ERROR "the consumer failed: ${rv}")
endif()
