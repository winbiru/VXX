// Linux AArch64 data mapping boundary, using the shared raw mapping ABI.
// Host 0: executable JIT unavailable. Operations 3, 18–22 manage RW/RO data.
// Registry records are host-only and handles are positive, never reused IDs.
.text
.p2align 2
.globl vpp_native_jit_service
vpp_native_jit_service:
    stp x29, x30, [sp, #-128]!
    mov x29, sp
    stp x19, x20, [sp, #16]
    stp x21, x22, [sp, #32]
    stp x23, x24, [sp, #48]
    stp x25, x26, [sp, #64]
    mov w19, w0
    mov w20, w1
    mov w21, w2
    cbz w19, Lmapping_host
    cmp w19, #21
    b.eq Lmapping_file_new
    cmp w19, #22
    b.eq Lmapping_file_new
    cmp w19, #18
    b.eq Lmapping_anon_new
    cmp w19, #3
    b.eq Lmapping_lookup
    cmp w19, #19
    b.eq Lmapping_lookup
    cmp w19, #20
    b.ne Lmapping_invalid
Lmapping_lookup:
    cmp w20, #0
    b.le Lmapping_invalid
    mov w0, w20
    bl Llinux_mapping_find_owned_internal
    cbz x0, Lmapping_invalid
    mov x22, x0
    cmp w19, #3
    b.eq Lmapping_release
    b Lmapping_data
Lmapping_host:
    mov w0, #0
    b Lmapping_done
// Use a common 64 KiB file-offset granularity across native targets.
// Verify regular-file size before mmap; callers must prevent later truncation.
Lmapping_file_new:
    tbnz w20, #31, Lmapping_invalid
    mov w0, w21
    bl vpp_native_bytes_length
    cmp w0, #8
    b.ne Lmapping_invalid
    mov w0, w21
    mov w1, #0
    bl vpp_native_bytes_load_i32
    tbnz w0, #31, Lmapping_invalid
    tst w0, #0xffff
    b.ne Lmapping_invalid
    mov w25, w0
    mov w0, w21
    mov w1, #4
    bl vpp_native_bytes_load_i32
    cmp w0, #0
    b.le Lmapping_invalid
    mov w9, #0x1000000
    cmp w0, w9
    b.hi Lmapping_invalid
    mov w23, w0
    add x26, x25, x23
    mov x9, #0x80000000
    cmp x26, x9
    b.hs Lmapping_invalid
    sub sp, sp, #128
    mov w0, w20
    mov x1, sp
    mov x8, #80                 // __NR_fstat
    svc #0
    ldr w9, [sp, #16]
    ldr x10, [sp, #48]
    add sp, sp, #128
    cbnz w0, Lmapping_resource
    and w9, w9, #0xf000
    cmp w9, #0x8000
    b.ne Lmapping_invalid
    cmp x10, x26
    b.lt Lmapping_invalid
    bl Llinux_mapping_reserve_slot_internal
    cbz x0, Lmapping_resource
    mov x22, x0
    mov x0, #0
    mov w1, w23
    mov w2, #1
    cmp w19, #22
    b.ne 1f
    mov w2, #3
1:  mov w3, #1                  // MAP_SHARED
    mov w4, w20
    mov x5, x25
    bl Llinux_arena_mmap
    cmn x0, #1
    b.eq Lmapping_abandon_slot
    str x0, [x22]
    str w23, [x22, #8]
    str wzr, [x22, #12]
    str w19, [x22, #20]
    str w23, [x22, #24]
    ldr w0, [x22, #16]
    b Lmapping_done
Lmapping_anon_new:
    cmp w20, #0
    b.le Lmapping_invalid
    mov w9, #0x1000000
    cmp w20, w9
    b.hi Lmapping_invalid
    mov w23, w20
    bl Llinux_mapping_reserve_slot_internal
    cbz x0, Lmapping_resource
    mov x22, x0
    mov x0, #0
    mov w1, w23
    mov w2, #3
    mov w3, #0x22
    mov x4, #-1
    mov x5, #0
    bl Llinux_arena_mmap
    cmn x0, #1
    b.eq Lmapping_abandon_slot
    str x0, [x22]
    str w23, [x22, #8]
    str w19, [x22, #20]
    str w23, [x22, #24]
    ldr w0, [x22, #16]
    b Lmapping_done
Lmapping_abandon_slot:
    mov x0, x22
    bl Llinux_mapping_free_slot_internal
    b Lmapping_resource
// Data mappings cannot transition to executable memory. Unsigned
// comparison rejects negative offsets; the write packet fits exactly 24+8 bits.
Lmapping_data:
    ldr x24, [x22]
    ldr w23, [x22, #8]
    cmp w19, #19
    b.eq Lmapping_data_read
    cmp w19, #20
    b.ne Lmapping_invalid
    ldr w9, [x22, #20]
    cmp w9, #21
    b.eq Lmapping_invalid
    lsr w9, w21, #8
    cmp w9, w23
    b.hs Lmapping_invalid
    strb w21, [x24, w9, uxtw]
    mov w0, #0
    b Lmapping_done
Lmapping_data_read:
    cmp w21, w23
    b.hs Lmapping_invalid
    ldrb w0, [x24, w21, uxtw]
    b Lmapping_done
Lmapping_release:
    ldr x0, [x22]
    ldr w1, [x22, #24]
    bl Llinux_arena_munmap
    cbnz x0, Lmapping_resource
    mov x0, x22
    bl Llinux_mapping_free_slot_internal
    mov w0, #0
    b Lmapping_done
Lmapping_invalid:
    mov w0, #-1
    b Lmapping_done
Lmapping_resource:
    mov w0, #-2
Lmapping_done:
    ldp x25, x26, [sp, #64]
    ldp x23, x24, [sp, #48]
    ldp x21, x22, [sp, #32]
    ldp x19, x20, [sp, #16]
    ldp x29, x30, [sp], #128
    ret
// Host-only segmented table. A segment contains 64 stable 48-byte slots
// followed by a next pointer and reserved-slot count. Offset 28 stores the
// slot index, 32 owns the arena, and 40 links the FIFO.
// The lock protects registry metadata; access is confined to the owning arena.
Llinux_mapping_lock_internal:
    adrp x9, Llinux_mapping_lock
    add x9, x9, :lo12:Llinux_mapping_lock
1:  ldaxr w10, [x9]
    cbnz w10, 2f
    mov w10, #1
    stxr w11, w10, [x9]
    cbnz w11, 1b
    ret
2:  clrex
    yield
    b 1b
Llinux_mapping_unlock_internal:
    adrp x9, Llinux_mapping_lock
    add x9, x9, :lo12:Llinux_mapping_lock
    stlr wzr, [x9]
    ret

// Reserve an ID and pop a FIFO slot. IDs remain positive raw i32 values.
Llinux_mapping_reserve_slot_internal:
    stp x19, x20, [sp, #-32]!
    stp x21, x30, [sp, #16]
    bl vpp_native_arena_enable_threads
    cbnz w0, Lmapping_reserve_failed
    bl vpp_native_memory_base
    cbz x0, Lmapping_reserve_failed
    mov x19, x0
    bl Llinux_mapping_lock_internal
    adrp x20, Llinux_mapping_next
    add x20, x20, :lo12:Llinux_mapping_next
    ldr w9, [x20]
    mov w10, #0x7fffffff
    cmp w9, w10
    b.eq Lmapping_reserve_unlock_failed
    adrp x21, Llinux_mapping_free_head
    add x21, x21, :lo12:Llinux_mapping_free_head
    ldr x0, [x21]
    cbnz x0, Lmapping_reserve_pop
    mov x0, #0
    mov x1, #3088
    mov w2, #3
    mov w3, #0x22
    mov x4, #-1
    mov x5, #0
    bl Llinux_arena_mmap
    cmn x0, #1
    b.eq Lmapping_reserve_unlock_failed
    adrp x9, Llinux_mapping_segments
    add x9, x9, :lo12:Llinux_mapping_segments
    ldr x10, [x9]
    str x10, [x0, #3072]
    str x0, [x9]
    str x0, [x21]
    mov x10, x0
    mov w11, #63
    mov w13, #0
1:  str w13, [x10, #28]
    add w13, w13, #1
    add x12, x10, #48
    str x12, [x10, #40]
    mov x10, x12
    subs w11, w11, #1
    b.ne 1b
    str w13, [x10, #28]
    str x10, [x21, #8]
Lmapping_reserve_pop:
    ldr x9, [x0, #40]
    str x9, [x21]
    cbnz x9, 1f
    str xzr, [x21, #8]
1:  str xzr, [x0, #40]
    ldr w9, [x20]
    add w9, w9, #1
    str w9, [x20]
    str w9, [x0, #16]
    str x19, [x0, #32]
    ldr w10, [x0, #28]
    mov w11, #48
    umull x10, w10, w11
    sub x10, x0, x10
    ldr w11, [x10, #3080]
    add w11, w11, #1
    str w11, [x10, #3080]
    bl Llinux_mapping_unlock_internal
    b Lmapping_reserve_done
Lmapping_reserve_unlock_failed:
    bl Llinux_mapping_unlock_internal
Lmapping_reserve_failed:
    mov x0, #0
Lmapping_reserve_done:
    ldp x21, x30, [sp, #16]
    ldp x19, x20, [sp], #32
    ret

Llinux_mapping_free_slot_internal:
    stp x19, x30, [sp, #-16]!
    mov x19, x0
    bl Llinux_mapping_lock_internal
    ldr w11, [x19, #28]
    mov w12, #48
    umull x12, w11, w12
    sub x12, x19, x12
    ldr w10, [x12, #3080]
    sub w10, w10, #1
    str w10, [x12, #3080]
    stp xzr, xzr, [x19]
    stp xzr, xzr, [x19, #16]
    str w11, [x19, #28]
    stp xzr, xzr, [x19, #32]
    adrp x9, Llinux_mapping_free_head
    add x9, x9, :lo12:Llinux_mapping_free_head
    ldr x10, [x9, #8]
    cbz x10, 1f
    str x19, [x10, #40]
    b 2f
1:  str x19, [x9]
2:  str x19, [x9, #8]
    bl Llinux_mapping_unlock_internal
    ldp x19, x30, [sp], #16
    ret

// w0 = ID, or zero to find any mapping of the current arena for cleanup.
Llinux_mapping_find_owned_internal:
    stp x19, x20, [sp, #-32]!
    str x30, [sp, #16]
    mov w19, w0
    bl vpp_native_memory_current
    cbz x0, Lmapping_find_missing
    mov x20, x0
    bl Llinux_mapping_lock_internal
    adrp x9, Llinux_mapping_segments
    ldr x9, [x9, :lo12:Llinux_mapping_segments]
Lmapping_find_segment:
    cbz x9, Lmapping_find_unlock_missing
    ldr w10, [x9, #3080]
    cbz w10, Lmapping_find_next_segment
    mov x0, x9
    mov w10, #64
Lmapping_find_record:
    ldr x11, [x0, #32]
    cmp x11, x20
    b.ne 1f
    ldr w11, [x0, #16]
    cbz w19, Lmapping_find_return
    cmp w11, w19
    b.eq Lmapping_find_return
1:  add x0, x0, #48
    subs w10, w10, #1
    b.ne Lmapping_find_record
Lmapping_find_next_segment:
    ldr x9, [x9, #3072]
    b Lmapping_find_segment
Lmapping_find_unlock_missing:
    mov x0, #0
Lmapping_find_return:
    bl Llinux_mapping_unlock_internal
    b Lmapping_find_done
Lmapping_find_missing:
    mov x0, #0
Lmapping_find_done:
    ldr x30, [sp, #16]
    ldp x19, x20, [sp], #32
    ret

.globl vpp_native_jit_guest_begin
vpp_native_jit_guest_begin:
    // Arena identity already separates the guest from its parent.
    ret
.globl vpp_native_jit_guest_end
vpp_native_jit_guest_end:
    stp x19, x30, [sp, #-16]!
Lmapping_guest_cleanup:
    mov w0, #0
    bl Llinux_mapping_find_owned_internal
    cbz x0, Lmapping_guest_done
    mov x19, x0
    ldr w1, [x19, #16]
    mov w0, #3
    mov w2, #0
    bl vpp_native_jit_service
    cbz w0, Lmapping_guest_cleanup
    // An OS unmap failure must not leave a handle owned by a reused arena.
    bl Llinux_mapping_lock_internal
    str xzr, [x19, #32]
    bl Llinux_mapping_unlock_internal
    b Lmapping_guest_cleanup
Lmapping_guest_done:
    ldp x19, x30, [sp], #16
    ret

.bss
.p2align 3
Llinux_mapping_segments: .skip 8
Llinux_mapping_free_head: .skip 16
.p2align 2
Llinux_mapping_next: .skip 4
Llinux_mapping_lock: .skip 4
.text
