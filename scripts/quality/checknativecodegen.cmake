# The ARM64 Machine IR and Mach-O object writer execute as compiled V++.
if (NOT DEFINED VPP_EXEC OR NOT DEFINED VPP_ROOT OR NOT DEFINED VPP_TARGET OR
    NOT DEFINED VPP_OUTPUT_DIR)
    message(FATAL_ERROR "missing native codegen test arguments")
endif()
if(NOT DEFINED VPP_HOME)
    set(VPP_HOME "${VPP_ROOT}")
endif()
file(MAKE_DIRECTORY "${VPP_OUTPUT_DIR}")
set(source "${VPP_OUTPUT_DIR}/nativecodegen.vi")
set(harness "${VPP_OUTPUT_DIR}/nativecodegen")
file(WRITE "${source}" "")
foreach(part IN ITEMS
    "gói/biên dịch/bản địa/phân tích từ vựng.vi"
    "gói/biên dịch/bản địa/từ tố.vi"
    "gói/biên dịch/bản địa/phân tích cú pháp.vi"
    "gói/biên dịch/bản địa/biểu diễn trung gian.vi"
    "gói/biên dịch/bản địa/sinh mã.vi"
    "gói/biên dịch/bản địa/đối tượng.vi"
    "scripts/test/kiểm tra sinh mã bản địa.vi")
    file(READ "${VPP_ROOT}/${part}" contents)
    # Modules are concatenated below, so strip their original import clauses.
    string(REGEX REPLACE "(^|\n)[ \t]*nhập[^\n]*;[ \t]*(\n|$)" "\\1"
        contents "${contents}")
    file(APPEND "${source}" "${contents}\n")
endforeach()
file(WRITE "${VPP_OUTPUT_DIR}/native-codegen-input.vi"
    "hàm chính() { biến x = -159; x /= -3; x %= 52; x += 51; x &= 127; x |= 128; x ^= 128; x <<= 1; x >>= 1; x = ~~x; biến p = 1|2&4; x += p-1; nếu (!sai) { trả về x; }; trả về 1; };\n")
file(REMOVE "${harness}")
if (DEFINED VPP_STAGE1 AND NOT "${VPP_STAGE1}" STREQUAL "")
    if (NOT EXISTS "${VPP_STAGE1}")
        message(FATAL_ERROR "native Stage 1 compiler missing: ${VPP_STAGE1}")
    endif()
    set(compile_command "${VPP_STAGE1}" build "${source}" -o "${harness}")
else()
    set(compile_command "${VPP_EXEC}" build --target "${VPP_TARGET}"
        --emit-exe-selfhost "${source}" "${harness}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E env "VPP_HOME=${VPP_HOME}"
    ${compile_command}
    WORKING_DIRECTORY "${VPP_OUTPUT_DIR}"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 300)
if (NOT status EQUAL 0 OR NOT EXISTS "${harness}")
    message(FATAL_ERROR "native codegen test build failed: ${status}\n${output}\n${errors}")
endif()
execute_process(COMMAND "${harness}"
    WORKING_DIRECTORY "${VPP_OUTPUT_DIR}"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 45)
if (NOT status EQUAL 0 OR NOT output STREQUAL "20261017\n")
    message(FATAL_ERROR "native codegen test run failed: ${status}\n${output}\n${errors}")
endif()
set(object "${VPP_OUTPUT_DIR}/native-codegen-output.o")
if (NOT EXISTS "${object}")
    message(FATAL_ERROR "native Mach-O object not written")
endif()
file(READ "${object}" header HEX LIMIT 4)
if (NOT header STREQUAL "cffaedfe")
    message(FATAL_ERROR "native writer did not emit a Mach-O 64-bit object: ${header}")
endif()
execute_process(COMMAND /usr/bin/clang -arch arm64 "${object}"
    -o "${VPP_OUTPUT_DIR}/native-codegen-result"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 45)
if (NOT status EQUAL 0)
    message(FATAL_ERROR "native Mach-O link failed: ${status}\n${output}\n${errors}")
endif()
execute_process(COMMAND "${VPP_OUTPUT_DIR}/native-codegen-result"
    RESULT_VARIABLE status TIMEOUT 30)
if (NOT status EQUAL 52)
    message(FATAL_ERROR "native Mach-O executable should return 52, got ${status}")
endif()
message(STATUS "V++ ARM64 native codegen and Mach-O executable: PASS")
