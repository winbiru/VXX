// Test the same production machine code without linking the guest runtime.
#include "aot_arm64/bo_nho.inc"
// Inject a one-shot failure only into worker identity initialization.
#define _pthread_setspecific _vpp_test_worker_setspecific
#include "aot_arm64/worker.inc"
#undef _pthread_setspecific
.text
.p2align 2
.globl _vpp_native_worker_test_fail_start
_vpp_native_worker_test_fail_start:
    adrp x9, _vpp_test_worker_fail@PAGE
    add x9, x9, _vpp_test_worker_fail@PAGEOFF
    mov w10, #1
    stlr w10, [x9]
    ret
_vpp_test_worker_setspecific:
    adrp x9, _vpp_test_worker_fail@PAGE
    add x9, x9, _vpp_test_worker_fail@PAGEOFF
    ldar w10, [x9]
    cbz w10, 1f
    stlr wzr, [x9]
    mov w0, #-1
    ret
1:  b _pthread_setspecific
.zerofill __DATA,__bss,_vpp_test_worker_fail,4,2
.zerofill __DATA,__bss,_vpp_native_arena_base,8,3
