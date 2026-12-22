# Smoke test for first-party CMake install rules (issue #498).
# Installs into a temporary prefix and runs ft_vox_headless from a foreign cwd.

if(NOT DEFINED BUILD_DIR)
  message(FATAL_ERROR "TestInstallSmoke.cmake requires BUILD_DIR")
endif()

set(_prefix "${BUILD_DIR}/_install_smoke_prefix")
set(_cwd "${BUILD_DIR}/_install_smoke_cwd")
file(REMOVE_RECURSE "${_prefix}" "${_cwd}")
file(MAKE_DIRECTORY "${_cwd}")

set(_install_args --install "${BUILD_DIR}" --prefix "${_prefix}" --component ft_vox)
if(BUILD_CONFIG AND NOT BUILD_CONFIG STREQUAL "")
  list(APPEND _install_args --config "${BUILD_CONFIG}")
endif()

execute_process(
  COMMAND ${CMAKE_COMMAND} ${_install_args}
  RESULT_VARIABLE _rc
)
if(NOT _rc EQUAL 0)
  file(REMOVE_RECURSE "${_prefix}" "${_cwd}")
  message(FATAL_ERROR "cmake --install failed with exit code ${_rc}")
endif()

set(_headless "${_prefix}/bin/ft_vox_headless${CMAKE_EXECUTABLE_SUFFIX}")
if(WIN32 AND NOT EXISTS "${_headless}" AND EXISTS "${_prefix}/bin/ft_vox_headless.exe")
  set(_headless "${_prefix}/bin/ft_vox_headless.exe")
endif()
if(NOT EXISTS "${_headless}")
  file(REMOVE_RECURSE "${_prefix}" "${_cwd}")
  message(FATAL_ERROR "Installed ft_vox_headless not found at ${_headless}")
endif()

execute_process(
  COMMAND "${_headless}" --seed 42 --ticks 10
  WORKING_DIRECTORY "${_cwd}"
  RESULT_VARIABLE _run_rc
)
file(REMOVE_RECURSE "${_prefix}" "${_cwd}")
if(NOT _run_rc EQUAL 0)
  message(FATAL_ERROR "Installed ft_vox_headless failed from foreign cwd with exit code ${_run_rc}")
endif()
