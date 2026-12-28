# CMake integration for the lightweight XPCOM IDL compiler (tools/xpidl_gen.py).
#
# Usage:
#   xpcom_generate_idl(
#     TARGET my_idl_headers
#     IDLS path/to/foo.xpidl path/to/bar.xpidl
#     [OUTPUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated]
#   )
#   target_link_libraries(my_app PRIVATE my_idl_headers)

find_package(Python3 COMPONENTS Interpreter REQUIRED)

if(NOT DEFINED XPCOM_IDL_GENERATOR)
  set(XPCOM_IDL_GENERATOR "${CMAKE_CURRENT_LIST_DIR}/../tools/xpidl_gen.py"
      CACHE FILEPATH "Path to xpidl_gen.py")
endif()

function(xpcom_generate_idl)
  cmake_parse_arguments(ARG "" "TARGET;OUTPUT_DIR" "IDLS" ${ARGN})

  if(NOT ARG_TARGET)
    message(FATAL_ERROR "xpcom_generate_idl: TARGET is required")
  endif()
  if(NOT ARG_IDLS)
    message(FATAL_ERROR "xpcom_generate_idl: IDLS is required")
  endif()
  if(NOT ARG_OUTPUT_DIR)
    set(ARG_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/xpcom_idl_${ARG_TARGET}")
  endif()

  set(_generated_headers "")
  foreach(_idl IN LISTS ARG_IDLS)
    get_filename_component(_abs_idl "${_idl}" ABSOLUTE)
    get_filename_component(_stem "${_idl}" NAME_WE)
    set(_out_hdr "${ARG_OUTPUT_DIR}/${_stem}.hpp")

    add_custom_command(
      OUTPUT "${_out_hdr}"
      COMMAND "${Python3_EXECUTABLE}" "${XPCOM_IDL_GENERATOR}" "${_abs_idl}" -o "${_out_hdr}"
      DEPENDS "${_abs_idl}" "${XPCOM_IDL_GENERATOR}"
      COMMENT "Generating XPCOM header ${_stem}.hpp from ${_idl}"
      VERBATIM
    )
    list(APPEND _generated_headers "${_out_hdr}")
  endforeach()

  add_custom_target("${ARG_TARGET}_codegen" DEPENDS ${_generated_headers})
  add_library("${ARG_TARGET}" INTERFACE)
  add_dependencies("${ARG_TARGET}" "${ARG_TARGET}_codegen")
  target_include_directories("${ARG_TARGET}" INTERFACE "${ARG_OUTPUT_DIR}")
  target_link_libraries("${ARG_TARGET}" INTERFACE xpcom::xpcom)
endfunction()
