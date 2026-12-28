cmake_minimum_required(VERSION 3.16)

project(XPCOM
  VERSION 0.1.0
  DESCRIPTION "Minimalist, ABI-stable modern C++ XPCOM/COM core library"
  LANGUAGES CXX
)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

option(XPCOM_BUILD_SHARED "Build xpcom as a shared library" OFF)
option(XPCOM_BUILD_TESTS "Build XPCOM unit and integration tests" ${PROJECT_IS_TOP_LEVEL})
option(XPCOM_BUILD_EXAMPLES "Build XPCOM host + dynamic plugin examples" ${PROJECT_IS_TOP_LEVEL})

if(XPCOM_BUILD_SHARED)
  set(_xpcom_lib_type SHARED)
else()
  set(_xpcom_lib_type STATIC)
endif()

find_package(Threads REQUIRED)

add_library(xpcom ${_xpcom_lib_type}
  src/result.cpp
  src/buffer.cpp
  src/component_manager.cpp
  src/thread.cpp
)
add_library(xpcom::xpcom ALIAS xpcom)

target_compile_features(xpcom PUBLIC cxx_std_17)
set_target_properties(xpcom PROPERTIES
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF
  POSITION_INDEPENDENT_CODE ON
  VERSION ${PROJECT_VERSION}
  SOVERSION ${PROJECT_VERSION_MAJOR}
)

if(XPCOM_BUILD_SHARED)
  target_compile_definitions(xpcom
    PUBLIC XPCOM_SHARED_BUILD
    PRIVATE XPCOM_BUILDING_LIB
  )
endif()

target_include_directories(xpcom
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_link_libraries(xpcom
  PRIVATE
    Threads::Threads
    $<$<BOOL:${CMAKE_DL_LIBS}>:${CMAKE_DL_LIBS}>
)

if(MSVC)
  target_compile_options(xpcom PRIVATE /W4)
else()
  target_compile_options(xpcom PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Make xpcom_generate_idl() available both in-tree and via FetchContent.
set(XPCOM_IDL_GENERATOR "${CMAKE_CURRENT_SOURCE_DIR}/tools/xpidl_gen.py"
    CACHE FILEPATH "Path to xpidl_gen.py" FORCE)
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/XPCOMIdl.cmake")

# ---------------------------------------------------------------------------
# Install & find_package(XPCOM) support
# ---------------------------------------------------------------------------
set(XPCOM_INSTALL_CMAKEDIR "${CMAKE_INSTALL_LIBDIR}/cmake/XPCOM")
set(XPCOM_INSTALL_TOOLSDIR "${CMAKE_INSTALL_DATADIR}/xpcom/tools")

install(TARGETS xpcom
  EXPORT XPCOMTargets
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
)

install(DIRECTORY include/xpcom
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)

install(PROGRAMS tools/xpidl_gen.py
  DESTINATION "${XPCOM_INSTALL_TOOLSDIR}"
)

install(FILES cmake/XPCOMIdl.cmake
  DESTINATION "${XPCOM_INSTALL_CMAKEDIR}"
)

install(EXPORT XPCOMTargets
  FILE XPCOMTargets.cmake
  NAMESPACE xpcom::
  DESTINATION "${XPCOM_INSTALL_CMAKEDIR}"
)

configure_package_config_file(
  "${CMAKE_CURRENT_SOURCE_DIR}/cmake/XPCOMConfig.cmake.in"
  "${CMAKE_CURRENT_BINARY_DIR}/XPCOMConfig.cmake"
  INSTALL_DESTINATION "${XPCOM_INSTALL_CMAKEDIR}"
  PATH_VARS XPCOM_INSTALL_TOOLSDIR
)

write_basic_package_version_file(
  "${CMAKE_CURRENT_BINARY_DIR}/XPCOMConfigVersion.cmake"
  VERSION ${PROJECT_VERSION}
  COMPATIBILITY SameMajorVersion
)

install(FILES
  "${CMAKE_CURRENT_BINARY_DIR}/XPCOMConfig.cmake"
  "${CMAKE_CURRENT_BINARY_DIR}/XPCOMConfigVersion.cmake"
  DESTINATION "${XPCOM_INSTALL_CMAKEDIR}"
)

# ---------------------------------------------------------------------------
# Examples (IDL + Dynamic Plugin .so/.dll + Host)
# ---------------------------------------------------------------------------
if(XPCOM_BUILD_EXAMPLES)
  xpcom_generate_idl(
    TARGET xpcom_example_idl
    IDLS examples/idl/greeter.xpidl
  )

  add_library(greeter_plugin MODULE
    examples/plugin/greeter_plugin.cpp
  )
  target_link_libraries(greeter_plugin PRIVATE xpcom::xpcom xpcom_example_idl)
  set_target_properties(greeter_plugin PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
  )

  add_executable(xpcom_demo_host
    examples/host/main.cpp
  )
  target_link_libraries(xpcom_demo_host PRIVATE xpcom::xpcom xpcom_example_idl)
  target_compile_definitions(xpcom_demo_host PRIVATE
    XPCOM_DEMO_PLUGIN_PATH="$<TARGET_FILE:greeter_plugin>"
  )
  add_dependencies(xpcom_demo_host greeter_plugin)
endif()

# ---------------------------------------------------------------------------
# Tests (CTest, zero external test framework dependencies)
# ---------------------------------------------------------------------------
if(XPCOM_BUILD_TESTS)
  enable_testing()

  xpcom_generate_idl(
    TARGET xpcom_test_idl
    IDLS tests/test_idl.xpidl
         tests/idl/test_import.xpidl
         tests/idl/test_factory_types.xpidl
         tests/idl/test_weak_types.xpidl
  )

  # Build a test plugin module specifically for dynamic plugin loader tests.
  add_library(xpcom_test_plugin MODULE
    tests/test_plugin.cpp
  )
  target_link_libraries(xpcom_test_plugin PRIVATE xpcom::xpcom xpcom_test_idl)

  # Plugin whose load hook fails (or shuts the manager down) to test load rollback.
  add_library(xpcom_test_plugin_bad_load MODULE
    tests/test_plugin_bad_load.cpp
  )
  target_link_libraries(xpcom_test_plugin_bad_load PRIVATE xpcom::xpcom)

  function(xpcom_add_test name src)
    add_executable(${name} ${src})
    target_link_libraries(${name} PRIVATE xpcom::xpcom ${ARGN})
    if(MSVC)
      target_compile_options(${name} PRIVATE /W4)
    else()
      target_compile_options(${name} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME ${name} COMMAND ${name})
    # Several tests guard against deadlocks, so fail quickly instead of hanging.
    set_tests_properties(${name} PROPERTIES TIMEOUT 30)
  endfunction()

  xpcom_add_test(test_core tests/test_core.cpp)
  xpcom_add_test(test_weak_ref tests/test_weak_ref.cpp)
  xpcom_add_test(test_components tests/test_components.cpp xpcom_test_idl)
  target_compile_definitions(test_components PRIVATE
    XPCOM_TEST_PLUGIN_PATH="$<TARGET_FILE:xpcom_test_plugin>"
    XPCOM_TEST_BAD_LOAD_PLUGIN_PATH="$<TARGET_FILE:xpcom_test_plugin_bad_load>"
  )
  add_dependencies(test_components xpcom_test_plugin xpcom_test_plugin_bad_load)
  xpcom_add_test(test_thread tests/test_thread.cpp)
  xpcom_add_test(test_idl tests/test_idl.cpp xpcom_test_idl)
  target_sources(test_idl PRIVATE
    tests/test_idl_import.cpp
    tests/test_idl_factory_types.cpp
    tests/test_idl_weak_types.cpp
  )
endif()
