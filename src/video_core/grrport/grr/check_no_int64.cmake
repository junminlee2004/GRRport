# SPDX-FileCopyrightText: Copyright 2026 GRRport
# SPDX-License-Identifier: GPL-2.0-or-later

# Fails when the SPIR-V in HEADER_FILE declares the Int64 or Int64Atomics capability: the
# renderer's GPUs need not have shaderInt64. The header is removed so the next build compiles the
# shader again.
file(READ ${HEADER_FILE} SPIRV)
string(REGEX REPLACE "[ \t\r\n]" "" SPIRV "${SPIRV}")
if (SPIRV MATCHES "0x00020011,0x0000000[bc],")
    file(REMOVE ${HEADER_FILE})
    message(FATAL_ERROR "${HEADER_FILE}: the shader uses 64-bit integers")
endif()
