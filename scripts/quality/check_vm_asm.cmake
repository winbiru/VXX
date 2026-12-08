cmake_host_system_information(RESULT vpp_host_arch QUERY OS_PLATFORM)
cmake_minimum_required(VERSION 3.20)
foreach(required IN ITEMS VPP_ROOT VPP_OUTPUT_DIR)
    if (NOT DEFINED ${required})
        message(FATAL_ERROR "VM ASM test missing ${required}")
    endif()
endforeach()
if(DEFINED VPP_JIT)
    if(NOT DEFINED VPP_VM OR NOT EXISTS "${VPP_JIT}")
        message(FATAL_ERROR "JIT VM gate requires packaged JIT and VM")
    endif()
    set(VPP_VM_IMAGE_COMMAND "${VPP_JIT}" --vm-image)
else()
    foreach(required IN ITEMS VPP_STAGE1 VPP_NATIVE_COMPILER)
        if(NOT DEFINED ${required})
            message(FATAL_ERROR "VM ASM test missing ${required}")
        endif()
    endforeach()
    set(VPP_VM_IMAGE_COMMAND "${VPP_NATIVE_COMPILER}" vm-build)
endif()
# Use the installed ASM host and package root when testing artifacts.
if(NOT DEFINED ENV{VPP_HOME})
    set(ENV{VPP_HOME} "${VPP_ROOT}")
endif()
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    set(ENV{VPP_NATIVE_ELF_LINK} "1")
endif()
file(MAKE_DIRECTORY "${VPP_OUTPUT_DIR}")
# The small Windows i32 PE bootstrap cannot link the full Win32 boundary.
if(WIN32 AND NOT DEFINED VPP_JIT)
    find_program(VPP_PYTHON NAMES python python3 REQUIRED)
    set(VPP_RAW_BUILD "${VPP_PYTHON}" "${VPP_ROOT}/scripts/quality/check_windows_full_bootstrap.py"
        --clang "$ENV{VPP_AOT_ASSEMBLER}" raw-build "${VPP_STAGE1}")
endif()
if(DEFINED VPP_VM)
    if(NOT IS_ABSOLUTE "${VPP_VM}" OR NOT EXISTS "${VPP_VM}" OR IS_DIRECTORY "${VPP_VM}")
        message(FATAL_ERROR "Prepared VM executable missing: ${VPP_VM}")
    endif()
    set(vm "${VPP_VM}")
else()
    set(vm "${VPP_OUTPUT_DIR}/vpp-vm")
    if(WIN32)
        string(APPEND vm ".exe")
        execute_process(COMMAND ${VPP_RAW_BUILD} "${VPP_ROOT}/gói/máy ảo/chính.vi" "${vm}" --vm-core
            RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 900)
    elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin" AND vpp_host_arch MATCHES "^(arm64|aarch64)$")
        execute_process(COMMAND /bin/bash "${VPP_ROOT}/scripts/macos/build-vpp-vm.sh" "${VPP_STAGE1}" "${vm}"
            RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 900)
    elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux" AND vpp_host_arch STREQUAL "x86_64")
        execute_process(COMMAND /bin/bash "${VPP_ROOT}/scripts/linux/build-vpp-vm.sh" "${VPP_STAGE1}" "${vm}"
            RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 900)
    else()
        execute_process(COMMAND "${VPP_STAGE1}" build "${VPP_ROOT}/gói/máy ảo/chính.vi" -o "${vm}"
            RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 900)
    endif()
    if (NOT status STREQUAL "0")
        message(FATAL_ERROR "VM ASM compilation failed (${status}):\n${output}\n${errors}")
    endif()
endif()
set(VPP_VM "${vm}")
function(vpp_raw_build source binary)
    if(WIN32)
        execute_process(COMMAND ${VPP_RAW_BUILD} "${source}" "${binary}" ${ARGN}
            RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 600)
    elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux" AND vpp_host_arch STREQUAL "x86_64" AND "--vm-core" IN_LIST ARGN)
        execute_process(COMMAND /bin/bash "${VPP_ROOT}/scripts/linux/build-vpp-vm.sh" "${VPP_STAGE1}" "${binary}" "${source}"
            RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 600)
    else()
        execute_process(COMMAND "${VPP_STAGE1}" build "${source}" -o "${binary}"
            RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 600)
    endif()
    if(NOT code STREQUAL "0")
        message(FATAL_ERROR "Raw VM boundary build ${source}: ${code}\n${out}\n${err}")
    endif()
endfunction()

function(vpp_raw_probe source binary command_variable)
    if(DEFINED VPP_JIT)
        set(prepared "${source}.jit.vi")
        execute_process(COMMAND "${VPP_PYTHON}" "${VPP_ROOT}/scripts/quality/prepare_raw_jit.py"
            "${source}" "${prepared}"
            RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 30)
        if(NOT code STREQUAL "0")
            message(FATAL_ERROR "Raw JIT source preparation: ${code}\n${out}\n${err}")
        endif()
        set(${command_variable} "${VPP_JIT}" --raw-program "${prepared}" PARENT_SCOPE)
    else()
        vpp_raw_build("${source}" "${binary}" ${ARGN})
        set(${command_variable} "${binary}" PARENT_SCOPE)
    endif()
endfunction()

function(vpp_vm_core_probe_source output fixture)
    file(WRITE "${output}" "")
    foreach(part IN ITEMS "bộ nhớ" "giá trị" "máy hệ thống" "thư mục máy" "tiến trình máy" "ổ cắm máy"
            "phân giải máy" "giao diện nhị phân máy chủ" "truyền tác vụ" "bộ thực thi tác vụ" "nạp chương trình" "môi trường chạy" "thực thi" "số thực tự chủ")
        file(READ "${VPP_ROOT}/gói/máy ảo/${part}.vi" contents)
        file(APPEND "${output}" "${contents}\n")
    endforeach()
    file(READ "${VPP_ROOT}/scripts/test/fixtures/${fixture}.vi" contents)
    file(APPEND "${output}" "${contents}\n")
endfunction()

if(DEFINED VPP_VM_PHASE AND NOT VPP_VM_PHASE STREQUAL "core")
    if(VPP_VM_PHASE STREQUAL "tls")
        include("${CMAKE_CURRENT_LIST_DIR}/check_vm_tls_crypto.cmake")
    elseif(VPP_VM_PHASE MATCHES "^(system|directory|process|resolver|socket|socket_negative)$")
        include("${CMAKE_CURRENT_LIST_DIR}/check_vm_asm_${VPP_VM_PHASE}.cmake")
    else()
        message(FATAL_ERROR "Unknown VM regression phase: ${VPP_VM_PHASE}")
    endif()
    return()
endif()
set(image "${VPP_OUTPUT_DIR}/runtime.vmb")
execute_process(COMMAND ${VPP_VM_IMAGE_COMMAND}
    "${VPP_ROOT}/scripts/test/fixtures/hợp ngữ máy ảo.vi" -o "${image}"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 120)
if (NOT status STREQUAL "0")
    message(FATAL_ERROR "VM image backend failed (${status}):\n${output}\n${errors}")
endif()
# No external compiler/linker can be reached while the standalone VM runs.
execute_process(COMMAND "${CMAKE_COMMAND}" -E env "PATH=" "${vm}" "${image}"
    WORKING_DIRECTORY "${VPP_OUTPUT_DIR}"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 120)
set(expected "-2147483648\n-2147483648\n-1\n3.75\n3.0\ni\n[1, 9, 3]\n16\n41\n42\n9\n25\nswitch\nngoại lệ VM\nASM VM OK\n")
if (NOT status STREQUAL "0" OR NOT output STREQUAL expected)
    message(FATAL_ERROR "VM runtime mismatch (${status}):\n${output}\n${errors}")
endif()
set(source_native_managed_buffer "bộ đệm được quản lý bản địa.vi")
set(source_native_managed_mapping "ánh xạ được quản lý bản địa.vi")
set(source_native_managed_file_mapping "ánh xạ tệp được quản lý bản địa.vi")
foreach(resource_case IN ITEMS native_managed_buffer native_managed_mapping native_managed_file_mapping)
    set(resource_dir "${VPP_OUTPUT_DIR}/${resource_case}")
    file(MAKE_DIRECTORY "${resource_dir}")
    execute_process(COMMAND ${VPP_VM_IMAGE_COMMAND}
        "${VPP_ROOT}/scripts/test/fixtures/${source_${resource_case}}" -o "${resource_dir}/test.vmb"
        RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 120)
    if(NOT status STREQUAL "0")
        message(FATAL_ERROR "Resource image ${resource_case}: ${status}\n${output}\n${errors}")
    endif()
    file(READ "${VPP_ROOT}/scripts/test/expected/${resource_case}.expected" expected)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env "PATH=" "${vm}" "${resource_dir}/test.vmb"
        WORKING_DIRECTORY "${resource_dir}"
        RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 120)
    if(NOT status STREQUAL "0" OR NOT output STREQUAL expected)
        message(FATAL_ERROR "Resource VM ${resource_case}: ${status}\n${output}\n${errors}")
    endif()
    if(resource_case STREQUAL "native_managed_file_mapping" AND EXISTS "${resource_dir}/mapping-ệ.bin")
        message(FATAL_ERROR "Resource VM file mapping left its backing file")
    endif()
endforeach()
if(NOT DEFINED VPP_VM_NM)
    find_program(VPP_VM_NM NAMES llvm-nm nm
        PATHS /usr/bin /bin "$ENV{ProgramFiles}/LLVM/bin" "C:/msys64/clang64/bin" REQUIRED)
endif()
execute_process(COMMAND "${VPP_VM_NM}" -u "${vm}" OUTPUT_VARIABLE symbols RESULT_VARIABLE status)
if (NOT status STREQUAL "0" OR symbols MATCHES "__cxa_throw|__cxa_allocate_exception|_ZSt|_ZNSt|vpp_aot_|executeVpp|linkedBytecodeRun")
    message(FATAL_ERROR "VM depends on C++ runtime/compiler symbols:\n${symbols}")
endif()
file(WRITE "${VPP_OUTPUT_DIR}/invalid.vmb" "invalid")
execute_process(COMMAND "${vm}" "${VPP_OUTPUT_DIR}/invalid.vmb"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 10)
if (status STREQUAL "0" OR NOT errors MATCHES "error=10")
    message(FATAL_ERROR "VM accepted malformed image: ${status}\n${output}\n${errors}")
endif()
file(WRITE "${VPP_OUTPUT_DIR}/gc.vi" "hàm chính() { giữ = [9]; longtext = \"x\"; lặp(j = 0; j < 16; j++) { longtext = longtext + longtext; }; i = 0; lặp(i = 0; i < 2000; i++) { rác = [i]; thêm(rác, rác); temp = longtext + \"\"; }; in giữ[0]; in i; };")
execute_process(COMMAND ${VPP_VM_IMAGE_COMMAND} "${VPP_OUTPUT_DIR}/gc.vi" -o "${VPP_OUTPUT_DIR}/gc.vmb"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 120)
if (NOT status STREQUAL "0")
    message(FATAL_ERROR "GC fixture compilation failed: ${status}\n${output}\n${errors}")
endif()
execute_process(COMMAND "${vm}" "${VPP_OUTPUT_DIR}/gc.vmb"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 180)
if (NOT status STREQUAL "0" OR NOT output STREQUAL "9\n2000\n")
    message(FATAL_ERROR "GC failed to preserve roots/reclaim cycles: ${status}\n${output}\n${errors}")
endif()
# Exercise frame retirement past the bounded pool, escape promotion and
# replacement of backing storage while guest references remain shared.
file(WRITE "${VPP_OUTPUT_DIR}/memory-lifetime.vi" [=[
hàm giữ(n, a, b, c, d) {
    nếu (n == 0) {
        biến captured = a;
        trả về hàm(x) { thêm(captured, x); trả về độ dài(captured); };
    };
    trả về giữ(n - 1, a, b, c, d);
};
hàm lỗi_sâu(n, a) {
    nếu (n == 0) { ném a; };
    trả về lỗi_sâu(n - 1, a);
};
hàm chính() {
    biến list = [0]; biến alias = list;
    biến f = giữ(80, list, 2, 3, 4);
    lặp(i = 0; i < 5000; i++) { thêm(alias, i); };
    in f(99); in list[5001];
    lặp(i = 0; i < 20; i++) {
        thử { lỗi_sâu(80, alias); } bắt lỗi(e) { nếu (e[5001] != 99) { ném "lỗi tham chiếu"; }; };
    };
    in f(100); in alias[5002];
};
]=])
execute_process(COMMAND ${VPP_VM_IMAGE_COMMAND} "${VPP_OUTPUT_DIR}/memory-lifetime.vi" -o "${VPP_OUTPUT_DIR}/memory-lifetime.vmb"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 120)
if (NOT status STREQUAL "0")
    message(FATAL_ERROR "Memory lifetime fixture compilation failed: ${status}\n${output}\n${errors}")
endif()
execute_process(COMMAND "${vm}" "${VPP_OUTPUT_DIR}/memory-lifetime.vmb"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 120)
if (NOT status STREQUAL "0" OR NOT output STREQUAL "5002\n99\n5003\n100\n")
    message(FATAL_ERROR "Memory lifetime regression: ${status}\n${output}\n${errors}")
endif()
# Public ownership, resource cleanup and zero-copy slice contracts.
set(source_kiem_tra_vong_doi "kiểm tra vòng đời.vi")
set(source_kiem_tra_so_huu_tinh "kiểm tra số hữu tính.vi")
foreach(name IN ITEMS kiem_tra_vong_doi kiem_tra_so_huu_tinh)
    set(probe "${VPP_OUTPUT_DIR}/${name}.vmb")
    execute_process(COMMAND ${VPP_VM_IMAGE_COMMAND}
        "${VPP_ROOT}/scripts/test/${source_${name}}" -o "${probe}"
        RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 180)
    if(NOT status STREQUAL "0")
        message(FATAL_ERROR "VM ownership fixture ${name}: ${status}\n${output}\n${errors}")
    endif()
    file(READ "${VPP_ROOT}/scripts/test/expected/${name}.expected" expected)
    execute_process(COMMAND "${vm}" "${probe}"
        RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 180)
    if(NOT status STREQUAL "0" OR NOT output STREQUAL expected)
        message(FATAL_ERROR "VM ownership regression ${name}: ${status}\n${output}\n${errors}")
    endif()
endforeach()
# Scoped collection and argument arena regressions on the standalone VM.
set(source_scoped_collection_runtime "môi trường thực thi bộ sưu tập theo phạm vi.vi")
set(source_scoped_args_runtime "môi trường thực thi đối số theo phạm vi.vi")
set(source_scoped_dispatch_runtime "môi trường thực thi phân phối theo phạm vi.vi")
set(source_interprocedural_escape_runtime "môi trường thực thi thoát phạm vi liên hàm.vi")
set(source_interprocedural_projection_runtime "môi trường thực thi dự đoán liên hàm.vi")
set(source_interprocedural_effect_projection_runtime "môi trường thực thi dự đoán tác động liên hàm.vi")
set(source_direct_effect_projection_runtime "môi trường thực thi dự đoán tác động trực tiếp.vi")
set(source_i32_slot_runtime "môi trường thực thi ô số nguyên.vi")
set(source_numeric_types_runtime "môi trường thực thi kiểu số.vi")
foreach(name IN ITEMS scoped_collection_runtime scoped_args_runtime scoped_dispatch_runtime interprocedural_escape_runtime interprocedural_projection_runtime interprocedural_effect_projection_runtime direct_effect_projection_runtime i32_slot_runtime numeric_types_runtime)
    set(probe "${VPP_OUTPUT_DIR}/${name}.vmb")
    execute_process(COMMAND ${VPP_VM_IMAGE_COMMAND}
        "${VPP_ROOT}/scripts/test/fixtures/${source_${name}}" -o "${probe}"
        RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 180)
    if(NOT status STREQUAL "0")
        message(FATAL_ERROR "VM scoped allocation fixture ${name}: ${status}\n${output}\n${errors}")
    endif()
    file(READ "${VPP_ROOT}/scripts/test/expected/${name}.expected" expected)
    execute_process(COMMAND "${vm}" "${probe}"
        RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 180)
    if(NOT status STREQUAL "0" OR NOT output STREQUAL expected)
        message(FATAL_ERROR "VM scoped allocation regression ${name}: ${status}\n${output}\n${errors}")
    endif()
endforeach()
# Resolve each static host name once. Exercise both direct host calls and
# aliases, so a stale/wrong StringPool cache entry changes observable output.
file(WRITE "${VPP_OUTPUT_DIR}/host-cache.vi" [=[hàm chính() {
    ds = [1];
    máy ảo thêm cuối danh sách(ds, 2);
    thêm(ds, 3);
    in máy ảo lấy độ dài(ds);
    in độ dài(ds);
    in do_dai(ds);
    in máy ảo lấy loại(ds);
    in ds;
    in máy ảo lấy độ dài("á🐱");
};
]=])
execute_process(COMMAND ${VPP_VM_IMAGE_COMMAND}
    "${VPP_OUTPUT_DIR}/host-cache.vi" -o "${VPP_OUTPUT_DIR}/host-cache.vmb"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 120)
if (NOT status STREQUAL "0")
    message(FATAL_ERROR "Host cache fixture compilation failed: ${status}\n${output}\n${errors}")
endif()
execute_process(COMMAND "${vm}" "${VPP_OUTPUT_DIR}/host-cache.vmb"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 30)
if (NOT status STREQUAL "0" OR NOT output STREQUAL "3\n3\n3\ndanh sách\n[1, 2, 3]\n2\n")
    message(FATAL_ERROR "Host cache/direct call regression: ${status}\n${output}\n${errors}")
endif()
file(WRITE "${VPP_OUTPUT_DIR}/host-cache-invalid.vi"
    "hàm chính() { thêm(12, 34); };\n")
execute_process(COMMAND ${VPP_VM_IMAGE_COMMAND}
    "${VPP_OUTPUT_DIR}/host-cache-invalid.vi" -o "${VPP_OUTPUT_DIR}/host-cache-invalid.vmb"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 120)
if (NOT status STREQUAL "0")
    message(FATAL_ERROR "Host fast-path type fixture compilation failed: ${status}\n${output}\n${errors}")
endif()
execute_process(COMMAND "${vm}" "${VPP_OUTPUT_DIR}/host-cache-invalid.vmb"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 30)
if (status STREQUAL "0" OR NOT errors MATCHES "error=2")
    message(FATAL_ERROR "Host fast-path accepted non-list append: ${status}\n${output}\n${errors}")
endif()
# A long live reference chain must survive multiple collections. This also
# catches quadratic full-heap tracing when references have large depth.
file(WRITE "${VPP_OUTPUT_DIR}/gc-deep.vi" [=[hàm chính() {
    head = [123];
    lặp(i = 0; i < 12000; i++) { head = [head]; };
    lặp(i = 0; i < 12000; i++) { head = head[0]; };
    in head[0];
};
]=])
execute_process(COMMAND ${VPP_VM_IMAGE_COMMAND} "${VPP_OUTPUT_DIR}/gc-deep.vi" -o "${VPP_OUTPUT_DIR}/gc-deep.vmb"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 120)
if (NOT status STREQUAL "0")
    message(FATAL_ERROR "Deep GC fixture compilation failed: ${status}\n${output}\n${errors}")
endif()
execute_process(COMMAND "${vm}" "${VPP_OUTPUT_DIR}/gc-deep.vmb"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 120)
if (NOT status STREQUAL "0" OR NOT output STREQUAL "123\n")
    message(FATAL_ERROR "Deep GC graph regression: ${status}\n${output}\n${errors}")
endif()
# Source files stress Unicode codepoint indexing and repeated string lengths.
# Check boundaries on both sides of the 64-codepoint sparse-index stride.
file(WRITE "${VPP_OUTPUT_DIR}/utf8-index.vi" [=[hàm chính() {
    s = "";
    lặp(i = 0; i < 150; i++) { s = s + "á🐱"; };
    in độ dài(s);
    in s[0]; in s[1]; in s[63]; in s[64]; in s[128]; in s[299];
    t = "";
    lặp(i = 0; i < 140; i++) { t = t + "A€"; };
    in độ dài(t);
    in t[0]; in t[1]; in t[127]; in t[128]; in t[279];
    ascii = "";
    lặp(i = 0; i < 200; i++) { ascii = ascii + "q"; };
    in ascii[0]; in ascii[63]; in ascii[64]; in ascii[199];
    lặp(i = 0; i < 5000; i++) { rác = [i, i]; };
    in độ dài(s); in s[299];
    in độ dài(t); in t[128]; in t[279];
    in ascii[199]; in ascii[64] == "q";
    in độ dài(""); in độ dài("a");
};
]=])
execute_process(COMMAND ${VPP_VM_IMAGE_COMMAND}
    "${VPP_OUTPUT_DIR}/utf8-index.vi" -o "${VPP_OUTPUT_DIR}/utf8-index.vmb"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 120)
if (NOT status STREQUAL "0")
    message(FATAL_ERROR "UTF-8 index fixture compilation failed: ${status}\n${output}\n${errors}")
endif()
execute_process(COMMAND "${vm}" "${VPP_OUTPUT_DIR}/utf8-index.vmb"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 120)
if (NOT status STREQUAL "0" OR NOT output STREQUAL "300\ná\n🐱\n🐱\ná\ná\n🐱\n280\nA\n€\n€\nA\n€\nq\nq\nq\nq\n300\n🐱\n280\nA\n€\nq\n1\n0\n1\n")
    message(FATAL_ERROR "UTF-8 sparse index regression: ${status}\n${output}\n${errors}")
endif()
file(WRITE "${VPP_OUTPUT_DIR}/utf8-invalid.vi" [=[hàm chính() {
    s = "";
    lặp(i = 0; i < 150; i++) { s = s + "á🐱"; };
    in s[300];
};
]=])
execute_process(COMMAND ${VPP_VM_IMAGE_COMMAND}
    "${VPP_OUTPUT_DIR}/utf8-invalid.vi" -o "${VPP_OUTPUT_DIR}/utf8-invalid.vmb"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 120)
if (NOT status STREQUAL "0")
    message(FATAL_ERROR "UTF-8 bounds fixture compilation failed: ${status}\n${output}\n${errors}")
endif()
execute_process(COMMAND "${vm}" "${VPP_OUTPUT_DIR}/utf8-invalid.vmb"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 30)
if (status STREQUAL "0" OR NOT errors MATCHES "error=4")
    message(FATAL_ERROR "VM accepted out-of-bounds UTF-8 index: ${status}\n${output}\n${errors}")
endif()
execute_process(COMMAND ${VPP_VM_IMAGE_COMMAND}
    "${VPP_ROOT}/scripts/test/fixtures/máy chủ hợp ngữ máy ảo.vi" -o "${VPP_OUTPUT_DIR}/host.vmb"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 120)
if (NOT status STREQUAL "0")
    message(FATAL_ERROR "Host fixture compilation failed: ${status}\n${output}\n${errors}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E env "PATH=" "VPP_VM_ASM_TEST=host-direct"
    "${vm}" "${VPP_OUTPUT_DIR}/host.vmb"
    WORKING_DIRECTORY "${VPP_OUTPUT_DIR}"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 180)
if (NOT status STREQUAL "0" OR NOT output STREQUAL "[0, 255, 10, 52]\n1\nhost-direct\nHOST ASM OK\n")
    message(FATAL_ERROR "Direct ASM host ABI failed: ${status}\n${output}\n${errors}")
endif()
file(WRITE "${VPP_OUTPUT_DIR}/map-index.vi" [=[hàm chính() {
    m = {"z": 9, "a": 1, "c": 3, "b": 2};
    in m["a"];
    in m["z"];
    in máy ảo băm định danh(m) == máy ảo băm định danh(m);
};
]=])
execute_process(COMMAND ${VPP_VM_IMAGE_COMMAND}
    "${VPP_OUTPUT_DIR}/map-index.vi" -o "${VPP_OUTPUT_DIR}/map-index.vmb"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 120)
if (NOT status STREQUAL "0")
    message(FATAL_ERROR "VM map fixture compilation failed: ${status}\n${output}\n${errors}")
endif()
execute_process(COMMAND "${vm}" "${VPP_OUTPUT_DIR}/map-index.vmb"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 30)
if (NOT status STREQUAL "0" OR NOT output STREQUAL "1\n9\n1\n")
    message(FATAL_ERROR "VM map/index/hash mismatch: ${status}\n${output}\n${errors}")
endif()
file(WRITE "${VPP_OUTPUT_DIR}/identity-invalid.vi"
    "hàm chính() { in máy ảo băm định danh(3); };\n")
execute_process(COMMAND ${VPP_VM_IMAGE_COMMAND}
    "${VPP_OUTPUT_DIR}/identity-invalid.vi" -o "${VPP_OUTPUT_DIR}/identity-invalid.vmb"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 120)
if (NOT status STREQUAL "0")
    message(FATAL_ERROR "VM invalid identity fixture compilation failed: ${status}\n${output}\n${errors}")
endif()
execute_process(COMMAND "${vm}" "${VPP_OUTPUT_DIR}/identity-invalid.vmb"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 30)
if (status STREQUAL "0" OR NOT errors MATCHES "error=2")
    message(FATAL_ERROR "VM accepted identity hash on scalar: ${status}\n${output}\n${errors}")
endif()
# The raw allocator test constructs the exact fragmented tail geometry
# observed during the Linux full bootstrap, without running the compiler.
set(heap_source "${VPP_OUTPUT_DIR}/native-heap-allocator.vi")
set(heap_binary "${VPP_OUTPUT_DIR}/native-heap-allocator")
if(WIN32)
    string(APPEND heap_binary ".exe")
endif()
vpp_vm_core_probe_source("${heap_source}" "cấp phát vùng nhớ động bản địa")
vpp_raw_probe("${heap_source}" "${heap_binary}" VPP_HEAP_COMMAND --vm-core)
execute_process(COMMAND "${CMAKE_COMMAND}" -E env "PATH=" ${VPP_HEAP_COMMAND}
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 30)
if (NOT status STREQUAL "0")
    message(FATAL_ERROR "VM heap allocator regression: ${status}\n${output}\n${errors}")
endif()
# Check segment growth, FIFO reuse, generation boundaries, GC and allocation rollback.
set(registry_source "${VPP_OUTPUT_DIR}/native-resource-registry.vi")
set(registry_binary "${VPP_OUTPUT_DIR}/native-resource-registry")
if(WIN32)
    string(APPEND registry_binary ".exe")
endif()
vpp_vm_core_probe_source("${registry_source}" "bộ đăng ký tài nguyên bản địa")
vpp_raw_probe("${registry_source}" "${registry_binary}" VPP_REGISTRY_COMMAND --vm-core)
execute_process(COMMAND "${CMAKE_COMMAND}" -E env "PATH=" ${VPP_REGISTRY_COMMAND}
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 30)
if(NOT status STREQUAL "0")
    message(FATAL_ERROR "VM resource registry regression: ${status}\n${output}\n${errors}")
endif()
set(source_kiem_tra_loi_opcode_nem "kiểm tra lỗi mã lệnh ném.vi")
set(source_kiem_tra_loi_opcode_host_byte "kiểm tra lỗi mã lệnh máy chủ byte.vi")
set(source_kiem_tra_loi_opcode_tien_trinh "kiểm tra lỗi mã lệnh tiến trình.vi")
function(vpp_check_exception_opcode name expected_error expected_opcode expected_name expected_description expected_hint expected_message)
    set(probe "${VPP_OUTPUT_DIR}/${name}.vmb")
    execute_process(COMMAND ${VPP_VM_IMAGE_COMMAND}
        "${VPP_ROOT}/scripts/test/${source_${name}}" -o "${probe}"
        RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 120)
    if(NOT status STREQUAL "0")
        message(FATAL_ERROR "VM exception image ${name}: ${status}\n${output}\n${errors}")
    endif()
    execute_process(COMMAND "${vm}" "${probe}"
        RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 120)
    set(expected "V++ VM ASM: error=${expected_error} opcode=${expected_opcode}\n")
    string(APPEND expected "Chẩn đoán V++: ${expected_description} [mã thao tác ghi nhận: ${expected_name}]\n")
    if(NOT expected_hint STREQUAL "")
        string(APPEND expected "Gợi ý: ${expected_hint}\n")
    endif()
    if(NOT expected_message STREQUAL "")
        string(APPEND expected "${expected_message}\n")
    endif()
    if(NOT status STREQUAL "1" OR NOT output STREQUAL "" OR NOT errors STREQUAL expected)
        message(FATAL_ERROR "VM exception opcode ${name}: ${status}\n${output}\n${errors}\nExpected: ${expected}")
    endif()
endfunction()
vpp_check_exception_opcode(kiem_tra_loi_opcode_nem 16 80 "OP_NEM" "Ngoại lệ chưa được xử lý." "Xem ngoại lệ; dùng thử/bắt lỗi khi phù hợp." "kiểm tra opcode ném")
# The standalone VM does not convert invalid bytes into guest exceptions.
vpp_check_exception_opcode(kiem_tra_loi_opcode_host_byte 2 154 "OP_VM_STRING_FROM_BYTES" "Đối số, kiểu hoặc mã tài nguyên không hợp lệ." "Kiểm tra danh sách byte và giá trị từ 0 đến 255." "")
vpp_check_exception_opcode(kiem_tra_loi_opcode_tien_trinh 2 202 "OP_VM_MACHINE_PROCESS_CLOSE" "Đối số, kiểu hoặc mã tài nguyên không hợp lệ." "Kiểm tra mã tiến trình và vòng đời tài nguyên." "")
message(STATUS "V++/ASM VM: values, control flow, closures, OOP, exceptions, GC and no C++ symbols PASS")
