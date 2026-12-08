# V++ guest checks replace the deleted C host harness. Negative checks require
# no network access; the UDP guest exercises token ownership, timeout, send and
# close through the real ASM boundary. A denied socket is a failure, not PASS.
include("${CMAKE_CURRENT_LIST_DIR}/check_vm_asm_socket_negative.cmake")
set(socket_image "${socket_dir}/socket-guest.vmb")
execute_process(COMMAND ${VPP_VM_IMAGE_COMMAND}
    "${VPP_ROOT}/scripts/test/fixtures/ổ cắm hợp ngữ máy ảo.vi" -o "${socket_image}"
    RESULT_VARIABLE code OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 120)
if(NOT code STREQUAL "0")
    message(FATAL_ERROR "Socket guest compile: ${code}\n${output}\n${errors}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E env "PATH=" "${VPP_VM}" "${socket_image}"
    WORKING_DIRECTORY "${socket_dir}"
    RESULT_VARIABLE code OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 120)
if(NOT code STREQUAL "0" OR NOT output STREQUAL "VM ASM SOCKET GUEST OK\n")
    message(FATAL_ERROR "Socket V++ guest mismatch: ${code}\n${output}\n${errors}")
endif()
set(timeout_source "${VPP_ROOT}/scripts/test/fixtures/ổ cắm quá thời gian chờ bản địa.vi")
set(timeout_binary "${socket_dir}/socket-timeout")
if(WIN32)
    string(APPEND timeout_binary ".exe")
endif()
if(DEFINED VPP_JIT)
    set(timeout_command "${VPP_JIT}" --raw-program "${timeout_source}")
else()
    vpp_raw_build("${timeout_source}" "${timeout_binary}")
    set(timeout_command "${timeout_binary}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E env "PATH=" ${timeout_command}
    WORKING_DIRECTORY "${socket_dir}"
    RESULT_VARIABLE code OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 30)
if(NOT code STREQUAL "0" OR NOT output STREQUAL "" OR NOT errors STREQUAL "")
    message(FATAL_ERROR "Raw blocking UDP timeout: ${code}\n${output}\n${errors}")
endif()
# The descriptor-close oracle uses POSIX close, as did the directory probe.
if(NOT WIN32)
    set(cleanup_source "${socket_dir}/native-socket-cleanup.vi")
    set(cleanup_binary "${socket_dir}/native-socket-cleanup")
    vpp_vm_core_probe_source("${cleanup_source}" "dọn dẹp ổ cắm bản địa")
    vpp_raw_probe("${cleanup_source}" "${cleanup_binary}" VPP_SOCKET_CLEANUP_COMMAND --vm-core)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env "PATH=" ${VPP_SOCKET_CLEANUP_COMMAND}
        WORKING_DIRECTORY "${socket_dir}"
        RESULT_VARIABLE code OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 30)
    if(NOT code STREQUAL "0" OR NOT output STREQUAL "" OR NOT errors STREQUAL "")
        message(FATAL_ERROR "Socket owner cleanup: ${code}\n${output}\n${errors}")
    endif()
endif()
message(STATUS "V++ socket guest: UDP send, token ownership, timeout and close PASS")
