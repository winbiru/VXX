// Native Linux ARM64 worker test using production memory/worker includes.
#include "../../ASM/linux/aot_arm64/bo_nho.inc"
#include "../../ASM/linux/aot_arm64/mapping.inc"
#include "../../ASM/linux/aot_arm64/tep.inc"
#include "../../ASM/linux/aot_arm64/thong_tin_tep.inc"
#include "../../ASM/linux/aot_arm64/duong_dan.inc"
#include "../../ASM/linux/aot_arm64/moi_truong.inc"
#include "../../ASM/linux/aot_arm64/tien_trinh.inc"
#include "../../ASM/linux/aot_arm64/worker.inc"

// Fixture byte ABI: expose one legacy byte record at slot zero. Production
// uses the V++ runtime exports, which are not linked by this machine test.
.text
.globl vpp_native_bytes_length
vpp_native_bytes_length:
    cmp w0, #128
    b.ne Lfixture_bytes_invalid
    str x30, [sp, #-16]!
    bl vpp_native_memory_current
    ldr x30, [sp], #16
    cbz x0, Lfixture_bytes_invalid
    ldr w0, [x0, #32]
    ret
.globl vpp_native_bytes_load_i32
vpp_native_bytes_load_i32:
    cmp w0, #128
    b.ne Lfixture_bytes_invalid
    cmp w1, #4
    b.hi Lfixture_bytes_invalid
    stp x19, x30, [sp, #-16]!
    mov w19, w1
    bl vpp_native_memory_current
    mov w1, w19
    ldp x19, x30, [sp], #16
    cbz x0, Lfixture_bytes_invalid
    add x0, x0, #4096
    ldr w0, [x0, w1, uxtw]
    ret
Lfixture_bytes_invalid:
    mov w0, #-1
    ret

.section .rodata
Lthu_muc_nha_khoa: .asciz "VPP_HOME"
Lchuong_trinh_duong: .asciz "/proc/self/exe"
Lclang_duong: .asciz "/usr/bin/clang"

.bss
.p2align 3
vpp_native_arena_base: .skip 8
.p2align 2
vpp_native_arena_owner_tid: .skip 4
vpp_native_arena_tls_key: .skip 8
.p2align 2
vpp_native_arena_tls_enabled: .skip 4
.p2align 2
vpp_native_arena_tls_lock: .skip 4
.p2align 3
vpp_native_worker_tls_key: .skip 8
.section .note.GNU-stack,"",@progbits
