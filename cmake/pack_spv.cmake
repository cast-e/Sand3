# cmake/pack_spv.cmake
# Packs a binary SPIR-V file into a C header with an array and length definition.
# Variables required:
#   SPV_INPUT  : Path to .spv binary input file
#   HEADER_OUT : Path to .h header output file
#   ARRAY_NAME : Variable name for array (default: simulation_spv)

if(NOT DEFINED SPV_INPUT OR NOT DEFINED HEADER_OUT)
    message(FATAL_ERROR "SPV_INPUT and HEADER_OUT must be defined")
endif()

if(NOT DEFINED ARRAY_NAME)
    set(ARRAY_NAME "simulation_spv")
endif()

find_package(Python3 QUIET COMPONENTS Interpreter)

if(Python3_FOUND AND Python3_Interpreter_FOUND)
    get_filename_component(SCRIPT_DIR "${CMAKE_CURRENT_LIST_FILE}" DIRECTORY)
    execute_process(
        COMMAND "${Python3_EXECUTABLE}" "${SCRIPT_DIR}/pack_spv.py" "${SPV_INPUT}" "${HEADER_OUT}" "${ARRAY_NAME}"
        RESULT_VARIABLE py_res
    )
    if(py_res EQUAL 0)
        return()
    endif()
endif()

find_program(XXD_BIN NAMES xxd)
if(XXD_BIN)
    execute_process(
        COMMAND "${XXD_BIN}" -i "${SPV_INPUT}"
        OUTPUT_VARIABLE xxd_out
        RESULT_VARIABLE xxd_res
    )
    if(xxd_res EQUAL 0)
        string(REGEX REPLACE "unsigned char [^=]+=" "alignas(4) unsigned char ${ARRAY_NAME}[] =" xxd_out "${xxd_out}")
        string(REGEX REPLACE "unsigned int [^=]+=" "unsigned int ${ARRAY_NAME}_len =" xxd_out "${xxd_out}")
        file(WRITE "${HEADER_OUT}" "${xxd_out}")
        return()
    endif()
endif()

# Pure CMake fallback (no external dependencies)
file(READ "${SPV_INPUT}" hex_content HEX)
string(LENGTH "${hex_content}" hex_len)
math(EXPR byte_count "${hex_len} / 2")

set(formatted_lines "")
set(line "")
set(col 0)

math(EXPR last_idx "${byte_count} - 1")
foreach(idx RANGE 0 ${last_idx})
    math(EXPR str_idx "${idx} * 2")
    string(SUBSTRING "${hex_content}" ${str_idx} 2 byte_hex)
    string(TOLOWER "${byte_hex}" byte_hex)
    if("${line}" STREQUAL "")
        set(line "0x${byte_hex}")
    else()
        string(APPEND line ", 0x${byte_hex}")
    endif()
    math(EXPR col "${col} + 1")
    if(col EQUAL 12 OR idx EQUAL last_idx)
        list(APPEND formatted_lines "  ${line}")
        set(line "")
        set(col 0)
    endif()
endforeach()

string(JOIN ",\n" body_text ${formatted_lines})
file(WRITE "${HEADER_OUT}" "alignas(4) unsigned char ${ARRAY_NAME}[] = {\n${body_text}\n};\nunsigned int ${ARRAY_NAME}_len = ${byte_count};\n")
