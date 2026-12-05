# Build from https://github.com/Gin-no-kami/waifu2x-caffe/tree/v1.1.2 (MIT).
# Supply SOURCE, BUILD and DESTINATION to cmake -P; the destination must be new.
# The source checkout needs its submodules and the upstream Caffe checkout.
# CUDA, cuDNN, Caffe and other build/runtime dependencies are not bundled.
foreach(name SOURCE BUILD DESTINATION)
    if(NOT DEFINED ${name} OR "${${name}}" STREQUAL "")
        message(FATAL_ERROR "Set ${name} to an absolute path")
    endif()
    if(NOT IS_ABSOLUTE "${${name}}")
        message(FATAL_ERROR "${name} must be an absolute path")
    endif()
endforeach()
if(EXISTS "${DESTINATION}")
    message(FATAL_ERROR "Destination already exists; existing data will not be overwritten")
endif()
execute_process(COMMAND git -C "${SOURCE}" rev-parse HEAD
    OUTPUT_VARIABLE revision OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE status)
if(NOT status EQUAL 0 OR NOT revision STREQUAL "b0999bfbc875f56cab993fbdc90056f27555dea9")
    message(FATAL_ERROR "SOURCE must be the v1.1.2 Linux fork checkout")
endif()
foreach(entry IN ITEMS
    "caffe|94e8bd5e55ab9456b955c40320877a80c2b6b0c3"
    "rapidjson|c8c8ad47c372dc724cbabcbaf5c62aee4618afeb"
    "stb|955dfe991b26f6fb1287ec0093f606843487b099"
    "msgpack-c|42181289ed9c12fbf70ed3f1320c7ef9a4f76836")
    string(REPLACE "|" ";" parts "${entry}")
    list(GET parts 0 name)
    list(GET parts 1 expected)
    execute_process(COMMAND git -C "${SOURCE}/${name}" rev-parse HEAD
        OUTPUT_VARIABLE revision OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE status)
    if(NOT status EQUAL 0 OR NOT revision STREQUAL expected)
        message(FATAL_ERROR "Incorrect or missing pinned source: ${name}")
    endif()
endforeach()
if(NOT EXISTS "${SOURCE}/caffe/CMakeLists.txt" OR NOT EXISTS "${SOURCE}/caffe/LICENSE"
    OR NOT EXISTS "${SOURCE}/bin/models")
    message(FATAL_ERROR "The upstream Caffe checkout or models are missing")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${SOURCE}" -B "${BUILD}"
    "-DCMAKE_BUILD_WITH_INSTALL_RPATH=ON" "-DCMAKE_INSTALL_RPATH=$ORIGIN;$ORIGIN/lib"
    RESULT_VARIABLE status)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "Caffe configuration failed")
endif()
# Upstream otherwise downloads mutable tags and statically links their contents.
file(STRINGS "${BUILD}/CMakeCache.txt" system_logging
    REGEX "^(GLOG_LIBRARY|GFLAGS_LIBRARY):FILEPATH=")
foreach(name GLOG_LIBRARY GFLAGS_LIBRARY)
    if(NOT "${system_logging}" MATCHES "(^|;)${name}:FILEPATH=[^;]*\\.so(\\.[0-9.]+)?(;|$)")
        message(FATAL_ERROR "Install the system shared ${name} development package; upstream fallback downloads are not permitted")
    endif()
endforeach()
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${BUILD}" --target waifu2x-caffe
    RESULT_VARIABLE status)
if(NOT status EQUAL 0 OR NOT EXISTS "${BUILD}/waifu2x-caffe")
    message(FATAL_ERROR "Caffe build failed")
endif()
file(GLOB caffe_libraries "${BUILD}/libcaffe/lib/libcaffe.so*")
if(NOT caffe_libraries)
    message(FATAL_ERROR "The built shared Caffe library is missing")
endif()
file(MAKE_DIRECTORY "${DESTINATION}")
file(INSTALL "${BUILD}/waifu2x-caffe" DESTINATION "${DESTINATION}" TYPE PROGRAM)
file(INSTALL ${caffe_libraries} DESTINATION "${DESTINATION}/lib" TYPE SHARED_LIBRARY)
file(INSTALL "${SOURCE}/bin/models" DESTINATION "${DESTINATION}" TYPE DIRECTORY)
file(INSTALL "${SOURCE}/LICENSE" DESTINATION "${DESTINATION}" TYPE FILE)
file(INSTALL "${SOURCE}/caffe/LICENSE" DESTINATION "${DESTINATION}" TYPE FILE RENAME "LICENSE-caffe")
file(INSTALL "${SOURCE}/rapidjson/license.txt" DESTINATION "${DESTINATION}/licenses" TYPE FILE RENAME "rapidjson.txt")
file(INSTALL "${SOURCE}/msgpack-c/COPYING" DESTINATION "${DESTINATION}/licenses" TYPE FILE RENAME "msgpack-copying.txt")
file(INSTALL "${SOURCE}/msgpack-c/LICENSE_1_0.txt" DESTINATION "${DESTINATION}/licenses" TYPE FILE RENAME "msgpack-boost.txt")
# TCLAP 1.2.2 COPYING at commit ec3ddcfe41b0544a4551a57439b6b3682fe31479.
file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/tclap-COPYING" DESTINATION "${DESTINATION}/licenses" TYPE FILE)
file(INSTALL "${SOURCE}/include/tclap/CmdLine.h" DESTINATION "${DESTINATION}/licenses" TYPE FILE RENAME "tclap-CmdLine.h")
file(INSTALL "${SOURCE}/include/tclapw/CmdLine.h" DESTINATION "${DESTINATION}/licenses" TYPE FILE RENAME "tclapw-CmdLine.h")
# The stb headers contain their own license notices.
file(INSTALL "${SOURCE}/stb/stb_image.h" "${SOURCE}/stb/stb_image_write.h"
    DESTINATION "${DESTINATION}/licenses" TYPE FILE)
