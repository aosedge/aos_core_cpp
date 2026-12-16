#
# Copyright (C) 2024 Renesas Electronics Corporation.
# Copyright (C) 2024 EPAM Systems, Inc.
#
# SPDX-License-Identifier: Apache-2.0
#

cmake_minimum_required(VERSION 3.23)

project("aos_core_cpp")

# ######################################################################################################################
# Options
# ######################################################################################################################

set(AOS_CORE_DIR
    "core"
    CACHE STRING "path where Aos core lib, core API and other dependencies are located"
)

option(WITH_CM "build with communication manager" ON)
option(WITH_IAM "build with iam" ON)
option(WITH_MP "build with message proxy" ON)
option(WITH_SM "build with service manager" ON)

option(WITH_AOS_INSTALL "install AosCore configs, systemd services and dependencies" OFF)

option(WITH_TEST "build with test" OFF)
option(WITH_COVERAGE "build with coverage" OFF)
option(WITH_DOC "build with documentation" OFF)

message(STATUS)
message(STATUS "${CMAKE_PROJECT_NAME} configuration:")
message(STATUS "CMAKE_BUILD_TYPE              = ${CMAKE_BUILD_TYPE}")
message(STATUS "CMAKE_INSTALL_PREFIX          = ${CMAKE_INSTALL_PREFIX}")
message(STATUS)
message(STATUS "AOS_CORE_DIR                  = ${AOS_CORE_DIR}")
message(STATUS)
message(STATUS "WITH_CM                       = ${WITH_CM}")
message(STATUS "WITH_IAM                      = ${WITH_IAM}")
message(STATUS "WITH_MP                       = ${WITH_MP}")
message(STATUS "WITH_SM                       = ${WITH_SM}")
message(STATUS)
message(STATUS "WITH_AOS_INSTALL              = ${WITH_AOS_INSTALL}")
message(STATUS)
message(STATUS "WITH_TEST                     = ${WITH_TEST}")
message(STATUS "WITH_COVERAGE                 = ${WITH_COVERAGE}")
message(STATUS "WITH_DOC                      = ${WITH_DOC}")
message(STATUS)

# ######################################################################################################################
# External project options
# ######################################################################################################################

# aos_core_api options

if(WITH_MP)
    set(WITH_AOS_PROTOCOL ON)
endif()

if(WITH_CM
   OR WITH_MP
   OR WITH_IAM
)
    set(WITH_IAM_API ON)
endif()

if(WITH_CM
   OR WITH_MP
   OR WITH_SM
)
    set(WITH_SM_API ON)
endif()

# aos_core_lib_cpp options
set(WITH_MBEDTLS OFF)
set(WITH_OPENSSL ON)

# ######################################################################################################################
# Config
# ######################################################################################################################

set(AOS_STACK_USAGE 8192)

get_filename_component(AOS_CORE_LIB_DIR ${AOS_CORE_DIR}/aos_core_lib_cpp REALPATH BASE_DIR "${CMAKE_BINARY_DIR}")
get_filename_component(AOS_CORE_API_DIR ${AOS_CORE_DIR}/aos_core_api REALPATH BASE_DIR "${CMAKE_BINARY_DIR}")

# Used to pick the right conan-generated <pkg>_<VAR>_<CONFIG> variables for the current build type.
string(TOUPPER "${CMAKE_BUILD_TYPE}" AOS_CONAN_CONFIG)

# ######################################################################################################################
# Compiler flags
# ######################################################################################################################

add_compile_options(-fPIC -Wall -Werror -Wextra -Wpedantic -Wno-format-truncation)
set(CMAKE_CXX_STANDARD 17)

# Installed apps must resolve their conan-provided shared library dependencies against the copies deployed to lib/
# next to bin/, not whatever the system (or the conan cache used at build time) happens to provide. The relative
# entry keeps the install relocatable; the absolute one is a fallback for dependencies that re-exec the process
# under a different path, which breaks plain $ORIGIN-relative resolution.
set(CMAKE_INSTALL_RPATH "$ORIGIN/../lib" "${CMAKE_INSTALL_PREFIX}/lib")

# ######################################################################################################################
# External projects
# ######################################################################################################################

include(FetchContent)
include(cmake/AosCoreRelease.cmake)

if(NOT EXISTS ${AOS_CORE_LIB_DIR})
    FetchContent_Populate(
        aos_core_lib_cpp
        GIT_REPOSITORY https://github.com/aosedge/aos_core_lib_cpp.git
        GIT_TAG ${AOS_CORE_LIB_CPP_GIT_TAG}
        SOURCE_DIR ${AOS_CORE_LIB_DIR}
    )
endif()

if(NOT EXISTS ${AOS_CORE_API_DIR})
    FetchContent_Populate(
        aos_core_api
        GIT_REPOSITORY https://github.com/aosedge/aos_core_api.git
        GIT_TAG ${AOS_CORE_API_GIT_TAG}
        SOURCE_DIR ${AOS_CORE_API_DIR}
    )
endif()

# ######################################################################################################################
# Dependencies
# ######################################################################################################################

set(VERSION_CMAKE_PATH ${AOS_CORE_LIB_DIR}/cmake)
set(CMAKE_MODULE_PATH ${PROJECT_SOURCE_DIR}/cmake ${AOS_CORE_LIB_DIR}/cmake)

if(WITH_TEST)
    find_package(GTest REQUIRED)

    include(GoogleTest)

    enable_testing()
endif()

if(WITH_COVERAGE)
    include(CodeCoverage)

    append_coverage_compiler_flags()

    set(COVERAGE_EXCLUDES "build/*" "src/*/*/tests/*" "/usr/*")
    set(GCOVR_ADDITIONAL_ARGS --gcov-ignore-parse-errors negative_hits.warn --merge-mode-functions=merge-use-line-min
                              --exclude-throw-branches
    )

    setup_target_for_coverage_lcov(
        NAME
        coverage
        EXECUTABLE
        ctest
        SONARQUBE
        LCOV_ARGS
        --ignore-errors
        mismatch,negative
    )
endif()

if(WITH_DOC)
    find_package(Doxygen)

    configure_file(${CMAKE_CURRENT_SOURCE_DIR}/doxygen.cfg ${CMAKE_CURRENT_BINARY_DIR}/doxygen.cfg @ONLY)

    add_custom_target(
        doc
        ${DOXYGEN_EXECUTABLE} ${CMAKE_CURRENT_BINARY_DIR}/doxygen.cfg
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
        COMMENT "Generating API documentation with Doxygen"
        VERBATIM
    )
endif()

# ######################################################################################################################
# Subdirectories
# ######################################################################################################################

add_subdirectory(src)

# ######################################################################################################################
# Install
# ######################################################################################################################

if(WITH_AOS_INSTALL)
    # Apps link against these at runtime, but conan only tracks them in ~/.conan2, so `make install` must copy the shared
    # artifacts out of the conan cache itself (there is no build target that owns them). crun and conmon are installed
    # from src/sm/app/CMakeLists.txt instead, since they're only relevant when the container runtime is built.

    find_package(OpenSSL REQUIRED)
    find_package(pkcs11provider REQUIRED)

    install(
        DIRECTORY ${openssl_PACKAGE_FOLDER_${AOS_CONAN_CONFIG}}/lib/
        DESTINATION lib
        PATTERN "cmake" EXCLUDE
    )

    install(FILES ${pkcs11provider_PACKAGE_FOLDER_${AOS_CONAN_CONFIG}}/pkcs11.so DESTINATION lib/ossl-modules)

    # Remove the include/ directory, which is only used for building AosCore itself and is not needed at runtime.
    install(CODE "file(REMOVE_RECURSE \"\${CMAKE_INSTALL_PREFIX}/include\")")

    # Install systemd AosCore target
    install(FILES ${PROJECT_SOURCE_DIR}/systemd/aos.target DESTINATION lib/systemd/system)
endif()
