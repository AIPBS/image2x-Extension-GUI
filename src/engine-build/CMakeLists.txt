cmake_minimum_required(VERSION 3.16)
project(image2x_engine_build NONE)

include(ExternalProject)

# The staged tree can be installed separately without overwriting user runtimes.
set(ENGINE_STAGE "${CMAKE_BINARY_DIR}/runtime")
option(ENGINE_CUDA "Build CUDA support when the CUDA toolkit is available" OFF)
set(ENGINE_OPENCV_PREFIX "" CACHE PATH "Prefix containing include/opencv2 for Converter")
if(NOT ENGINE_OPENCV_PREFIX)
    find_path(ENGINE_OPENCV_INCLUDE opencv2/opencv.hpp PATH_SUFFIXES opencv4 REQUIRED)
    set(ENGINE_OPENCV_PREFIX "${CMAKE_BINARY_DIR}/opencv-prefix")
    file(MAKE_DIRECTORY "${ENGINE_OPENCV_PREFIX}/include")
    if(NOT EXISTS "${ENGINE_OPENCV_PREFIX}/include/opencv2")
        file(CREATE_LINK "${ENGINE_OPENCV_INCLUDE}/opencv2"
            "${ENGINE_OPENCV_PREFIX}/include/opencv2" SYMBOLIC)
    endif()
endif()

ExternalProject_Add(anime4k_source
    GIT_REPOSITORY https://github.com/TianZerL/Anime4KCPP.git
    GIT_TAG f2ad479327fea35e29fef29b66c43ce3faaa1cd4
    CMAKE_ARGS
        -DCMAKE_BUILD_TYPE=Release
        -DCMAKE_INSTALL_PREFIX=<INSTALL_DIR>
        -DCMAKE_INSTALL_RPATH=$ORIGIN
        -DBuild_CLI=ON
        -DBuild_GUI=OFF
        -DEnable_CUDA=${ENGINE_CUDA}
    INSTALL_COMMAND
        "${CMAKE_COMMAND}" --install <BINARY_DIR>
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${ENGINE_STAGE}/anime4k"
    COMMAND "${CMAKE_COMMAND}" -E copy <INSTALL_DIR>/bin/Anime4KCPP_CLI "${ENGINE_STAGE}/anime4k/Anime4KCPP_CLI"
    COMMAND "${CMAKE_COMMAND}" -E copy <INSTALL_DIR>/lib/libAnime4KCPPCore.so "${ENGINE_STAGE}/anime4k/libAnime4KCPPCore.so"
    COMMAND "${CMAKE_COMMAND}" -E copy <SOURCE_DIR>/LICENSE "${ENGINE_STAGE}/anime4k/LICENSE"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${ENGINE_STAGE}/anime4k/licenses"
    COMMAND "${CMAKE_COMMAND}" -E copy <SOURCE_DIR>/ThirdParty/include/cmdline.h "${ENGINE_STAGE}/anime4k/licenses/cmdline.h"
)
ExternalProject_Add_Step(anime4k_source pin_cmdline
    COMMAND "${CMAKE_COMMAND}" -DSOURCE_DIR=<SOURCE_DIR> -P "${CMAKE_CURRENT_SOURCE_DIR}/prepare_anime.cmake"
    DEPENDEES download
    DEPENDERS configure
)

ExternalProject_Add(converter_source
    GIT_REPOSITORY https://github.com/DeadSix27/waifu2x-converter-cpp.git
    GIT_TAG 57520b25864e648c133ea0b2f4e7e07410ddc1f4
    CMAKE_ARGS
        -DCMAKE_BUILD_TYPE=Release
        -DCMAKE_INSTALL_PREFIX=<INSTALL_DIR>
        -DCMAKE_INSTALL_RPATH=$ORIGIN
        -DOPENCV_PREFIX=${ENGINE_OPENCV_PREFIX}
        -DOpenCV_INCLUDE_DIR=${ENGINE_OPENCV_PREFIX}/include
        -DENABLE_CUDA=${ENGINE_CUDA}
        -DENABLE_TESTS=OFF
        -DENABLE_GUI=OFF
    INSTALL_COMMAND
        "${CMAKE_COMMAND}" --install <BINARY_DIR>
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${ENGINE_STAGE}/waifu2x-converter"
    COMMAND "${CMAKE_COMMAND}" -E copy <INSTALL_DIR>/bin/waifu2x-converter-cpp "${ENGINE_STAGE}/waifu2x-converter/waifu2x-converter-cpp"
    COMMAND "${CMAKE_COMMAND}" -E copy <INSTALL_DIR>/lib/libw2xc.so "${ENGINE_STAGE}/waifu2x-converter/libw2xc.so"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory <SOURCE_DIR>/models_rgb "${ENGINE_STAGE}/waifu2x-converter/models_rgb"
    COMMAND "${CMAKE_COMMAND}" -E copy <SOURCE_DIR>/LICENSE "${ENGINE_STAGE}/waifu2x-converter/LICENSE"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${ENGINE_STAGE}/waifu2x-converter/licenses"
    COMMAND "${CMAKE_COMMAND}" -E copy <SOURCE_DIR>/include/picojson_LICENSE.txt "${ENGINE_STAGE}/waifu2x-converter/licenses/picojson.txt"
    COMMAND "${CMAKE_COMMAND}" -E copy <SOURCE_DIR>/include/tclap/tclap_LICEENSE.txt "${ENGINE_STAGE}/waifu2x-converter/licenses/tclap.txt"
)
