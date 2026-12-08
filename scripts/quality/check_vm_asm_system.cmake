foreach(required IN ITEMS VPP_VM VPP_VM_IMAGE_COMMAND VPP_ROOT VPP_OUTPUT_DIR)
    if (NOT DEFINED ${required})
        message(FATAL_ERROR "VM system test missing ${required}")
    endif()
endforeach()
file(MAKE_DIRECTORY "${VPP_OUTPUT_DIR}")

set(source "${VPP_ROOT}/scripts/test/fixtures/hệ thống hợp ngữ máy ảo.vi")
set(image "${VPP_OUTPUT_DIR}/system.vmb")
execute_process(COMMAND ${VPP_VM_IMAGE_COMMAND} "${source}" -o "${image}"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 120)
if (NOT status STREQUAL "0")
    message(FATAL_ERROR "System VM fixture compilation failed: ${status}\n${output}\n${errors}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E env "PATH=" "${VPP_VM}" "${image}"
    WORKING_DIRECTORY "${VPP_OUTPUT_DIR}"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 60)
if (NOT status STREQUAL "0" OR NOT output STREQUAL "VM ASM SYSTEM OK\n")
    message(FATAL_ERROR "V++/ASM clock/sleep/entropy failed: ${status}\n${output}\n${errors}")
endif()

# The raw open failure contract is shared by standalone VM and native AOT.
set(file_image "${VPP_OUTPUT_DIR}/file-errors.vmb")
execute_process(COMMAND ${VPP_VM_IMAGE_COMMAND}
    "${VPP_ROOT}/scripts/test/kiểm tra lỗi tệp có cấu trúc.vi" -o "${file_image}"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 120)
if (NOT status STREQUAL "0")
    message(FATAL_ERROR "Structured file-error fixture compilation failed: ${status}\n${output}\n${errors}")
endif()
file(READ "${VPP_ROOT}/scripts/test/expected/kiem_tra_loi_tep_co_cau_truc.expected" file_expected)
execute_process(COMMAND "${CMAKE_COMMAND}" -E env "PATH=" "${VPP_VM}" "${file_image}"
    WORKING_DIRECTORY "${VPP_OUTPUT_DIR}"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 60)
if (NOT status STREQUAL "0" OR NOT output STREQUAL file_expected OR NOT errors STREQUAL "")
    message(FATAL_ERROR "Structured file-error VM regression: ${status}\n${output}\n${errors}")
endif()

# VM boundary errors are fatal error=2. Public V++ wrappers keep their existing exception messages.
set(invalid_cases "máy ngủ mili giây(-1)" "máy ngủ mili giây(1000)"
    "máy ngủ mili giây(1.5)" "máy ngủ mili giây(\"x\")"
    "máy nguồn ngẫu nhiên các byte(0)" "máy nguồn ngẫu nhiên các byte(257)"
    "máy nguồn ngẫu nhiên các byte(1.5)" "máy nguồn ngẫu nhiên các byte(\"x\")")
set(index 0)
foreach(expression IN LISTS invalid_cases)
    math(EXPR index "${index} + 1")
    set(invalid_source "${VPP_OUTPUT_DIR}/system-invalid-${index}.vi")
    set(invalid_image "${VPP_OUTPUT_DIR}/system-invalid-${index}.vmb")
    file(WRITE "${invalid_source}" "hàm chính() { ${expression}; in \"unexpected\"; };\n")
    execute_process(COMMAND ${VPP_VM_IMAGE_COMMAND} "${invalid_source}" -o "${invalid_image}"
        RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 60)
    if (NOT status STREQUAL "0")
        message(FATAL_ERROR "Invalid system fixture compilation ${index}: ${status}\n${output}\n${errors}")
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env "PATH=" "${VPP_VM}" "${invalid_image}"
        RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 10)
    if (status STREQUAL "0" OR NOT errors MATCHES "error=2" OR NOT output STREQUAL "")
        message(FATAL_ERROR "VM accepted invalid system argument ${expression}: ${status}\n${output}\n${errors}")
    endif()
endforeach()

set(boundary "${VPP_OUTPUT_DIR}/native-system-boundary")
if(WIN32)
    string(APPEND boundary ".exe")
endif()
if(DEFINED VPP_JIT)
    set(boundary_command "${VPP_JIT}" --raw-program "${VPP_ROOT}/scripts/test/fixtures/ranh giới hệ thống bản địa.vi")
else()
    vpp_raw_build("${VPP_ROOT}/scripts/test/fixtures/ranh giới hệ thống bản địa.vi" "${boundary}")
    set(boundary_command "${boundary}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E env "PATH=" ${boundary_command}
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 10)
if (NOT status STREQUAL "0")
    message(FATAL_ERROR "Raw system boundary bounds check failed: ${status}\n${output}\n${errors}")
endif()
message(STATUS "V++/ASM clock, realtime, sleep, entropy PASS")
