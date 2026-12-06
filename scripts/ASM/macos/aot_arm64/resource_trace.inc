// Opt-in host diagnostics. The runner pre-creates a private per-case file.
// Each event is a single append write; no guest allocation or stdout/stderr.
// Arguments: event name, operation, a, b, result (all native-width).
// jit.begin/end: original service arguments and returned status/handle.
// jit.reserve/map/seal/unmap/rollback/abandon/reap_slot: a = mapping ID,
// b = bytes, result = native address for map or syscall status otherwise.
// gc.begin: a = epoch, b = old heap end; gc.end: a = live bytes, b = new heap end.
// worker.begin/end: service arguments and status; individual worker events
// use the host record address in a to correlate worker and parent threads.
.text
.p2align 2
.macro VPP_RESOURCE_TRACE event
    adrp x0, Lresource_trace_\event@PAGE
    add x0, x0, Lresource_trace_\event@PAGEOFF
    bl _vpp_resource_trace_internal
.endm
_vpp_resource_trace_internal:
    sub sp, sp, #784
    str x19, [sp, #720]
    str x20, [sp, #728]
    str x21, [sp, #736]
    str x30, [sp, #752]
    // Darwin ARM64 variadic arguments occupy eight-byte stack slots.
    stp x0, x1, [sp]
    stp x2, x3, [sp, #16]
    str x4, [sp, #32]
    bl ___error
    mov x19, x0
    ldr w20, [x19]
    adrp x0, Lresource_trace_env@PAGE
    add x0, x0, Lresource_trace_env@PAGEOFF
    bl _getenv
    cbz x0, Lresource_trace_done
    ldrb w9, [x0]
    cbz w9, Lresource_trace_done
    mov w1, #9                  // O_WRONLY | O_APPEND
    movk w1, #0x100, lsl #16    // O_CLOEXEC
    bl _open
    tbnz w0, #31, Lresource_trace_done
    mov w21, w0
    mov x16, #20                // Darwin SYS_getpid
    svc #0x80
    str x0, [sp, #40]
    bl _vpp_native_memory_current
    str x0, [sp, #48]
    // Resolve optional libSystem APIs dynamically, preserving compatibility
    // with the existing bootstrap compiler's closed import catalog.
    mov x0, #-2                 // RTLD_DEFAULT
    adrp x1, Lresource_trace_thread@PAGE
    add x1, x1, Lresource_trace_thread@PAGEOFF
    bl _dlsym
    cbz x0, 1f
    blr x0
1:  str x0, [sp, #56]
    stp xzr, xzr, [sp, #64]
    mov w0, #0                  // CLOCK_REALTIME
    add x1, sp, #64
    bl _clock_gettime
    mov x9, #-1
    str x9, [sp, #80]           // unavailable RSS, distinct from zero
    mov x0, #-2
    adrp x1, Lresource_trace_proc@PAGE
    add x1, x1, Lresource_trace_proc@PAGEOFF
    bl _dlsym
    cbz x0, 2f
    mov x9, x0
    ldr w0, [sp, #40]
    mov w1, #4                  // PROC_PIDTASKINFO
    mov x2, #0
    add x3, sp, #624
    mov w4, #96                 // sizeof(struct proc_taskinfo)
    blr x9
    cmp w0, #96
    b.ne 2f
    ldr x9, [sp, #632]          // pti_resident_size, bytes
    str x9, [sp, #80]
2:  add x0, sp, #112
    mov x1, #512
    adrp x2, Lresource_trace_format@PAGE
    add x2, x2, Lresource_trace_format@PAGEOFF
    bl _snprintf
    cmp w0, #0
    b.le Lresource_trace_close
    cmp w0, #512
    b.hs Lresource_trace_close
    mov w2, w0
    mov w0, w21
    add x1, sp, #112
    bl _write
Lresource_trace_close:
    mov w0, w21
    bl _close
Lresource_trace_done:
    str w20, [x19]              // diagnostics must preserve caller errno
    ldr x30, [sp, #752]
    ldr x21, [sp, #736]
    ldr x19, [sp, #720]
    ldr x20, [sp, #728]
    add sp, sp, #784
    ret

.p2align 2
Lresource_trace_env:           .asciz "VPP_REGRESSION_TRACE_FILE"
Lresource_trace_thread:        .asciz "pthread_self"
Lresource_trace_proc:          .asciz "proc_pidinfo"
Lresource_trace_format:        .asciz "{\"event\":\"%s\",\"op\":%lld,\"a\":%lld,\"b\":%lld,\"result\":%lld,\"pid\":%lld,\"arena\":%llu,\"thread\":%llu,\"timestamp\":%lld.%09lld,\"rss_bytes\":%lld}\n"
Lresource_trace_jit_begin:     .asciz "jit.begin"
Lresource_trace_jit_end:       .asciz "jit.end"
Lresource_trace_jit_reserve:   .asciz "jit.reserve"
Lresource_trace_jit_map:       .asciz "jit.map"
Lresource_trace_jit_seal:      .asciz "jit.seal"
Lresource_trace_jit_unmap:     .asciz "jit.unmap"
Lresource_trace_jit_reap_slot: .asciz "jit.reap_slot"
Lresource_trace_jit_rollback:  .asciz "jit.rollback"
Lresource_trace_jit_abandon:   .asciz "jit.abandon"
Lresource_trace_jit_orphan:    .asciz "jit.orphan"
Lresource_trace_jit_reap:      .asciz "jit.reap"
Lresource_trace_jit_cleanup:   .asciz "jit.guest_cleanup"
Lresource_trace_gc_begin:      .asciz "gc.begin"
Lresource_trace_gc_end:        .asciz "gc.end"
Lresource_trace_worker_begin:  .asciz "worker.begin"
Lresource_trace_worker_end:    .asciz "worker.end"
Lresource_trace_worker_entry:  .asciz "worker.entry"
Lresource_trace_worker_finish: .asciz "worker.finish"
Lresource_trace_worker_ready:  .asciz "worker.ready"
Lresource_trace_worker_spawn:  .asciz "worker.spawn"
Lresource_trace_worker_compact: .asciz "worker.compact"
Lresource_trace_worker_join:    .asciz "worker.join"
Lresource_trace_worker_dispose: .asciz "worker.dispose"
Lresource_trace_worker_cancel:  .asciz "worker.cancel"
.p2align 2
