#
# Copyright (C) 2025 EPAM Systems, Inc.
#
# SPDX-License-Identifier: Apache-2.0
#

set(TARGET_NAME boot_test)

# ######################################################################################################################
# Sources
# ######################################################################################################################

set(SOURCES boot.cpp config.cpp efibootcontroller.cpp efivar.cpp partitionmanager.cpp)

# ######################################################################################################################
# Libraries
# ######################################################################################################################

set(LIBRARIES aos::common::tests::utils aos::core::common::tests::utils aos::sm::runtimes::boot GTest::gmock_main)

# ######################################################################################################################
# Test properties
# ######################################################################################################################

# libefivar reads the efivarfs directory from the environment when it is loaded and only if the directory exists: the
# tests use a fake one.
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/efivarfs")

set(PROPERTIES "ENVIRONMENT" "EFIVARFS_PATH=${CMAKE_CURRENT_BINARY_DIR}/efivarfs/")

# ######################################################################################################################
# Target
# ######################################################################################################################

add_test(
    TARGET_NAME
    ${TARGET_NAME}
    LOG_MODULE
    SOURCES
    ${SOURCES}
    LIBRARIES
    ${LIBRARIES}
    PROPERTIES
    ${PROPERTIES}
)
