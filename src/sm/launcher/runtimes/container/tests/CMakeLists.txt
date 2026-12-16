#
# Copyright (C) 2025 EPAM Systems, Inc.
#
# SPDX-License-Identifier: Apache-2.0
#

set(TARGET_NAME container_test)

# ######################################################################################################################
# Sources
# ######################################################################################################################

set(SOURCES
    config.cpp
    container.cpp
    crunrunner.cpp
    filesystem.cpp
    instance.cpp
    monitoring.cpp
    runner.cpp
    runtimeconfig.cpp
)

# ######################################################################################################################
# Libraries
# ######################################################################################################################

set(LIBRARIES aos::core::common::tests::utils aos::sm::runtimes::container GTest::gmock_main)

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
