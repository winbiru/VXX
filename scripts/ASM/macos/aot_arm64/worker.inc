// Native worker transport. Records are host-only pointers, never guest i32s.
// Layout: entry 0, context 8, OS thread 16, arena 24, state 32,
// terminal arbitration 36 (0 active, 1 cancel won, 2 completion won),
// result 40, joined 44. The registry owns the record until join.
// Entry(record, context) -> i32; trusted guest callbacks compact their result.
// record+60 = compact snapshot length (zero for an ordinary arena).
// A single registry owner must serialize join/dispose with readers.
.text
.p2align 2
.globl _vpp_native_worker_start
_vpp_native_worker_start:
    cbz x0, Lworker_start_invalid
    stp x19, x20, [sp, #-32]!
    stp x21, x30, [sp, #16]
    mov x19, x0
    mov x20, x1
    bl _vpp_native_arena_enable_threads
    cbnz w0, Lworker_start_failed
    mov x0, #0
    mov x1, #64
    mov x2, #3
    mov x3, #0x1002
    mov x4, #-1
    mov x5, #0
    bl _mmap
    cmn x0, #1
    b.eq Lworker_start_failed
    mov x21, x0
    stp x19, x20, [x21]
    add x0, x21, #16
    mov x1, #0
    adrp x2, _vpp_worker_entry_callback@PAGE
    add x2, x2, _vpp_worker_entry_callback@PAGEOFF
    mov x3, x21
    bl _pthread_create
    cbnz w0, Lworker_start_release
    mov x0, x21
    b Lworker_start_return
Lworker_start_release:
    mov x0, x21
    mov x1, #64
    bl _munmap
Lworker_start_failed:
    mov x0, #0
Lworker_start_return:
    ldp x21, x30, [sp, #16]
    ldp x19, x20, [sp], #32
    ret
Lworker_start_invalid:
    mov x0, #0
    ret

.p2align 2
_vpp_worker_entry_callback:
    stp x19, x30, [sp, #-32]!
    mov x19, x0
    bl _vpp_native_memory_base
    cbz x0, Lworker_entry_failed
    str x0, [x19, #24]
    adrp x9, _vpp_native_worker_tls_key@PAGE
    ldr x0, [x9, _vpp_native_worker_tls_key@PAGEOFF]
    mov x1, x19
    bl _pthread_setspecific
    cbnz w0, Lworker_entry_failed
#ifdef VPP_RESOURCE_TRACE_ENABLED
    mov w1, #1
    mov x2, x19
    ldr x3, [x19, #24]
    mov x4, #0
    VPP_RESOURCE_TRACE worker_entry
#endif
    ldp x9, x1, [x19]
    mov x0, x19
    blr x9
    str w0, [x19, #40]
#ifdef VPP_JIT_REGISTRY_ENABLED
    bl _vpp_native_jit_guest_end
#endif
    mov w10, #1
    b Lworker_entry_publish
Lworker_entry_failed:
    mov w10, #-1
Lworker_entry_publish:
    // Seal completion against cancellation before publishing arena/result.
    add x9, x19, #36
1:  ldaxr w11, [x9]
    cbnz w11, 2f
    mov w11, #2
    stlxr w12, w11, [x9]
    cbnz w12, 1b
    b 3f
2:  clrex
3:
#ifdef VPP_RESOURCE_TRACE_ENABLED
    // Log before publishing terminal state, while the record is still owned.
    str w10, [sp, #16]
    sxtw x4, w10
    mov w1, #1
    mov x2, x19
    ldrsw x3, [x19, #40]
    VPP_RESOURCE_TRACE worker_finish
    ldr w10, [sp, #16]
#endif
    add x9, x19, #32
    stlr w10, [x9]
    mov x0, #0
    ldp x19, x30, [sp], #32
    ret

.globl _vpp_native_worker_state
_vpp_native_worker_state:
    add x9, x0, #32
    ldar w0, [x9]
    ret

.globl _vpp_native_worker_request_cancel
_vpp_native_worker_request_cancel:
#ifdef VPP_RESOURCE_TRACE_ENABLED
    stp x19, x30, [sp, #-32]!
    mov x19, x0
#endif
    add x9, x0, #36
1:  ldaxr w10, [x9]
    cbnz w10, 2f
    mov w10, #1
    stlxr w11, w10, [x9]
    cbnz w11, 1b
    mov w0, #1
    b Lworker_cancel_return
2:  clrex
    mov w0, #0
Lworker_cancel_return:
#ifdef VPP_RESOURCE_TRACE_ENABLED
    str w0, [sp, #16]
    mov w4, w0
    mov w1, #3
    mov x2, x19
    mov x3, #0
    VPP_RESOURCE_TRACE worker_cancel
    ldr w0, [sp, #16]
    ldp x19, x30, [sp], #32
#endif
    ret

.globl _vpp_native_worker_cancelled
_vpp_native_worker_cancelled:
    add x9, x0, #36
    ldar w0, [x9]
    cmp w0, #1
    cset w0, eq
    ret

// Join once, by registry owner. Do not release the arena if joining fails.
.globl _vpp_native_worker_join
_vpp_native_worker_join:
    stp x19, x30, [sp, #-32]!
    mov x19, x0
    ldr w9, [x19, #44]
    cbnz w9, Lworker_join_done
    ldr x0, [x19, #16]
    mov x1, #0
    bl _pthread_join
    cbnz w0, Lworker_join_return
    mov w9, #1
    str w9, [x19, #44]
Lworker_join_done:
    mov w0, #0
Lworker_join_return:
#ifdef VPP_RESOURCE_TRACE_ENABLED
    str w0, [sp, #16]
    sxtw x4, w0
    mov w1, #0
    mov x2, x19
    mov x3, #0
    VPP_RESOURCE_TRACE worker_join
    ldr w0, [sp, #16]
#endif
    ldp x19, x30, [sp], #32
    ret

// Caller holds record lifetime; read only after completion (acquire).
// Returns 0 on success and writes a 32-bit arena word to host output.
.globl _vpp_native_worker_read_i32
_vpp_native_worker_read_i32:
    add x9, x0, #32
    ldar w10, [x9]
    cmp w10, #1
    b.ne Lworker_read_failed
    mov w10, #0x13fc
    movk w10, #0x1010, lsl #16
    cmp w1, w10
    b.hi Lworker_read_failed
    cbz x2, Lworker_read_failed
    ldr x9, [x0, #24]
    cbz x9, Lworker_read_failed
    ldr w10, [x0, #60]
    cbz w10, 1f
    ldr w11, [x0, #40]
    cmp w11, #0
    cneg w11, w11, lt
    subs w1, w1, w11
    b.lo Lworker_read_failed
    sub w10, w10, #4
    cmp w1, w10
    b.hi Lworker_read_failed
1:  ldr w10, [x9, w1, uxtw]
    str w10, [x2]
    mov w0, #0
    ret
Lworker_read_failed:
    mov w0, #-1
    ret

.globl _vpp_native_worker_result
_vpp_native_worker_result:
    add x9, x0, #32
    ldar w10, [x9]
    cmp w10, #1
    b.ne Lworker_read_failed
    cbz x1, Lworker_read_failed
    ldr w10, [x0, #40]
    str w10, [x1]
    mov w0, #0
    ret

.globl _vpp_native_worker_dispose
_vpp_native_worker_dispose:
    stp x19, x30, [sp, #-32]!
    mov x19, x0
    ldr w9, [x19, #44]
    cbz w9, Lworker_dispose_failed
    ldr x0, [x19, #24]
    cbz x0, Lworker_dispose_record
    ldr w1, [x19, #60]
    cbnz w1, 1f
    mov x1, #0x1400
    movk x1, #0x1010, lsl #16
1:  bl _munmap
    cbnz w0, Lworker_dispose_return
    str xzr, [x19, #24]
Lworker_dispose_record:
    mov x0, x19
    mov x1, #64
    bl _munmap
    b Lworker_dispose_return
Lworker_dispose_failed:
    mov w0, #-1
Lworker_dispose_return:
#ifdef VPP_RESOURCE_TRACE_ENABLED
    str w0, [sp, #16]
    sxtw x4, w0
    mov w1, #0
    mov x2, x19
    mov x3, #0
    VPP_RESOURCE_TRACE worker_dispose
    ldr w0, [sp, #16]
#endif
    ldp x19, x30, [sp], #32
    ret

// Called only after a trusted guest entry returns, before terminal publication.
// Keep the original signed result offset for the guest ABI, but replace the
// private arena with a compact immutable packet. Raw callbacks never call this.
// On allocation or unmap failure, retain the original arena for disposal.
.globl _vpp_native_worker_compact_result
_vpp_native_worker_compact_result:
    stp x19, x20, [sp, #-64]!
    stp x21, x22, [sp, #16]
    stp x23, x24, [sp, #32]
    str x30, [sp, #48]
    mov x19, x0
    mov w20, w1
    ldr x21, [x19, #24]
    cbz x21, Lworker_compact_return
    mov x22, #0
    mov w23, #0
    cmn w20, #1
    b.eq Lworker_compact_release
    cmp w20, #0
    cneg w24, w20, lt
    mov w9, #16
    movk w9, #128, lsl #16 // 8388624
    cmp w24, w9
    b.lo Lworker_compact_return
    mov w9, #0x0df0
    movk w9, #0x727, lsl #16 // 120000000 - 16
    cmp w24, w9
    b.hi Lworker_compact_return
    add x24, x21, w24, uxtw
    ldp w9, w23, [x24]
    mov w10, #0x5001
    movk w10, #0x5750, lsl #16 // snapshot magic
    cmp w9, w10
    b.ne Lworker_compact_return
    cmp w23, #16
    b.lo Lworker_compact_return
    mov w9, #0x05c0
    movk w9, #0x1d9, lsl #16
    cmp w23, w9
    b.hi Lworker_compact_return
    sub x9, x24, x21
    add x9, x9, w23, uxtw
    mov w10, #0x0e00
    movk w10, #0x727, lsl #16
    cmp x9, x10
    b.hi Lworker_compact_return
    mov x0, #0
    mov w1, w23
    mov x2, #3
    mov x3, #0x1002
    mov x4, #-1
    mov x5, #0
    bl _mmap
    cmn x0, #1
    b.eq Lworker_compact_return
    mov x22, x0
    mov x1, x24
    mov w2, w23
    bl _memcpy
Lworker_compact_release:
#ifdef VPP_JIT_REGISTRY_ENABLED
    bl _vpp_native_jit_guest_end
#endif
    adrp x9, _vpp_native_arena_tls_key@PAGE
    ldr x0, [x9, _vpp_native_arena_tls_key@PAGEOFF]
    mov x1, #0
    bl _pthread_setspecific
    cbnz w0, Lworker_compact_fallback
    mov x0, x21
    mov x1, #0x1400
    movk x1, #0x1010, lsl #16
    bl _munmap
    cbnz w0, Lworker_compact_restore_arena
    str x22, [x19, #24]
    str w23, [x19, #60]
    b Lworker_compact_return
Lworker_compact_restore_arena:
    // Unmap failed: the record still owns the original arena.
    adrp x9, _vpp_native_arena_tls_key@PAGE
    ldr x0, [x9, _vpp_native_arena_tls_key@PAGEOFF]
    mov x1, x21
    bl _pthread_setspecific
    cbz w0, Lworker_compact_fallback
    mov w20, #-1
Lworker_compact_fallback:
    cbz x22, Lworker_compact_return
    mov x0, x22
    mov w1, w23
    bl _munmap
Lworker_compact_return:
#ifdef VPP_RESOURCE_TRACE_ENABLED
    mov w1, #1
    mov x2, x19
    ldr w3, [x19, #60]
    sxtw x4, w20
    VPP_RESOURCE_TRACE worker_compact
#endif
    mov w0, w20
    ldr x30, [sp, #48]
    ldp x23, x24, [sp, #32]
    ldp x21, x22, [sp, #16]
    ldp x19, x20, [sp], #64
    ret

// Mach-O helper entry points have named symbols so dead_strip preserves
// cross-function branches and their relocations.
// Root-owned registry. Handle bits 0..19 are a one-based slot, 20..27 generation.
// Released slots enter a FIFO; generation 255 retires the slot.
// record+48 = handle, record+52 = dependency handle (both under registry lock).
// Shutdown joins active workers outside the lock. Terminal reaping joins
// under the lock only after the callback has returned and published its state.
.zerofill __DATA,__bss,_vpp_worker_registry_lock,4,2
.zerofill __DATA,__bss,_vpp_worker_registry_count,4,2
.zerofill __DATA,__bss,_vpp_worker_registry_root_wait,4,2
.zerofill __DATA,__bss,_vpp_worker_registry_free_head,4,2
.zerofill __DATA,__bss,_vpp_worker_registry_free_tail,4,2
.zerofill __DATA,__bss,_vpp_worker_registry_closing,4,2
.zerofill __DATA,__bss,_vpp_worker_registry_slots,8,3
.text
.p2align 2
_vpp_worker_registry_lock_internal:
    adrp x9, _vpp_worker_registry_lock@PAGE
    add x9, x9, _vpp_worker_registry_lock@PAGEOFF
1:  ldaxr w10, [x9]
    cbnz w10, 1b
    mov w10, #1
    stxr w11, w10, [x9]
    cbnz w11, 1b
    ret
_vpp_worker_registry_unlock_internal:
    adrp x9, _vpp_worker_registry_lock@PAGE
    add x9, x9, _vpp_worker_registry_lock@PAGEOFF
    stlr wzr, [x9]
    ret

// Segments contain a next pointer and 64 32-byte slots.
// Slot: record pointer 0, generation 8, FIFO next index 12, waiter count 16.
// w0 = zero-based index, w1 = allow growth (only while locked).
// Returns the address of the slot, or null. Only the next segment can grow.
_vpp_worker_registry_slot_internal:
    adrp x9, _vpp_worker_registry_slots@PAGE
    add x9, x9, _vpp_worker_registry_slots@PAGEOFF
1:  ldr x10, [x9]
    cbz x10, 2f
    cmp w0, #64
    b.lo 3f
    sub w0, w0, #64
    mov x9, x10
    b 1b
2:  cbz w1, 4f
    cmp w0, #64
    b.hs 4f
    stp x19, x20, [sp, #-32]!
    str x30, [sp, #16]
    mov w19, w0
    mov x20, x9
    mov x0, #0
    mov x1, #2056
    mov x2, #3
    mov x3, #0x1002
    mov x4, #-1
    mov x5, #0
    bl _mmap
    cmn x0, #1
    b.eq 5f
    str x0, [x20]
    mov x10, x0
    mov w0, w19
    ldr x30, [sp, #16]
    ldp x19, x20, [sp], #32
3:  add x10, x10, #8
    lsl w0, w0, #5
    add x0, x10, w0, uxtw
    ret
5:  ldr x30, [sp, #16]
    ldp x19, x20, [sp], #32
4:  mov x0, #0
    ret

// Called with the registry lock after every record has been disposed.
_vpp_worker_registry_free_segments_internal:
    stp x19, x20, [sp, #-32]!
    str x30, [sp, #16]
    adrp x9, _vpp_worker_registry_slots@PAGE
    add x9, x9, _vpp_worker_registry_slots@PAGEOFF
    ldr x19, [x9]
    str xzr, [x9]
1:  cbz x19, 2f
    ldr x20, [x19]
    mov x0, x19
    mov x1, #2056
    bl _munmap
    mov x19, x20
    b 1b
2:  ldr x30, [sp, #16]
    ldp x19, x20, [sp], #32
    ret

// Locked lookup of a live generation. Returns a slot or null.
_vpp_worker_registry_handle_slot_internal:
    cmp w0, #1
    b.lt 1f
    tst w0, #0xf0000000
    b.ne 1f
    and w10, w0, #0xfffff
    cbz w10, 1f
    adrp x9, _vpp_worker_registry_count@PAGE
    add x9, x9, _vpp_worker_registry_count@PAGEOFF
    ldr w9, [x9]
    cmp w10, w9
    b.hi 1f
    stp x19, x30, [sp, #-16]!
    mov w19, w0
    sub w0, w10, #1
    mov w1, #0
    bl _vpp_worker_registry_slot_internal
    cbz x0, 2f
    ldr w9, [x0, #8]
    cmp w9, w19, lsr #20
    b.ne 3f
    ldr x9, [x0]
    cbnz x9, 2f
3:  mov x0, #0
2:  ldp x19, x30, [sp], #16
    ret
1:  mov x0, #0
    ret

_vpp_worker_registry_find_internal:
    stp x29, x30, [sp, #-16]!
    bl _vpp_worker_registry_handle_slot_internal
    cbz x0, 1f
    ldr x0, [x0]
1:  ldp x29, x30, [sp], #16
    ret

.globl _vpp_native_worker_registry_start
_vpp_native_worker_registry_start:
    mov w2, #0
    b Lworker_registry_start_enter
// Internal snapshot spawn retains the registry lock until readiness.
_vpp_worker_registry_start_copy_locked_internal:
    mov w2, #1
Lworker_registry_start_enter:
    stp x19, x20, [sp, #-64]!
    stp x21, x22, [sp, #16]
    str x30, [sp, #32]
    str w2, [sp, #48]
    mov x19, x0
    mov x20, x1
    bl _vpp_worker_registry_lock_internal
    adrp x9, _vpp_worker_registry_closing@PAGE
    ldr w9, [x9, _vpp_worker_registry_closing@PAGEOFF]
    cbnz w9, Lworker_registry_start_fail
    adrp x21, _vpp_worker_registry_count@PAGE
    add x21, x21, _vpp_worker_registry_count@PAGEOFF
    adrp x9, _vpp_worker_registry_free_head@PAGE
    add x9, x9, _vpp_worker_registry_free_head@PAGEOFF
    ldr w22, [x9]
    cbnz w22, Lworker_registry_start_reuse
    ldr w22, [x21]
    mov w9, #0xfffff
    cmp w22, w9
    b.hs Lworker_registry_start_fail
    add w22, w22, #1
    sub w0, w22, #1
    mov w1, #1
    b Lworker_registry_start_slot
Lworker_registry_start_reuse:
    sub w0, w22, #1
    mov w1, #0
Lworker_registry_start_slot:
    bl _vpp_worker_registry_slot_internal
    cbz x0, Lworker_registry_start_fail
    str x0, [sp, #40]
    mov x0, x19
    mov x1, x20
    bl _vpp_native_worker_start
    cbz x0, Lworker_registry_start_fail
    ldr x10, [sp, #40]
    str x0, [x10]
    adrp x9, _vpp_worker_registry_free_head@PAGE
    add x9, x9, _vpp_worker_registry_free_head@PAGEOFF
    ldr w11, [x9]
    cbz w11, Lworker_registry_start_fresh
    ldr w11, [x10, #12]
    str w11, [x9]
    str wzr, [x10, #12]
    cbnz w11, Lworker_registry_start_publish
    adrp x9, _vpp_worker_registry_free_tail@PAGE
    add x9, x9, _vpp_worker_registry_free_tail@PAGEOFF
    str wzr, [x9]
    b Lworker_registry_start_publish
Lworker_registry_start_fresh:
    str w22, [x21]
Lworker_registry_start_publish:
    ldr w9, [x10, #8]
    orr w22, w22, w9, lsl #20
    str w22, [x0, #48]
    b Lworker_registry_start_done
Lworker_registry_start_fail:
    mov w22, #-1
Lworker_registry_start_done:
    cmp w22, #0
    b.le Lworker_registry_start_unlock
    ldr w9, [sp, #48]
    cbnz w9, Lworker_registry_start_return
Lworker_registry_start_unlock:
    bl _vpp_worker_registry_unlock_internal
Lworker_registry_start_return:
    mov w0, w22
    ldr x30, [sp, #32]
    ldp x21, x22, [sp, #16]
    ldp x19, x20, [sp], #64
    ret

.globl _vpp_native_worker_registry_record
_vpp_native_worker_registry_record:
    stp x19, x30, [sp, #-16]!
    bl _vpp_worker_registry_lock_internal
    bl _vpp_worker_registry_find_internal
    mov x19, x0
    bl _vpp_worker_registry_unlock_internal
    mov x0, x19
    ldp x19, x30, [sp], #16
    ret

// The callback may run before registry_start publishes record+48.
.globl _vpp_native_worker_registry_self
_vpp_native_worker_registry_self:
    stp x19, x30, [sp, #-16]!
    mov x19, x0
    bl _vpp_worker_registry_lock_internal
    ldr w19, [x19, #48]
    bl _vpp_worker_registry_unlock_internal
    mov w0, w19
    ldp x19, x30, [sp], #16
    ret

// Returns 0 on success, -1 invalid handle, -2 self/cyclic/already waiting.
// Root tracks its wait target too, but cannot be part of a dependency cycle.
.globl _vpp_native_worker_registry_wait_begin
_vpp_native_worker_registry_wait_begin:
    stp x19, x20, [sp, #-48]!
    stp x21, x22, [sp, #16]
    str x30, [sp, #32]
    mov w19, w0
    mov w20, w1
    bl _vpp_worker_registry_lock_internal
    mov w0, w20
    bl _vpp_worker_registry_find_internal
    cbz x0, Lworker_registry_wait_invalid
    mov x21, x0
    cbnz w19, Lworker_registry_wait_check_self
    adrp x9, _vpp_worker_registry_root_wait@PAGE
    add x9, x9, _vpp_worker_registry_root_wait@PAGEOFF
    ldr w10, [x9]
    cbnz w10, Lworker_registry_wait_cycle
    str w20, [x9]
    b Lworker_registry_wait_ok
Lworker_registry_wait_check_self:
    cmp w19, w20
    b.eq Lworker_registry_wait_cycle
    mov w0, w19
    bl _vpp_worker_registry_find_internal
    cbz x0, Lworker_registry_wait_invalid
    mov x22, x0
    ldr w9, [x22, #52]
    cbnz w9, Lworker_registry_wait_cycle
Lworker_registry_wait_walk:
    ldr w0, [x21, #52]
    cbz w0, Lworker_registry_wait_commit
    cmp w0, w19
    b.eq Lworker_registry_wait_cycle
    bl _vpp_worker_registry_find_internal
    cbz x0, Lworker_registry_wait_invalid
    mov x21, x0
    b Lworker_registry_wait_walk
Lworker_registry_wait_commit:
    str w20, [x22, #52]
Lworker_registry_wait_ok:
    mov w0, w20
    bl _vpp_worker_registry_handle_slot_internal
    ldr w9, [x0, #16]
    add w9, w9, #1
    str w9, [x0, #16]
    mov w19, #0
    b Lworker_registry_wait_return
Lworker_registry_wait_invalid:
    mov w19, #-1
    b Lworker_registry_wait_return
Lworker_registry_wait_cycle:
    mov w19, #-2
Lworker_registry_wait_return:
    bl _vpp_worker_registry_unlock_internal
    mov w0, w19
    ldr x30, [sp, #32]
    ldp x21, x22, [sp, #16]
    ldp x19, x20, [sp], #48
    ret

.globl _vpp_native_worker_registry_wait_end
_vpp_native_worker_registry_wait_end:
    stp x19, x30, [sp, #-16]!
    bl _vpp_worker_registry_lock_internal
    cbnz w0, 1f
    adrp x9, _vpp_worker_registry_root_wait@PAGE
    add x9, x9, _vpp_worker_registry_root_wait@PAGEOFF
    ldr w0, [x9]
    str wzr, [x9]
    b Lworker_registry_wait_unpin
1:  bl _vpp_worker_registry_find_internal
    cbz x0, 2f
    ldr w9, [x0, #52]
    str wzr, [x0, #52]
    mov w0, w9
Lworker_registry_wait_unpin:
    bl _vpp_worker_registry_handle_slot_internal
    cbz x0, 2f
    ldr w9, [x0, #16]
    sub w9, w9, #1
    str w9, [x0, #16]
2:  bl _vpp_worker_registry_unlock_internal
    ldp x19, x30, [sp], #16
    ret

// Release a terminal worker only when no registered waiter owns its snapshot.
// 0 released, -1 stale/invalid, -2 busy, -3 OS cleanup failed.
.globl _vpp_native_worker_registry_release
_vpp_native_worker_registry_release:
    stp x19, x30, [sp, #-16]!
    mov w19, w0
    bl _vpp_worker_registry_lock_internal
    mov w0, w19
    bl _vpp_worker_registry_release_locked_internal
    mov w19, w0
    bl _vpp_worker_registry_unlock_internal
    mov w0, w19
    ldp x19, x30, [sp], #16
    ret

// Caller holds the registry lock, including failed snapshot startup.
_vpp_worker_registry_release_locked_internal:
    stp x19, x20, [sp, #-48]!
    stp x21, x22, [sp, #16]
    str x30, [sp, #32]
    mov w21, w0
    adrp x9, _vpp_worker_registry_closing@PAGE
    add x9, x9, _vpp_worker_registry_closing@PAGEOFF
    ldr w9, [x9]
    cbnz w9, Lworker_registry_release_busy
    mov w0, w21
    bl _vpp_worker_registry_handle_slot_internal
    cbz x0, Lworker_registry_release_invalid
    mov x19, x0
    ldr w9, [x19, #16]
    cbnz w9, Lworker_registry_release_busy
    ldr x20, [x19]
    mov x0, x20
    bl _vpp_native_worker_state
    cbz w0, Lworker_registry_release_busy
    mov x0, x20
    bl _vpp_native_worker_join
    cbnz w0, Lworker_registry_release_failed
    // A terminal worker cannot finish an abandoned outgoing wait.
    ldr w0, [x20, #52]
    str wzr, [x20, #52]
    bl _vpp_worker_registry_handle_slot_internal
    cbz x0, 1f
    ldr w9, [x0, #16]
    sub w9, w9, #1
    str w9, [x0, #16]
1:  mov x0, x20
    bl _vpp_native_worker_dispose
    cbnz w0, Lworker_registry_release_failed
    str xzr, [x19]
    ldr w9, [x19, #8]
    cmp w9, #255
    b.eq Lworker_registry_release_ok
    add w9, w9, #1
    str w9, [x19, #8]
    str wzr, [x19, #12]
    and w21, w21, #0xfffff
    adrp x9, _vpp_worker_registry_free_tail@PAGE
    add x9, x9, _vpp_worker_registry_free_tail@PAGEOFF
    ldr w0, [x9]
    cbz w0, Lworker_registry_release_first
    sub w0, w0, #1
    mov w1, #0
    bl _vpp_worker_registry_slot_internal
    str w21, [x0, #12]
    b Lworker_registry_release_tail
Lworker_registry_release_first:
    adrp x9, _vpp_worker_registry_free_head@PAGE
    add x9, x9, _vpp_worker_registry_free_head@PAGEOFF
    str w21, [x9]
Lworker_registry_release_tail:
    adrp x9, _vpp_worker_registry_free_tail@PAGE
    add x9, x9, _vpp_worker_registry_free_tail@PAGEOFF
    str w21, [x9]
Lworker_registry_release_ok:
    mov w22, #0
    b Lworker_registry_release_return
Lworker_registry_release_invalid:
    mov w22, #-1
    b Lworker_registry_release_return
Lworker_registry_release_busy:
    mov w22, #-2
    b Lworker_registry_release_return
Lworker_registry_release_failed:
    mov w22, #-3
Lworker_registry_release_return:
    mov w0, w22
    ldr x30, [sp, #32]
    ldp x21, x22, [sp, #16]
    ldp x19, x20, [sp], #48
    ret

// Only the root calls shutdown. Closing prevents nested spawns from racing
// with teardown. If join fails, retain all records for a possible retry.
.globl _vpp_native_worker_registry_shutdown
_vpp_native_worker_registry_shutdown:
    stp x19, x20, [sp, #-48]!
    stp x21, x22, [sp, #16]
    str x30, [sp, #32]
    bl _vpp_worker_registry_lock_internal
    adrp x9, _vpp_worker_registry_closing@PAGE
    mov w10, #1
    str w10, [x9, _vpp_worker_registry_closing@PAGEOFF]
    adrp x9, _vpp_worker_registry_count@PAGE
    ldr w19, [x9, _vpp_worker_registry_count@PAGEOFF]
    mov w21, #0
Lworker_registry_shutdown_cancel:
    cmp w21, w19
    b.ge Lworker_registry_shutdown_unlock
    mov w0, w21
    mov w1, #0
    bl _vpp_worker_registry_slot_internal
    cbz x0, 1f
    mov x20, x0
    ldr x0, [x20]
    cbz x0, 1f
    bl _vpp_native_worker_request_cancel
1:  add w21, w21, #1
    b Lworker_registry_shutdown_cancel
Lworker_registry_shutdown_unlock:
    bl _vpp_worker_registry_unlock_internal
    mov w21, #0
Lworker_registry_shutdown_join:
    cmp w21, w19
    b.ge Lworker_registry_shutdown_dispose_begin
    mov w0, w21
    mov w1, #0
    bl _vpp_worker_registry_slot_internal
    cbz x0, 1f
    mov x20, x0
    ldr x0, [x20]
    cbz x0, 1f
    bl _vpp_native_worker_join
    cbnz w0, Lworker_registry_shutdown_fail
1:  add w21, w21, #1
    b Lworker_registry_shutdown_join
Lworker_registry_shutdown_dispose_begin:
    bl _vpp_worker_registry_lock_internal
    mov w21, #0
Lworker_registry_shutdown_dispose:
    cmp w21, w19
    b.ge Lworker_registry_shutdown_done
    mov w0, w21
    mov w1, #0
    bl _vpp_worker_registry_slot_internal
    cbz x0, 1f
    mov x20, x0
    ldr x0, [x20]
    cbz x0, 1f
    bl _vpp_native_worker_dispose
    cbnz w0, Lworker_registry_shutdown_dispose_fail
    str xzr, [x20]
1:  add w21, w21, #1
    b Lworker_registry_shutdown_dispose
Lworker_registry_shutdown_done:
    adrp x9, _vpp_worker_registry_root_wait@PAGE
    add x9, x9, _vpp_worker_registry_root_wait@PAGEOFF
    str wzr, [x9]
    adrp x9, _vpp_worker_registry_free_head@PAGE
    add x9, x9, _vpp_worker_registry_free_head@PAGEOFF
    str wzr, [x9]
    adrp x9, _vpp_worker_registry_free_tail@PAGE
    add x9, x9, _vpp_worker_registry_free_tail@PAGEOFF
    str wzr, [x9]
    bl _vpp_worker_registry_free_segments_internal
    adrp x9, _vpp_worker_registry_count@PAGE
    str wzr, [x9, _vpp_worker_registry_count@PAGEOFF]
    adrp x9, _vpp_worker_service_entry@PAGE
    str xzr, [x9, _vpp_worker_service_entry@PAGEOFF]
    bl _vpp_worker_registry_unlock_internal
    mov w0, #0
    b Lworker_registry_shutdown_return
Lworker_registry_shutdown_dispose_fail:
    bl _vpp_worker_registry_unlock_internal
Lworker_registry_shutdown_fail:
    mov w0, #-1
Lworker_registry_shutdown_return:
    ldr x30, [sp, #32]
    ldp x21, x22, [sp, #16]
    ldp x19, x20, [sp], #48
    ret

// A new root may open the empty registry after the previous root shut down.
.globl _vpp_native_worker_registry_open
_vpp_native_worker_registry_open:
    stp x19, x30, [sp, #-16]!
    bl _vpp_worker_registry_lock_internal
    adrp x9, _vpp_worker_registry_count@PAGE
    ldr w19, [x9, _vpp_worker_registry_count@PAGEOFF]
    cbnz w19, 1f
    adrp x9, _vpp_worker_registry_closing@PAGE
    str wzr, [x9, _vpp_worker_registry_closing@PAGEOFF]
    b 2f
1:  mov w19, #-1
2:  bl _vpp_worker_registry_unlock_internal
    mov w0, w19
    ldp x19, x30, [sp], #16
    ret

// Snapshot transport. start_copy(entry, source, length, destination) takes
// arena offsets, not guest pointers. The spawning thread stays suspended until
// the input bytes have been copied. The callback gets the destination offset.
// The temporary packet is on the caller's stack and is never used after the
// release publication at record+56. It is safe even if the child finishes first.
.globl _vpp_native_worker_registry_start_copy
_vpp_native_worker_registry_start_copy:
    cbz x0, Lworker_copy_invalid
    mov w9, #0x1400
    movk w9, #0x1010, lsl #16
    cmp w2, w9
    b.hi Lworker_copy_invalid
    sub w9, w9, w2
    cmp w1, w9
    b.hi Lworker_copy_invalid
    cmp w3, w9
    b.hi Lworker_copy_invalid
    stp x19, x20, [sp, #-80]!
    stp x21, x22, [sp, #16]
    str x30, [sp, #32]
    // packet: callback, source native pointer, length, destination offset.
    str x0, [sp, #48]
    str w2, [sp, #64]
    str w3, [sp, #68]
    mov w20, w1
    bl _vpp_native_memory_base
    cbz x0, Lworker_start_copy_fail
    add x0, x0, w20, uxtw
    str x0, [sp, #56]
    adrp x0, _vpp_worker_copy_entry_callback@PAGE
    add x0, x0, _vpp_worker_copy_entry_callback@PAGEOFF
    add x1, sp, #48
    bl _vpp_worker_registry_start_copy_locked_internal
    cmp w0, #0
    b.le Lworker_start_copy_fail
    mov w19, w0
    mov w0, w19
    bl _vpp_worker_registry_find_internal
    cbz x0, Lworker_start_copy_locked_fail
    mov x20, x0
    add x21, x20, #56
    add x22, x20, #32
Lworker_start_copy_wait:
    ldar w9, [x21]
    cbnz w9, Lworker_start_copy_done
    ldar w9, [x22]
    cbz w9, 1f
    // Completion may have raced the first readiness load.
    ldar w9, [x21]
    cbnz w9, Lworker_start_copy_done
    str xzr, [x20, #8]
    mov w0, w19
    bl _vpp_worker_registry_release_locked_internal
    b Lworker_start_copy_locked_fail
1:  yield
    b Lworker_start_copy_wait
Lworker_start_copy_done:
    bl _vpp_worker_registry_unlock_internal
#ifdef VPP_RESOURCE_TRACE_ENABLED
    mov w1, #1
    mov x2, x20
    mov w3, w19
    mov w4, w19
    VPP_RESOURCE_TRACE worker_spawn
#endif
    mov w0, w19
    b Lworker_start_copy_return
Lworker_start_copy_locked_fail:
    bl _vpp_worker_registry_unlock_internal
Lworker_start_copy_fail:
    mov w0, #-1
Lworker_start_copy_return:
    ldr x30, [sp, #32]
    ldp x21, x22, [sp, #16]
    ldp x19, x20, [sp], #80
    ret
Lworker_copy_invalid:
    mov w0, #-1
    ret

_vpp_worker_copy_entry_callback:
    stp x19, x20, [sp, #-48]!
    stp x21, x30, [sp, #16]
    mov x19, x0
    ldp x20, x9, [x1]
    ldp w2, w21, [x1, #16]
    ldr x0, [x19, #24]
    add x0, x0, w21, uxtw
    mov x1, x9
    bl _memcpy
    // No further access to the parent's packet or source arena.
    str xzr, [x19, #8]
#ifdef VPP_RESOURCE_TRACE_ENABLED
    mov w1, #1
    mov x2, x19
    mov w3, w21
    mov x4, #0
    VPP_RESOURCE_TRACE worker_ready
#endif
    add x9, x19, #56
    mov w10, #1
    stlr w10, [x9]
    mov x0, x19
    mov w1, w21
    blr x20
    ldp x21, x30, [sp, #16]
    ldp x19, x20, [sp], #48
    ret

// copy_result(handle, source, length, destination) copies only a completed
// worker's immutable arena into the caller's arena. Multiple readers are safe;
// the root keeps records alive until all workers have been joined.
.globl _vpp_native_worker_registry_copy_result
_vpp_native_worker_registry_copy_result:
    mov w9, #0x1400
    movk w9, #0x1010, lsl #16
    cmp w2, w9
    b.hi Lworker_copy_invalid
    sub w9, w9, w2
    cmp w1, w9
    b.hi Lworker_copy_invalid
    cmp w3, w9
    b.hi Lworker_copy_invalid
    stp x19, x20, [sp, #-48]!
    stp x21, x22, [sp, #16]
    str x30, [sp, #32]
    mov w19, w1
    mov w20, w2
    mov w21, w3
    bl _vpp_worker_registry_lock_internal
    bl _vpp_worker_registry_find_internal
    cbz x0, Lworker_copy_result_fail
    add x9, x0, #32
    ldar w10, [x9]
    cmp w10, #1
    b.ne Lworker_copy_result_fail
    ldr x22, [x0, #24]
    cbz x22, Lworker_copy_result_fail
    ldr w9, [x0, #60]
    cbz w9, 1f
    ldr w10, [x0, #40]
    cmp w10, #0
    cneg w10, w10, lt
    subs w19, w19, w10
    b.lo Lworker_copy_result_fail
    subs w9, w9, w20
    b.lo Lworker_copy_result_fail
    cmp w19, w9
    b.hi Lworker_copy_result_fail
1:  bl _vpp_native_memory_base
    cbz x0, Lworker_copy_result_fail
    add x0, x0, w21, uxtw
    add x1, x22, w19, uxtw
    mov w2, w20
    bl _memcpy
    mov w0, #0
    b Lworker_copy_result_return
Lworker_copy_result_fail:
    mov w0, #-1
Lworker_copy_result_return:
    bl _vpp_worker_registry_unlock_internal
    ldr x30, [sp, #32]
    ldp x21, x22, [sp, #16]
    ldp x19, x20, [sp], #48
    ret

// Native TLS identity is deliberately outside the guest arena. It survives
// JIT arena swaps and cannot be forged by copying guest data.
.globl _vpp_native_worker_current
_vpp_native_worker_current:
    adrp x9, _vpp_native_arena_tls_enabled@PAGE
    ldr w9, [x9, _vpp_native_arena_tls_enabled@PAGEOFF]
    cbz w9, 1f
    adrp x9, _vpp_native_worker_tls_key@PAGE
    ldr x0, [x9, _vpp_native_worker_tls_key@PAGEOFF]
    b _pthread_getspecific
1:  mov x0, #0
    ret

// Reap observed terminal threads once, serialized with other observers and
// root shutdown. A terminal callback no longer needs the registry lock.
_vpp_worker_registry_reap_terminal_internal:
    stp x19, x30, [sp, #-16]!
    mov x19, x0
    adrp x9, _vpp_worker_registry_closing@PAGE
    ldr w9, [x9, _vpp_worker_registry_closing@PAGEOFF]
    cbnz w9, 1f
    mov x0, x19
    bl _vpp_native_worker_join
1:
    ldp x19, x30, [sp], #16
    ret

// Root installs the native callback before the first spawn. No guest
// integer is interpreted as an executable address or as a record pointer.
.zerofill __DATA,__bss,_vpp_worker_service_entry,8,3
.zerofill __DATA,__bss,_vpp_worker_epoch,4,2
.text
.globl _vpp_native_worker_set_entry
_vpp_native_worker_set_entry:
    stp x19, x30, [sp, #-16]!
    mov x19, x0
    bl _vpp_native_worker_current
    cbnz x0, 1f
    bl _vpp_worker_registry_lock_internal
    adrp x9, _vpp_worker_registry_count@PAGE
    ldr w9, [x9, _vpp_worker_registry_count@PAGEOFF]
    cbnz w9, 2f
    adrp x9, _vpp_worker_epoch@PAGE
    add x9, x9, _vpp_worker_epoch@PAGEOFF
    ldr w10, [x9]
    add w10, w10, #1
    cmn w10, #1
    b.eq 2f
    str w10, [x9]
    adrp x9, _vpp_worker_service_entry@PAGE
    str x19, [x9, _vpp_worker_service_entry@PAGEOFF]
    bl _vpp_worker_registry_unlock_internal
    mov w0, #0
    b 3f
2:  bl _vpp_worker_registry_unlock_internal
1:  mov w0, #-1
3:  ldp x19, x30, [sp], #16
    ret

// Trusted machine ABI (op,a,b), exclusively i32 values:
// 0 available; 1 spawn(snapshot offset,length); 2 status(handle);
// 3 cancel(handle); 4 self; 5 current cancellation; 6 wait_begin(target);
// 7 wait_end; 8 callback result(handle); 9 copy_result(handle, descriptor);
// 10 shutdown; 11 open; 12 register VM callback; 13 root epoch; 14 release.
// Descriptor contains source,length,destination.
// Callback receives packet at 89000000 (maximum 31000000 bytes). Its VM
// must reserve that staging region until decoding completes.
// Callback result: nonnegative success, negative failure. Cancellation wins
// independently of that result and remains running until actual completion.
.globl _vpp_native_worker_service
_vpp_native_worker_service:
    stp x19, x20, [sp, #-48]!
    stp x21, x30, [sp, #16]
    mov w19, w0
    mov w20, w1
    mov w21, w2
#ifdef VPP_RESOURCE_TRACE_ENABLED
    // Exclude polling, self queries and byte copying from the trace.
    cmp w19, #14
    b.hi 1f
    mov w9, #0x5cca
    lsr w9, w9, w19
    tbz w9, #0, 1f
    mov w1, w19
    sxtw x2, w20
    sxtw x3, w21
    mov x4, #0
    VPP_RESOURCE_TRACE worker_begin
1:
#endif
#ifdef VPP_STANDALONE_VM_WORKER
    cmp w19, #12
    b.eq Lworker_service_vm_register
#endif
    cmp w19, #14
    b.eq Lworker_service_release
    cmp w19, #13
    b.eq Lworker_service_epoch
    cmp w19, #11
    b.hi Lworker_service_invalid
    cbz w19, Lworker_service_available
    cmp w19, #1
    b.eq Lworker_service_spawn
    cmp w19, #4
    b.lt Lworker_service_lookup
    cmp w19, #7
    b.le Lworker_service_self
    cmp w19, #9
    b.le Lworker_service_output
    cmp w19, #11
    b.le Lworker_service_root
    b Lworker_service_invalid
Lworker_service_release:
    mov w0, w20
    bl _vpp_native_worker_registry_release
    b Lworker_service_return
Lworker_service_epoch:
    adrp x9, _vpp_worker_epoch@PAGE
    add x9, x9, _vpp_worker_epoch@PAGEOFF
    ldr w0, [x9]
    b Lworker_service_return
Lworker_service_available:
    adrp x9, _vpp_worker_service_entry@PAGE
    ldr x9, [x9, _vpp_worker_service_entry@PAGEOFF]
    cmp x9, #0
    cset w0, ne
    b Lworker_service_return
Lworker_service_spawn:
    mov w9, #0x05c0
    movk w9, #0x1d9, lsl #16 // 31000000
    cmp w21, w9
    b.hi Lworker_service_invalid
    adrp x9, _vpp_worker_service_entry@PAGE
    ldr x0, [x9, _vpp_worker_service_entry@PAGEOFF]
    cbz x0, Lworker_service_invalid
    mov w1, w20
    mov w2, w21
    mov w3, #0x0840
    movk w3, #0x54e, lsl #16 // 89000000
    bl _vpp_native_worker_registry_start_copy
    b Lworker_service_return
Lworker_service_lookup:
    mov w0, w20
    bl _vpp_worker_registry_lock_internal
    bl _vpp_worker_registry_find_internal
    cbz x0, Lworker_service_locked_invalid
    cmp w19, #3
    b.eq Lworker_service_cancel
    mov x20, x0
    bl _vpp_native_worker_state
    cbz w0, Lworker_service_locked_return
    mov w21, w0
    mov x0, x20
    bl _vpp_worker_registry_reap_terminal_internal
    mov x0, x20
    bl _vpp_native_worker_cancelled
    cbnz w0, Lworker_service_cancelled
    cmp w21, #1
    b.ne Lworker_service_failed
    ldr w9, [x20, #40]
    tbnz w9, #31, Lworker_service_failed
    mov w0, #1
    b Lworker_service_locked_return
Lworker_service_cancel:
    bl _vpp_native_worker_request_cancel
    b Lworker_service_locked_return
Lworker_service_cancelled:
    mov w0, #2
    b Lworker_service_locked_return
Lworker_service_failed:
    mov w0, #3
    b Lworker_service_locked_return
Lworker_service_self:
    bl _vpp_native_worker_current
    cbz x0, Lworker_service_self_root
    cmp w19, #5
    b.eq Lworker_service_current_cancel
    bl _vpp_native_worker_registry_self
    b Lworker_service_self_handle
Lworker_service_current_cancel:
    bl _vpp_native_worker_cancelled
    b Lworker_service_return
Lworker_service_self_root:
    mov w0, #0
Lworker_service_self_handle:
    cmp w19, #6
    b.eq Lworker_service_wait_begin
    cmp w19, #7
    b.eq Lworker_service_wait_end
    b Lworker_service_return
Lworker_service_wait_begin:
    mov w1, w20
    bl _vpp_native_worker_registry_wait_begin
    b Lworker_service_return
Lworker_service_wait_end:
    bl _vpp_native_worker_registry_wait_end
    mov w0, #0
    b Lworker_service_return
Lworker_service_output:
    cmp w19, #9
    b.eq Lworker_service_copy
    mov w0, w20
    bl _vpp_worker_registry_lock_internal
    bl _vpp_worker_registry_find_internal
    cbz x0, Lworker_service_locked_invalid
    add x1, sp, #32
    bl _vpp_native_worker_result
    cbnz w0, Lworker_service_locked_invalid
    ldr w0, [sp, #32]
    b Lworker_service_locked_return
Lworker_service_copy:
    mov w9, #0x13f4
    movk w9, #0x1010, lsl #16
    cmp w21, w9
    b.hi Lworker_service_invalid
    bl _vpp_native_memory_base
    cbz x0, Lworker_service_invalid
    add x9, x0, w21, uxtw
    ldp w1, w2, [x9]
    ldr w3, [x9, #8]
    mov w0, w20
    bl _vpp_native_worker_registry_copy_result
    b Lworker_service_return
Lworker_service_root:
    bl _vpp_native_worker_current
    cbnz x0, Lworker_service_invalid
    cmp w19, #11
    b.eq Lworker_service_open
    cmp w19, #10
    b.ne Lworker_service_invalid
    bl _vpp_native_worker_registry_shutdown
    b Lworker_service_return
Lworker_service_open:
    bl _vpp_native_worker_registry_open
    b Lworker_service_return
#ifdef VPP_STANDALONE_VM_WORKER
Lworker_service_vm_register:
    bl _vpp_native_worker_current
    cbnz x0, Lworker_service_invalid
    bl _vpp_native_worker_registry_open
    cbnz w0, Lworker_service_return
    adrp x0, _vpp_worker_vm_entry_callback@PAGE
    add x0, x0, _vpp_worker_vm_entry_callback@PAGEOFF
    bl _vpp_native_worker_set_entry
    b Lworker_service_return
_vpp_worker_vm_entry_callback:
    sub sp, sp, #48
    str x30, [sp, #32]
    str w1, [sp]
    str x0, [sp, #40]
    bl _vpp_fn_vm_worker_entry
    mov w1, w0
    ldr x0, [sp, #40]
    ldr x30, [sp, #32]
    add sp, sp, #48
    b _vpp_native_worker_compact_result
#endif
Lworker_service_locked_invalid:
    mov w0, #-1
Lworker_service_locked_return:
    bl _vpp_worker_registry_unlock_internal
    b Lworker_service_return
Lworker_service_invalid:
    mov w0, #-1
Lworker_service_return:
#ifdef VPP_RESOURCE_TRACE_ENABLED
    cmp w19, #14
    b.hi 1f
    mov w9, #0x5cca
    lsr w9, w9, w19
    tbz w9, #0, 1f
    str w0, [sp, #40]
    sxtw x4, w0
    mov w1, w19
    sxtw x2, w20
    sxtw x3, w21
    VPP_RESOURCE_TRACE worker_end
    ldr w0, [sp, #40]
1:
#endif
    ldp x21, x30, [sp, #16]
    ldp x19, x20, [sp], #48
    ret
