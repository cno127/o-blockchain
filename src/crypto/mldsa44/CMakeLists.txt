# Copyright (c) 2026 The O Blockchain Developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit/.

# ML-DSA-44 (FIPS 204) verification, C reference code. See README.md.
# The C language is enabled in src/CMakeLists.txt.

add_library(o_mldsa44 STATIC EXCLUDE_FROM_ALL
  verify.c
  ref/fips202.c
  ref/ntt.c
  ref/packing.c
  ref/poly.c
  ref/polyvec.c
  ref/reduce.c
  ref/rounding.c
  ref/symmetric-shake.c
)
target_compile_definitions(o_mldsa44 PRIVATE DILITHIUM_MODE=2)
target_include_directories(o_mldsa44 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
set_target_properties(o_mldsa44 PROPERTIES
  C_STANDARD 99
  C_STANDARD_REQUIRED ON
  POSITION_INDEPENDENT_CODE ON
)
