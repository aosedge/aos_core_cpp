#
# Copyright (C) 2024 Renesas Electronics Corporation.
# Copyright (C) 2024 EPAM Systems, Inc.
#
# SPDX-License-Identifier: Apache-2.0
#

# ######################################################################################################################
# Target name
# ######################################################################################################################

set(TARGET_NAME utils_test)

# ######################################################################################################################
# Sources
# ######################################################################################################################

set(SOURCES
    channel.cpp
    cleanupmanager.cpp
    cryptohelper.cpp
    exception.cpp
    exec.cpp
    filesystem.cpp
    fsplatform.cpp
    fswatcher.cpp
    grpcclientcertlistener.cpp
    grpchelper.cpp
    image.cpp
    json.cpp
    parser.cpp
    retry.cpp
    time.cpp
)

# ######################################################################################################################
# Libraries
# ######################################################################################################################

set(LIBRARIES aos::common::utils aos::common::tests::utils aos::core::common::tests::utils GTest::gmock_main)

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
)

gentlscertificates(${TARGET_PREFIX}_${TARGET_NAME} "${CMAKE_CURRENT_BINARY_DIR}/certificates")
