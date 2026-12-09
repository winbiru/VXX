// Pointer-safe JIT boundary. V++ owns code generation, layout and relocations.
// service(op,a,b): 0 host; 1 publish byte handle; 2 invoke(handle,packet);
// 3 release(handle); 4 runtime address(selector,8-byte output handle).
// 5 publish image: bytes followed by aligned i32 pointer relocation offsets;
// b = image length. Relocation targets are image-relative i32 offsets.
// Packet: entry offset, argc, eight i32 arguments, i32 result (44 bytes).
// 7 invoke standalone zero-arity entry; packet adds argv offset at byte 44.
// 6 invoke two-i32 leaf at offset zero using arena scratch (left,right,result).
// Published mappings are immutable RX. Handles are never reused in a process.
// 18 anonymous RW mapping(size); 19 read byte(handle,offset);
// 20 write byte(handle,offset<<8|value). Data mappings cannot be sealed or invoked.
// 21/22 map file RO/shared RW(fd,8-byte packet [offset,size]).
.text
.p2align 2
.globl _vpp_native_jit_service
_vpp_native_jit_service:
    stp x29, x30, [sp, #-128]!
    mov x29, sp
    stp x19, x20, [sp, #16]
    stp x21, x22, [sp, #32]
    stp x23, x24, [sp, #48]
    stp x25, x26, [sp, #64]
    mov w19, w0
    mov w20, w1
    mov w21, w2
    // Trusted VM GC markers use reserved selectors with no allocation.
    cmp w19, #90
    b.eq Ljit_trace_gc_begin
    cmp w19, #91
    b.eq Ljit_trace_gc_end
    // Trace lifecycle calls only (publish, release, staging, seal, mappings).
    cmp w19, #22
    b.hi 1f
    movz w9, #0x042a
    movk w9, #0x65, lsl #16
    lsr w9, w9, w19
    tbz w9, #0, 1f
    mov w1, w19
    sxtw x2, w20
    sxtw x3, w21
    mov x4, #0
    VPP_RESOURCE_TRACE jit_begin
1:
    cmp w19, #21
    b.eq Ljit_file_new
    cmp w19, #22
    b.eq Ljit_file_new
    cmp w19, #10
    b.eq Ljit_staging_new
    cmp w19, #18
    b.eq Ljit_staging_new
    cmp w19, #19
    b.eq Ljit_lookup
    cmp w19, #20
    b.eq Ljit_lookup
    cmp w19, #11
    b.lt 1f
    cmp w19, #16
    b.le Ljit_lookup
1:  cbz w19, Ljit_host
    cmp w19, #1
    b.eq Ljit_publish
    cmp w19, #5
    b.eq Ljit_publish
    cmp w19, #4
    b.eq Ljit_address
    cmp w19, #7
    b.eq Ljit_lookup
    cmp w19, #6
    b.eq Ljit_lookup
    cmp w19, #2
    b.lt Ljit_invalid
    cmp w19, #3
    b.gt Ljit_invalid
Ljit_lookup:
    cmp w20, #0
    b.le Ljit_invalid
    mov w0, w20
    bl _vpp_jit_find_owned_internal
    cbz x0, Ljit_invalid
    mov x22, x0
    cmp w19, #3
    b.eq Ljit_release
    ldr w9, [x22, #20]
    cmp w9, #18
    b.eq Ljit_data
    cmp w9, #21
    b.eq Ljit_data
    cmp w9, #22
    b.eq Ljit_data
    cmp w9, #10
    b.eq Ljit_staging
    cmp w19, #10
    b.ge Ljit_invalid
    cmp w9, #1
    b.ne Ljit_invalid
    cmp w19, #6
    b.eq Ljit_leaf
    mov w0, w21
    bl _vpp_native_bytes_length
    cmp w0, #44
    b.lt Ljit_invalid
    mov w0, w21
    mov w1, #0
    bl _vpp_native_bytes_load_i32
    tbnz w0, #31, Ljit_invalid
    tst w0, #3
    b.ne Ljit_invalid
    ldr w9, [x22, #8]
    cmp w0, w9
    b.hs Ljit_invalid
    ldr x24, [x22]
    add x24, x24, w0, uxtw
    mov w0, w21
    mov w1, #4
    bl _vpp_native_bytes_load_i32
    cmp w19, #7
    b.eq Ljit_program
    cmp w0, #8
    b.hi Ljit_invalid
    mov w23, #0
Ljit_arguments:
    mov w0, w21
    add w1, w23, #2
    lsl w1, w1, #2
    bl _vpp_native_bytes_load_i32
    add x9, sp, #80
    str w0, [x9, x23, lsl #2]
    add w23, w23, #1
    cmp w23, #8
    b.ne Ljit_arguments
    ldp w0, w1, [sp, #80]
    ldp w2, w3, [sp, #88]
    ldp w4, w5, [sp, #96]
    ldp w6, w7, [sp, #104]
    blr x24
    mov w2, w0
    mov w0, w21
    mov w1, #40
    bl _vpp_native_bytes_store_i32
    b Ljit_done
Ljit_program:
    // No caller handles cross the arena boundary. Reject nested invocation.
    cbnz w0, Ljit_invalid
    adrp x9, _vpp_jit_argv_offset@PAGE
    ldr w9, [x9, _vpp_jit_argv_offset@PAGEOFF]
    cbnz w9, Ljit_invalid
    mov w0, w21
    bl _vpp_native_bytes_length
    cmp w0, #48
    b.lt Ljit_invalid
    mov w0, w21
    mov w1, #44
    bl _vpp_native_bytes_load_i32
    mov w26, w0
    cmp w26, #0
    b.le Ljit_invalid
    bl _vpp_native_argc
    cmp w26, w0
    b.hs Ljit_invalid
    adrp x9, _vpp_jit_argv_offset@PAGE
    str w26, [x9, _vpp_jit_argv_offset@PAGEOFF]
    mov x0, #0
    bl _vpp_native_jit_swap_arena
    mov x25, x0
    bl _vpp_native_memory_base
    cbz x0, Ljit_program_alloc_failed
    mov x26, x0
    blr x24
    str w0, [sp, #112]
    // Release every live file handle before discarding the guest arena.
    add x26, x26, #2064
    mov w23, #64
Ljit_program_close_files:
    ldr w0, [x26], #16
    cbz w0, 1f
    bl _vpp_native_file_close
1:  subs w23, w23, #1
    b.ne Ljit_program_close_files
    bl _vpp_native_jit_guest_end
    mov x0, x25
    bl _vpp_native_jit_swap_arena
    mov x1, #0x1400
    movk x1, #0x1010, lsl #16
    mov x16, #73
    svc #0x80
    adrp x9, _vpp_jit_argv_offset@PAGE
    str wzr, [x9, _vpp_jit_argv_offset@PAGEOFF]
    ldr w2, [sp, #112]
    mov w0, w21
    mov w1, #40
    bl _vpp_native_bytes_store_i32
    b Ljit_done
Ljit_program_alloc_failed:
    mov x0, x25
    bl _vpp_native_jit_swap_arena
    adrp x9, _vpp_jit_argv_offset@PAGE
    str wzr, [x9, _vpp_jit_argv_offset@PAGEOFF]
    b Ljit_resource
Ljit_leaf:
    // Bounds-check all three words before touching the current arena.
    tst w21, #3
    b.ne Ljit_invalid
    mov w9, #0x13f4
    movk w9, #0x1010, lsl #16
    cmp w21, w9
    b.hi Ljit_invalid
    bl _vpp_native_memory_current
    mov x25, x0
    cbz x25, Ljit_invalid
    add x25, x25, w21, uxtw
    ldr x24, [x22]
    ldp w0, w1, [x25]
    blr x24
    str w0, [x25, #8]
    mov w0, #0
    b Ljit_done
Ljit_host:
    mov w0, #1
    b Ljit_done
// Use a common 64 KiB file-offset granularity across native targets.
// Verify regular-file size before mmap; callers must prevent later truncation.
Ljit_file_new:
    tbnz w20, #31, Ljit_invalid
    mov w0, w21
    bl _vpp_native_bytes_length
    cmp w0, #8
    b.ne Ljit_invalid
    mov w0, w21
    mov w1, #0
    bl _vpp_native_bytes_load_i32
    tbnz w0, #31, Ljit_invalid
    tst w0, #0xffff
    b.ne Ljit_invalid
    mov w25, w0
    mov w0, w21
    mov w1, #4
    bl _vpp_native_bytes_load_i32
    cmp w0, #0
    b.le Ljit_invalid
    mov w9, #0x1000000
    cmp w0, w9
    b.hi Ljit_invalid
    mov w23, w0
    add x26, x25, x23
    mov x9, #0x80000000
    cmp x26, x9
    b.hs Ljit_invalid
    sub sp, sp, #160
    mov w0, w20
    mov x1, sp
    bl _fstat
    ldrh w9, [sp, #4]
    ldr x10, [sp, #96]
    add sp, sp, #160
    cbnz w0, Ljit_resource
    and w9, w9, #0xf000
    cmp w9, #0x8000
    b.ne Ljit_invalid
    cmp x10, x26
    b.lt Ljit_invalid
    bl _vpp_jit_reserve_slot_internal
    cbz x0, Ljit_resource
    mov x22, x0
    mov w1, w19
    ldr w2, [x22, #16]
    mov w3, w23
    mov x4, #0
    VPP_RESOURCE_TRACE jit_reserve
    mov x0, #0
    mov w1, w23
    mov w2, #1
    cmp w19, #22
    b.ne 1f
    mov w2, #3
1:  mov w3, #1                  // MAP_SHARED
    mov w4, w20
    mov x5, x25
    bl _mmap
    cmn x0, #1
    b.eq Ljit_abandon_slot
    str x0, [x22]
    str w23, [x22, #8]
    str wzr, [x22, #12]
    str w19, [x22, #20]
    str w23, [x22, #24]
    mov w1, w19
    ldr w2, [x22, #16]
    mov w3, w23
    ldr x4, [x22]
    VPP_RESOURCE_TRACE jit_map
    ldr w0, [x22, #16]
    b Ljit_done
Ljit_publish:
    mov w0, w20
    bl _vpp_native_bytes_length
    cmp w0, #0
    b.le Ljit_invalid
    cmp w19, #5
    b.eq Ljit_publish_dynamic_limit
    cmp w0, #0x100000
    b.gt Ljit_invalid
    b Ljit_publish_limit_done
Ljit_publish_dynamic_limit:
    cmp w0, #0x200000
    b.gt Ljit_invalid
Ljit_publish_limit_done:
    mov w23, w0
    str w0, [sp, #112]
    cmp w19, #5
    b.ne Ljit_image_size_ready
    cmp w21, #0
    b.le Ljit_invalid
    cmp w21, w23
    b.hi Ljit_invalid
    sub w9, w23, w21
    tst w9, #3
    b.ne Ljit_invalid
    mov w23, w21
Ljit_staging_new:
    cmp w19, #10
    b.eq 1f
    cmp w19, #18
    b.ne Ljit_image_size_ready
1:
    cmp w20, #0
    b.le Ljit_invalid
    mov w9, #0x1000000
    cmp w20, w9
    b.hi Ljit_invalid
    mov w23, w20
Ljit_image_size_ready:
    bl _vpp_jit_reserve_slot_internal
    cbz x0, Ljit_resource
    mov x22, x0
    mov w1, w19
    ldr w2, [x22, #16]
    mov w3, w23
    mov x4, #0
    VPP_RESOURCE_TRACE jit_reserve
    mov x0, #0
    mov w1, w23
    mov w2, #3
    mov w3, #0x1002
    mov x4, #-1
    mov x5, #0
    bl _mmap
    cmn x0, #1
    b.eq Ljit_abandon_slot
    mov x24, x0
    mov w1, w19
    ldr w2, [x22, #16]
    mov w3, w23
    mov x4, x24
    VPP_RESOURCE_TRACE jit_map
    cmp w19, #10
    b.eq 2f
    cmp w19, #18
    b.ne 1f
2:
    ldr w0, [x22, #16]
    str x24, [x22]
    str w23, [x22, #8]
    str wzr, [x22, #12]
    str w19, [x22, #20]
    str w23, [x22, #24]
    b Ljit_done
1:  mov w26, #0
Ljit_copy:
    mov w0, w20
    mov w1, w26
    bl _vpp_native_bytes_get
    cmp w0, #255
    b.hi Ljit_rollback
    strb w0, [x24, x26]
    add w26, w26, #1
    cmp w26, w23
    b.ne Ljit_copy
    cmp w19, #5
    b.ne Ljit_image_relocated
    mov w26, w23
Ljit_pointer_relocations:
    ldr w9, [sp, #112]
    cmp w26, w9
    b.hs Ljit_image_relocated
    mov w0, w20
    mov w1, w26
    bl _vpp_native_bytes_load_i32
    tbnz w0, #31, Ljit_rollback
    tst w0, #7
    b.ne Ljit_rollback
    sub w9, w23, #8
    cmp w23, #8
    b.lo Ljit_rollback
    cmp w0, w9
    b.hi Ljit_rollback
    add x9, x24, w0, uxtw
    ldr x10, [x9]
    cmp x10, x23
    b.hs Ljit_rollback
    add x10, x24, x10
    str x10, [x9]
    add w26, w26, #4
    b Ljit_pointer_relocations
Ljit_image_relocated:
    mov x0, x24
    mov w1, w23
    bl _vpp_jit_flush_cache_internal
    mov x0, x24
    mov w1, w23
    mov w2, #5
    mov x16, #74                 // Darwin SYS_mprotect
    svc #0x80
    str w0, [sp, #120]
    sxtw x4, w0
    mov w1, w19
    ldr w2, [x22, #16]
    mov w3, w23
    VPP_RESOURCE_TRACE jit_seal
    ldr w0, [sp, #120]
    cbnz w0, Ljit_rollback
    ldr w0, [x22, #16]
    str x24, [x22]
    str w23, [x22, #8]
    str w19, [x22, #20]
    str wzr, [x22, #24]
    b Ljit_done
Ljit_rollback:
    mov x0, x24
    mov w1, w23
    bl _munmap
    str w0, [sp, #120]
    sxtw x4, w0
    mov w1, w19
    ldr w2, [x22, #16]
    mov w3, w23
    VPP_RESOURCE_TRACE jit_rollback
    ldr w0, [sp, #120]
    cbz w0, Ljit_abandon_slot
    // Keep a failed rollback mapping reachable for a later orphan sweep.
    str x24, [x22]
    str w23, [x22, #8]
    str wzr, [x22, #12]
    mov w9, #17                 // Blocked mapping: release only.
    str w9, [x22, #20]
    str w23, [x22, #24]
    mov x0, x22
    bl _vpp_jit_orphan_slot_internal
    b Ljit_resource
Ljit_abandon_slot:
    mov w1, w19
    ldr w2, [x22, #16]
    mov w3, w23
    mov x4, #-2
    VPP_RESOURCE_TRACE jit_abandon
    mov x0, x22
    bl _vpp_jit_free_slot_internal
    b Ljit_resource
// Data mappings cannot transition to executable memory. Unsigned
// comparison rejects negative offsets; the write packet fits exactly 24+8 bits.
Ljit_data:
    ldr x24, [x22]
    ldr w23, [x22, #8]
    cmp w19, #19
    b.eq Ljit_data_read
    cmp w19, #20
    b.ne Ljit_invalid
    ldr w9, [x22, #20]
    cmp w9, #21
    b.eq Ljit_invalid
    lsr w9, w21, #8
    cmp w9, w23
    b.hs Ljit_invalid
    strb w21, [x24, w9, uxtw]
    mov w0, #0
    b Ljit_done
Ljit_data_read:
    cmp w21, w23
    b.hs Ljit_invalid
    ldrb w0, [x24, w21, uxtw]
    b Ljit_done
// Staging mapping is RW until sealing. No native pointer is exposed.
Ljit_staging:
    ldr x24, [x22]
    ldr w23, [x22, #12]
    cmp w19, #11
    b.eq Ljit_stage_word
    cmp w19, #12
    b.eq Ljit_stage_byte
    cmp w19, #13
    b.eq Ljit_stage_read_byte
    cmp w19, #14
    b.eq Ljit_stage_read_word
    cmp w19, #15
    b.eq Ljit_stage_patch
    cmp w19, #16
    b.eq Ljit_stage_seal
    b Ljit_invalid
Ljit_stage_word:
    add w9, w23, #4
    ldr w10, [x22, #8]
    cmp w9, w10
    b.hi Ljit_invalid
    str w21, [x24, w23, uxtw]
    str w9, [x22, #12]
    b Ljit_stage_ok
Ljit_stage_byte:
    cmp w21, #255
    b.hi Ljit_invalid
    ldr w9, [x22, #8]
    cmp w23, w9
    b.hs Ljit_invalid
    strb w21, [x24, w23, uxtw]
    add w23, w23, #1
    str w23, [x22, #12]
    b Ljit_stage_ok
Ljit_stage_read_byte:
    cmp w21, w23
    b.hs Ljit_invalid
    ldrb w0, [x24, w21, uxtw]
    b Ljit_done
Ljit_stage_read_word:
    cmp w23, #4
    b.lo Ljit_invalid
    sub w9, w23, #4
    cmp w21, w9
    b.hi Ljit_invalid
    ldr w0, [x24, w21, uxtw]
    b Ljit_done
Ljit_stage_patch:
    mov w0, w21
    bl _vpp_native_bytes_length
    cmp w0, #8
    b.ne Ljit_invalid
    mov w0, w21
    mov w1, #0
    bl _vpp_native_bytes_load_i32
    cmp w23, #4
    b.lo Ljit_invalid
    sub w9, w23, #4
    cmp w0, w9
    b.hi Ljit_invalid
    mov w26, w0
    mov w0, w21
    mov w1, #4
    bl _vpp_native_bytes_load_i32
    str w0, [x24, w26, uxtw]
Ljit_stage_ok:
    mov w0, #0
    b Ljit_done
Ljit_stage_seal:
    cmp w21, #0
    b.le Ljit_invalid
    cmp w21, w23
    b.hi Ljit_invalid
    sub w9, w23, w21
    tst w9, #3
    b.ne Ljit_invalid
    // A partial relocation cannot be retried or written; release only.
    mov w9, #17
    str w9, [x22, #20]
    mov w26, w21
Ljit_stage_reloc:
    cmp w26, w23
    b.hs Ljit_stage_protect
    ldr w9, [x24, w26, uxtw]
    tst w9, #7
    b.ne Ljit_invalid
    cmp w21, #8
    b.lo Ljit_invalid
    sub w10, w21, #8
    cmp w9, w10
    b.hi Ljit_invalid
    add x9, x24, w9, uxtw
    ldr x10, [x9]
    cmp x10, x21
    b.hs Ljit_invalid
    add x10, x24, x10
    str x10, [x9]
    add w26, w26, #4
    b Ljit_stage_reloc
Ljit_stage_protect:
    mov x0, x24
    mov w1, w21
    bl _vpp_jit_flush_cache_internal
    mov x0, x24
    mov w1, w21
    mov w2, #5
    mov x16, #74
    svc #0x80
    str w0, [sp, #120]
    sxtw x4, w0
    mov w1, w19
    ldr w2, [x22, #16]
    mov w3, w21
    VPP_RESOURCE_TRACE jit_seal
    ldr w0, [sp, #120]
    cbnz w0, Ljit_resource
    str w21, [x22, #8]
    mov w9, #5
    str w9, [x22, #20]
    ldr w0, [x22, #16]
    b Ljit_done
Ljit_release:
    ldr x0, [x22]
    ldr w1, [x22, #24]
    cbnz w1, 1f
    ldr w1, [x22, #8]
1:  mov x16, #73
    svc #0x80
    str w0, [sp, #120]
    sxtw x4, w0
    mov w1, w19
    ldr w2, [x22, #16]
    ldr w3, [x22, #24]
    cbnz w3, 2f
    ldr w3, [x22, #8]
2:  VPP_RESOURCE_TRACE jit_unmap
    ldr w0, [sp, #120]
    cbnz w0, Ljit_resource
    mov x0, x22
    bl _vpp_jit_free_slot_internal
    mov w0, #0
    b Ljit_done
Ljit_address:
    mov w0, w21
    bl _vpp_native_bytes_length
    cmp w0, #8
    b.lt Ljit_invalid
    cmp w20, #1
    b.eq Ljit_abi_1
    cmp w20, #2
    b.eq Ljit_abi_2
    cmp w20, #3
    b.eq Ljit_abi_3
    cmp w20, #4
    b.eq Ljit_abi_4
    cmp w20, #5
    b.eq Ljit_abi_5
    cmp w20, #6
    b.eq Ljit_abi_6
    cmp w20, #7
    b.eq Ljit_abi_7
    cmp w20, #8
    b.eq Ljit_abi_8
    cmp w20, #9
    b.eq Ljit_abi_9
    cmp w20, #10
    b.eq Ljit_abi_10
    cmp w20, #11
    b.eq Ljit_abi_11
    cmp w20, #12
    b.eq Ljit_abi_12
    cmp w20, #13
    b.eq Ljit_abi_13
    cmp w20, #16
    b.eq Ljit_abi_16
    cmp w20, #17
    b.eq Ljit_abi_17
    cmp w20, #18
    b.eq Ljit_abi_18
    cmp w20, #23
    b.eq Ljit_abi_23
    cmp w20, #24
    b.eq Ljit_abi_24
    cmp w20, #25
    b.eq Ljit_abi_25
    cmp w20, #26
    b.eq Ljit_abi_26
    cmp w20, #27
    b.eq Ljit_abi_27
    cmp w20, #43
    b.eq Ljit_abi_43
    cmp w20, #44
    b.eq Ljit_abi_44
    cmp w20, #45
    b.eq Ljit_abi_45
    cmp w20, #46
    b.eq Ljit_abi_46
    cmp w20, #71
    b.eq Ljit_abi_71
    cmp w20, #72
    b.eq Ljit_abi_72
    cmp w20, #73
    b.eq Ljit_abi_73
    cmp w20, #76
    b.eq Ljit_abi_76
    cmp w20, #14
    b.eq Ljit_abi_14
    cmp w20, #15
    b.eq Ljit_abi_15
    cmp w20, #28
    b.eq Ljit_abi_28
    cmp w20, #29
    b.eq Ljit_abi_29
    cmp w20, #30
    b.eq Ljit_abi_30
    cmp w20, #31
    b.eq Ljit_abi_31
    cmp w20, #32
    b.eq Ljit_abi_32
    cmp w20, #38
    b.eq Ljit_abi_38
    cmp w20, #39
    b.eq Ljit_abi_39
    cmp w20, #35
    b.eq Ljit_abi_35
    cmp w20, #77
    b.eq Ljit_abi_77
    cmp w20, #33
    b.eq Ljit_abi_33
    cmp w20, #34
    b.eq Ljit_abi_34
    cmp w20, #36
    b.eq Ljit_abi_36
    cmp w20, #37
    b.eq Ljit_abi_37
    cmp w20, #47
    b.eq Ljit_abi_47
    cmp w20, #48
    b.eq Ljit_abi_48
    cmp w20, #49
    b.eq Ljit_abi_49
    cmp w20, #50
    b.eq Ljit_abi_50
    cmp w20, #53
    b.eq Ljit_abi_53
    cmp w20, #54
    b.eq Ljit_abi_54
    cmp w20, #55
    b.eq Ljit_abi_55
    cmp w20, #56
    b.eq Ljit_abi_56
    cmp w20, #57
    b.eq Ljit_abi_57
    cmp w20, #58
    b.eq Ljit_abi_58
    cmp w20, #59
    b.eq Ljit_abi_59
    cmp w20, #60
    b.eq Ljit_abi_60
    cmp w20, #65
    b.eq Ljit_abi_65
    cmp w20, #66
    b.eq Ljit_abi_66
    cmp w20, #67
    b.eq Ljit_abi_67
    cmp w20, #68
    b.eq Ljit_abi_68
    cmp w20, #69
    b.eq Ljit_abi_69
    cmp w20, #70
    b.eq Ljit_abi_70
    cmp w20, #74
    b.eq Ljit_abi_74
    cmp w20, #75
    b.eq Ljit_abi_75
    cmp w20, #78
    b.eq Ljit_abi_78
    cmp w20, #81
    b.eq Ljit_abi_81
    cmp w20, #82
    b.eq Ljit_abi_82
    cmp w20, #85
    b.eq Ljit_abi_85
    cmp w20, #86
    b.eq Ljit_abi_86
    cmp w20, #87
    b.eq Ljit_abi_87
    cmp w20, #88
    b.eq Ljit_abi_88
    b Ljit_invalid
Ljit_abi_14:
    adrp x24, _vpp_native_argc@PAGE
    add x24, x24, _vpp_native_argc@PAGEOFF
    b Ljit_save_address
Ljit_abi_15:
    adrp x24, _vpp_native_argv@PAGE
    add x24, x24, _vpp_native_argv@PAGEOFF
    b Ljit_save_address
Ljit_abi_28:
    adrp x24, _vpp_native_memory_read_byte@PAGE
    add x24, x24, _vpp_native_memory_read_byte@PAGEOFF
    b Ljit_save_address
Ljit_abi_29:
    adrp x24, _vpp_native_memory_write_byte@PAGE
    add x24, x24, _vpp_native_memory_write_byte@PAGEOFF
    b Ljit_save_address
Ljit_abi_30:
    adrp x24, _vpp_native_memory_read_i32@PAGE
    add x24, x24, _vpp_native_memory_read_i32@PAGEOFF
    b Ljit_save_address
Ljit_abi_31:
    adrp x24, _vpp_native_memory_write_i32@PAGE
    add x24, x24, _vpp_native_memory_write_i32@PAGEOFF
    b Ljit_save_address
Ljit_abi_32:
    adrp x24, _vpp_native_memory_bind@PAGE
    add x24, x24, _vpp_native_memory_bind@PAGEOFF
    b Ljit_save_address
Ljit_abi_38:
    adrp x24, _vpp_native_os_argument_length@PAGE
    add x24, x24, _vpp_native_os_argument_length@PAGEOFF
    b Ljit_save_address
Ljit_abi_39:
    adrp x24, _vpp_native_os_argument_byte@PAGE
    add x24, x24, _vpp_native_os_argument_byte@PAGEOFF
    b Ljit_save_address
Ljit_abi_1:
    adrp x24, _vpp_native_print_i32@PAGE
    add x24, x24, _vpp_native_print_i32@PAGEOFF
    b Ljit_save_address
Ljit_abi_2:
    adrp x24, _vpp_native_i32_div@PAGE
    add x24, x24, _vpp_native_i32_div@PAGEOFF
    b Ljit_save_address
Ljit_abi_3:
    adrp x24, _vpp_native_bytes_new@PAGE
    add x24, x24, _vpp_native_bytes_new@PAGEOFF
    b Ljit_save_address
Ljit_abi_4:
    adrp x24, _vpp_native_bytes_length@PAGE
    add x24, x24, _vpp_native_bytes_length@PAGEOFF
    b Ljit_save_address
Ljit_abi_5:
    adrp x24, _vpp_native_bytes_get@PAGE
    add x24, x24, _vpp_native_bytes_get@PAGEOFF
    b Ljit_save_address
Ljit_abi_6:
    adrp x24, _vpp_native_bytes_append@PAGE
    add x24, x24, _vpp_native_bytes_append@PAGEOFF
    b Ljit_save_address
Ljit_abi_7:
    adrp x24, _vpp_native_bytes_push_i32@PAGE
    add x24, x24, _vpp_native_bytes_push_i32@PAGEOFF
    b Ljit_save_address
Ljit_abi_8:
    adrp x24, _vpp_native_bytes_load_i32@PAGE
    add x24, x24, _vpp_native_bytes_load_i32@PAGEOFF
    b Ljit_save_address
Ljit_abi_9:
    adrp x24, _vpp_native_bytes_store_i32@PAGE
    add x24, x24, _vpp_native_bytes_store_i32@PAGEOFF
    b Ljit_save_address
Ljit_abi_10:
    adrp x24, _vpp_native_bytes_clear@PAGE
    add x24, x24, _vpp_native_bytes_clear@PAGEOFF
    b Ljit_save_address
Ljit_abi_11:
    adrp x24, _vpp_native_bytes_concat@PAGE
    add x24, x24, _vpp_native_bytes_concat@PAGEOFF
    b Ljit_save_address
Ljit_abi_12:
    adrp x24, _vpp_native_bytes_equal@PAGE
    add x24, x24, _vpp_native_bytes_equal@PAGEOFF
    b Ljit_save_address
Ljit_abi_13:
    adrp x24, _vpp_native_bytes_free@PAGE
    add x24, x24, _vpp_native_bytes_free@PAGEOFF
    b Ljit_save_address
Ljit_abi_16:
    adrp x24, _vpp_native_file_open_read@PAGE
    add x24, x24, _vpp_native_file_open_read@PAGEOFF
    b Ljit_save_address
Ljit_abi_17:
    adrp x24, _vpp_native_file_read_block@PAGE
    add x24, x24, _vpp_native_file_read_block@PAGEOFF
    b Ljit_save_address
Ljit_abi_18:
    adrp x24, _vpp_native_file_close@PAGE
    add x24, x24, _vpp_native_file_close@PAGEOFF
    b Ljit_save_address
Ljit_abi_23:
    adrp x24, _vpp_native_bytes_slice@PAGE
    add x24, x24, _vpp_native_bytes_slice@PAGEOFF
    b Ljit_save_address
Ljit_abi_24:
    adrp x24, _vpp_native_bytes_find@PAGE
    add x24, x24, _vpp_native_bytes_find@PAGEOFF
    b Ljit_save_address
Ljit_abi_25:
    adrp x24, _vpp_native_bytes_print@PAGE
    add x24, x24, _vpp_native_bytes_print@PAGEOFF
    b Ljit_save_address
Ljit_abi_26:
    adrp x24, _vpp_native_file_open_write@PAGE
    add x24, x24, _vpp_native_file_open_write@PAGEOFF
    b Ljit_save_address
Ljit_abi_27:
    adrp x24, _vpp_native_file_write_block@PAGE
    add x24, x24, _vpp_native_file_write_block@PAGEOFF
    b Ljit_save_address
Ljit_abi_43:
    adrp x24, _vpp_native_read_i32@PAGE
    add x24, x24, _vpp_native_read_i32@PAGEOFF
    b Ljit_save_address
Ljit_abi_44:
    adrp x24, _vpp_native_read_status@PAGE
    add x24, x24, _vpp_native_read_status@PAGEOFF
    b Ljit_save_address
Ljit_abi_45:
    adrp x24, _vpp_native_file_read_byte@PAGE
    add x24, x24, _vpp_native_file_read_byte@PAGEOFF
    b Ljit_save_address
Ljit_abi_46:
    adrp x24, _vpp_native_file_write_byte@PAGE
    add x24, x24, _vpp_native_file_write_byte@PAGEOFF
    b Ljit_save_address
Ljit_abi_71:
    adrp x24, _vpp_native_os_clock@PAGE
    add x24, x24, _vpp_native_os_clock@PAGEOFF
    b Ljit_save_address
Ljit_abi_72:
    adrp x24, _vpp_native_os_sleep@PAGE
    add x24, x24, _vpp_native_os_sleep@PAGEOFF
    b Ljit_save_address
Ljit_abi_73:
    adrp x24, _vpp_native_os_entropy@PAGE
    add x24, x24, _vpp_native_os_entropy@PAGEOFF
    b Ljit_save_address
Ljit_abi_76:
    adrp x24, _vpp_native_os_process@PAGE
    add x24, x24, _vpp_native_os_process@PAGEOFF
    b Ljit_save_address
Ljit_abi_35:
    adrp x24, _vpp_native_os_write@PAGE
    add x24, x24, _vpp_native_os_write@PAGEOFF
    b Ljit_save_address
Ljit_abi_77:
    adrp x24, _vpp_native_os_socket@PAGE
    add x24, x24, _vpp_native_os_socket@PAGEOFF
    b Ljit_save_address
Ljit_abi_33:
    adrp x24, _vpp_native_os_open@PAGE
    add x24, x24, _vpp_native_os_open@PAGEOFF
    b Ljit_save_address
Ljit_abi_34:
    adrp x24, _vpp_native_os_read@PAGE
    add x24, x24, _vpp_native_os_read@PAGEOFF
    b Ljit_save_address
Ljit_abi_36:
    adrp x24, _vpp_native_os_close@PAGE
    add x24, x24, _vpp_native_os_close@PAGEOFF
    b Ljit_save_address
Ljit_abi_37:
    adrp x24, _vpp_native_os_errno@PAGE
    add x24, x24, _vpp_native_os_errno@PAGEOFF
    b Ljit_save_address
Ljit_abi_47:
    adrp x24, _vpp_native_os_home@PAGE
    add x24, x24, _vpp_native_os_home@PAGEOFF
    b Ljit_save_address
Ljit_abi_48:
    adrp x24, _vpp_native_os_cwd@PAGE
    add x24, x24, _vpp_native_os_cwd@PAGEOFF
    b Ljit_save_address
Ljit_abi_49:
    adrp x24, _vpp_native_os_mkstemp@PAGE
    add x24, x24, _vpp_native_os_mkstemp@PAGEOFF
    b Ljit_save_address
Ljit_abi_50:
    adrp x24, _vpp_native_os_rename@PAGE
    add x24, x24, _vpp_native_os_rename@PAGEOFF
    b Ljit_save_address
Ljit_abi_53:
    adrp x24, _vpp_native_os_stat@PAGE
    add x24, x24, _vpp_native_os_stat@PAGEOFF
    b Ljit_save_address
Ljit_abi_54:
    adrp x24, _vpp_native_os_lstat@PAGE
    add x24, x24, _vpp_native_os_lstat@PAGEOFF
    b Ljit_save_address
Ljit_abi_55:
    adrp x24, _vpp_native_os_access_exec@PAGE
    add x24, x24, _vpp_native_os_access_exec@PAGEOFF
    b Ljit_save_address
Ljit_abi_56:
    adrp x24, _vpp_native_os_unlink@PAGE
    add x24, x24, _vpp_native_os_unlink@PAGEOFF
    b Ljit_save_address
Ljit_abi_57:
    adrp x24, _vpp_native_os_env_copy@PAGE
    add x24, x24, _vpp_native_os_env_copy@PAGEOFF
    b Ljit_save_address
Ljit_abi_58:
    adrp x24, _vpp_native_os_executable_path@PAGE
    add x24, x24, _vpp_native_os_executable_path@PAGEOFF
    b Ljit_save_address
Ljit_abi_59:
    adrp x24, _vpp_native_os_mkdir@PAGE
    add x24, x24, _vpp_native_os_mkdir@PAGEOFF
    b Ljit_save_address
Ljit_abi_60:
    adrp x24, _vpp_native_os_fstat@PAGE
    add x24, x24, _vpp_native_os_fstat@PAGEOFF
    b Ljit_save_address
Ljit_abi_65:
    adrp x24, _vpp_native_f64_from_i32@PAGE
    add x24, x24, _vpp_native_f64_from_i32@PAGEOFF
    b Ljit_save_address
Ljit_abi_66:
    adrp x24, _vpp_native_f64_binary@PAGE
    add x24, x24, _vpp_native_f64_binary@PAGEOFF
    b Ljit_save_address
Ljit_abi_67:
    adrp x24, _vpp_native_f64_compare@PAGE
    add x24, x24, _vpp_native_f64_compare@PAGEOFF
    b Ljit_save_address
Ljit_abi_68:
    adrp x24, _vpp_native_f64_to_i32@PAGE
    add x24, x24, _vpp_native_f64_to_i32@PAGEOFF
    b Ljit_save_address
Ljit_abi_69:
    adrp x24, _vpp_native_f64_parse@PAGE
    add x24, x24, _vpp_native_f64_parse@PAGEOFF
    b Ljit_save_address
Ljit_abi_70:
    adrp x24, _vpp_native_f64_text@PAGE
    add x24, x24, _vpp_native_f64_text@PAGEOFF
    b Ljit_save_address
Ljit_abi_74:
    adrp x24, _vpp_native_os_identity@PAGE
    add x24, x24, _vpp_native_os_identity@PAGEOFF
    b Ljit_save_address
Ljit_abi_75:
    adrp x24, _vpp_native_os_directory@PAGE
    add x24, x24, _vpp_native_os_directory@PAGEOFF
    b Ljit_save_address
Ljit_abi_78:
    adrp x24, _vpp_native_os_thread_cpu_clock@PAGE
    add x24, x24, _vpp_native_os_thread_cpu_clock@PAGEOFF
    b Ljit_save_address
Ljit_abi_81:
    adrp x24, _vpp_native_os_fchmod@PAGE
    add x24, x24, _vpp_native_os_fchmod@PAGEOFF
    b Ljit_save_address
Ljit_abi_82:
    adrp x24, _vpp_native_memory_zero@PAGE
    add x24, x24, _vpp_native_memory_zero@PAGEOFF
    b Ljit_save_address
Ljit_abi_85:
    adrp x24, _vpp_native_memory_copy@PAGE
    add x24, x24, _vpp_native_memory_copy@PAGEOFF
    b Ljit_save_address
Ljit_abi_86:
    adrp x24, _vpp_native_memory_ascii_prefix@PAGE
    add x24, x24, _vpp_native_memory_ascii_prefix@PAGEOFF
    b Ljit_save_address
Ljit_abi_87:
    adrp x24, _vpp_native_os_seek@PAGE
    add x24, x24, _vpp_native_os_seek@PAGEOFF
    b Ljit_save_address
Ljit_abi_88:
    adrp x24, _vpp_native_jit_service@PAGE
    add x24, x24, _vpp_native_jit_service@PAGEOFF
    b Ljit_save_address
Ljit_save_address:
    mov w0, w21
    mov w1, #0
    mov w2, w24
    bl _vpp_native_bytes_store_i32
    cbnz w0, Ljit_invalid
    mov w0, w21
    mov w1, #4
    lsr x2, x24, #32
    bl _vpp_native_bytes_store_i32
    b Ljit_done
Ljit_invalid:
    mov w0, #-1
    b Ljit_done
Ljit_resource:
    mov w0, #-2
Ljit_done:
    cmp w19, #22
    b.hi Ljit_trace_return
    movz w9, #0x042a
    movk w9, #0x65, lsl #16
    lsr w9, w9, w19
    tbz w9, #0, Ljit_trace_return
    str w0, [sp, #120]
    sxtw x4, w0
    mov w1, w19
    sxtw x2, w20
    sxtw x3, w21
    VPP_RESOURCE_TRACE jit_end
    ldr w0, [sp, #120]
    b Ljit_trace_return
Ljit_trace_gc_begin:
    mov w1, w19
    mov w2, w20
    mov w3, w21
    mov x4, #0
    VPP_RESOURCE_TRACE gc_begin
    mov w0, #0
    b Ljit_trace_return
Ljit_trace_gc_end:
    mov w1, w19
    mov w2, w20
    mov w3, w21
    mov x4, #0
    VPP_RESOURCE_TRACE gc_end
    mov w0, #0
Ljit_trace_return:
    ldp x25, x26, [sp, #64]
    ldp x23, x24, [sp, #48]
    ldp x21, x22, [sp, #32]
    ldp x19, x20, [sp, #16]
    ldp x29, x30, [sp], #128
    ret
// Walk at instruction granularity: covers every cache line without reading
// CTR_EL0, which is not available to ordinary processes on Apple silicon.
_vpp_jit_flush_cache_internal:
    and x12, x0, #-4
    add x13, x0, x1
Ljit_clean_data:
    dc cvau, x12
    add x12, x12, #4
    cmp x12, x13
    b.lo Ljit_clean_data
    dsb ish
    and x12, x0, #-4
Ljit_invalidate_instruction:
    ic ivau, x12
    add x12, x12, #4
    cmp x12, x13
    b.lo Ljit_invalidate_instruction
    dsb ish
    isb
    ret
// Host-only segmented table. A segment contains 64 stable 48-byte slots
// followed by a next pointer and reserved-slot count. Offset 28 stores the
// slot index, 32 owns the arena, and 40 links the FIFO.
// The lock protects registry metadata only; executing code never holds it.
_vpp_jit_lock_internal:
    adrp x9, _vpp_jit_lock@PAGE
    add x9, x9, _vpp_jit_lock@PAGEOFF
1:  ldaxr w10, [x9]
    cbnz w10, 2f
    mov w10, #1
    stxr w11, w10, [x9]
    cbnz w11, 1b
    ret
2:  clrex
    yield
    b 1b
_vpp_jit_unlock_internal:
    adrp x9, _vpp_jit_lock@PAGE
    add x9, x9, _vpp_jit_lock@PAGEOFF
    stlr wzr, [x9]
    ret

// Reserve an ID and pop a FIFO slot. IDs remain positive raw i32 values.
_vpp_jit_reserve_slot_internal:
    stp x19, x20, [sp, #-32]!
    stp x21, x30, [sp, #16]
    bl _vpp_native_memory_base
    cbz x0, Ljit_reserve_failed
    mov x19, x0
    // A failed guest cleanup must not permanently strand its mapping.
    adrp x9, _vpp_jit_orphan_count@PAGE
    ldr w9, [x9, _vpp_jit_orphan_count@PAGEOFF]
    cbz w9, 1f
    bl _vpp_jit_reap_orphans_internal
1:
    bl _vpp_jit_lock_internal
    adrp x20, _vpp_jit_next@PAGE
    add x20, x20, _vpp_jit_next@PAGEOFF
    ldr w9, [x20]
    mov w10, #0x7fffffff
    cmp w9, w10
    b.eq Ljit_reserve_unlock_failed
    adrp x21, _vpp_jit_free_head@PAGE
    add x21, x21, _vpp_jit_free_head@PAGEOFF
    ldr x0, [x21]
    cbnz x0, Ljit_reserve_pop
    mov x0, #0
    mov x1, #3088
    mov w2, #3
    mov w3, #0x1002
    mov x4, #-1
    mov x5, #0
    bl _mmap
    cmn x0, #1
    b.eq Ljit_reserve_unlock_failed
    adrp x9, _vpp_jit_segments@PAGE
    add x9, x9, _vpp_jit_segments@PAGEOFF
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
Ljit_reserve_pop:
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
    bl _vpp_jit_unlock_internal
    b Ljit_reserve_done
Ljit_reserve_unlock_failed:
    bl _vpp_jit_unlock_internal
Ljit_reserve_failed:
    mov x0, #0
Ljit_reserve_done:
    ldp x21, x30, [sp, #16]
    ldp x19, x20, [sp], #32
    ret

_vpp_jit_free_slot_internal:
    stp x19, x30, [sp, #-16]!
    mov x19, x0
    bl _vpp_jit_lock_internal
    mov x0, x19
    bl _vpp_jit_free_slot_locked_internal
    bl _vpp_jit_unlock_internal
    ldp x19, x30, [sp], #16
    ret

// Caller owns the registry lock and supplies the record in x0.
_vpp_jit_free_slot_locked_internal:
    ldr w11, [x0, #28]
    mov w12, #48
    umull x12, w11, w12
    sub x12, x0, x12
    ldr w10, [x12, #3080]
    sub w10, w10, #1
    str w10, [x12, #3080]
    stp xzr, xzr, [x0]
    stp xzr, xzr, [x0, #16]
    str w11, [x0, #28]
    stp xzr, xzr, [x0, #32]
    adrp x9, _vpp_jit_free_head@PAGE
    add x9, x9, _vpp_jit_free_head@PAGEOFF
    ldr x10, [x9, #8]
    cbz x10, 1f
    str x0, [x10, #40]
    b 2f
1:  str x0, [x9]
2:  str x0, [x9, #8]
    ret

// Detach an unreleased mapping from a departing arena. A later reservation
// retries munmap before returning its slot to the free list.
_vpp_jit_orphan_slot_internal:
    stp x19, x20, [sp, #-32]!
    stp x21, x30, [sp, #16]
    mov x19, x0
    ldr w20, [x19, #16]
    ldr w21, [x19, #24]
    bl _vpp_jit_lock_internal
    str xzr, [x19, #32]
    adrp x9, _vpp_jit_orphan_count@PAGE
    ldr w10, [x9, _vpp_jit_orphan_count@PAGEOFF]
    add w10, w10, #1
    str w10, [x9, _vpp_jit_orphan_count@PAGEOFF]
    bl _vpp_jit_unlock_internal
    mov w1, #3
    mov w2, w20
    mov w3, w21
    mov x4, #-2
    VPP_RESOURCE_TRACE jit_orphan
    ldp x21, x30, [sp, #16]
    ldp x19, x20, [sp], #32
    ret

// Orphans have no guest-visible owner. Sweep them under the registry lock so
// concurrent reservations cannot reuse a record while munmap is in flight.
_vpp_jit_reap_orphans_internal:
    stp x19, x20, [sp, #-64]!
    stp x21, x22, [sp, #16]
    stp x23, x30, [sp, #32]
    mov w22, #0
    mov w23, #0
    bl _vpp_jit_lock_internal
    adrp x9, _vpp_jit_segments@PAGE
    ldr x19, [x9, _vpp_jit_segments@PAGEOFF]
Ljit_reap_segment:
    cbz x19, Ljit_reap_done
    mov x20, x19
    mov w21, #64
Ljit_reap_slot:
    ldr x9, [x20, #32]
    cbnz x9, Ljit_reap_next
    ldr w9, [x20, #16]
    cbz w9, Ljit_reap_next
    ldr x0, [x20]
    ldr w1, [x20, #24]
    cbnz w1, 1f
    ldr w1, [x20, #8]
1:  bl _munmap
    str w0, [sp, #48]
    sxtw x4, w0
    mov w1, #3
    ldr w2, [x20, #16]
    ldr w3, [x20, #24]
    cbnz w3, 3f
    ldr w3, [x20, #8]
3:  VPP_RESOURCE_TRACE jit_reap_slot
    ldr w0, [sp, #48]
    cbz w0, 2f
    add w23, w23, #1
    b Ljit_reap_next
2:  add w22, w22, #1
    mov x0, x20
    bl _vpp_jit_free_slot_locked_internal
    adrp x9, _vpp_jit_orphan_count@PAGE
    ldr w10, [x9, _vpp_jit_orphan_count@PAGEOFF]
    sub w10, w10, #1
    str w10, [x9, _vpp_jit_orphan_count@PAGEOFF]
Ljit_reap_next:
    add x20, x20, #48
    subs w21, w21, #1
    b.ne Ljit_reap_slot
    ldr x19, [x19, #3072]
    b Ljit_reap_segment
Ljit_reap_done:
    bl _vpp_jit_unlock_internal
    orr w9, w22, w23
    cbz w9, 1f
    mov w1, #3
    mov w2, w22
    mov w3, w23
    mov x4, #0
    VPP_RESOURCE_TRACE jit_reap
1:
    ldp x23, x30, [sp, #32]
    ldp x21, x22, [sp, #16]
    ldp x19, x20, [sp], #64
    ret

// w0 = ID, or zero to find any mapping of the current arena for cleanup.
_vpp_jit_find_owned_internal:
    stp x19, x20, [sp, #-32]!
    str x30, [sp, #16]
    mov w19, w0
    bl _vpp_native_memory_current
    cbz x0, Ljit_find_missing
    mov x20, x0
    bl _vpp_jit_lock_internal
    adrp x9, _vpp_jit_segments@PAGE
    ldr x9, [x9, _vpp_jit_segments@PAGEOFF]
Ljit_find_segment:
    cbz x9, Ljit_find_unlock_missing
    ldr w10, [x9, #3080]
    cbz w10, Ljit_find_next_segment
    mov x0, x9
    mov w10, #64
Ljit_find_record:
    ldr x11, [x0, #32]
    cmp x11, x20
    b.ne 1f
    ldr w11, [x0, #16]
    cbz w19, Ljit_find_return
    cmp w11, w19
    b.eq Ljit_find_return
1:  add x0, x0, #48
    subs w10, w10, #1
    b.ne Ljit_find_record
Ljit_find_next_segment:
    ldr x9, [x9, #3072]
    b Ljit_find_segment
Ljit_find_unlock_missing:
    mov x0, #0
Ljit_find_return:
    bl _vpp_jit_unlock_internal
    b Ljit_find_done
Ljit_find_missing:
    mov x0, #0
Ljit_find_done:
    ldr x30, [sp, #16]
    ldp x19, x20, [sp], #32
    ret

// Internal dynamic bridge lookup; the image belongs to the current arena.
.globl _vpp_native_jit_image
_vpp_native_jit_image:
    cmp w0, #0
    b.le Ljit_image_missing
    stp x29, x30, [sp, #-16]!
    bl _vpp_jit_find_owned_internal
    ldp x29, x30, [sp], #16
    cbz x0, Ljit_image_missing
    ldr w9, [x0, #20]
    cmp w9, #5
    b.ne Ljit_image_missing
    ldr w1, [x0, #8]
    ldr x0, [x0]
    ret
Ljit_image_missing:
    mov x0, #0
    mov w1, #0
    ret
.globl _vpp_native_jit_guest_begin
_vpp_native_jit_guest_begin:
    // Arena identity already separates the guest from its parent.
    ret
.globl _vpp_native_jit_guest_end
_vpp_native_jit_guest_end:
    stp x19, x30, [sp, #-16]!
Ljit_guest_cleanup:
    mov w0, #0
    bl _vpp_jit_find_owned_internal
    cbz x0, Ljit_guest_done
    mov x19, x0
    mov w1, #3
    ldr w2, [x19, #16]
    ldr w3, [x19, #24]
    mov x4, #0
    VPP_RESOURCE_TRACE jit_cleanup
    ldr w1, [x19, #16]
    mov w0, #3
    mov w2, #0
    bl _vpp_native_jit_service
    cbz w0, Ljit_guest_cleanup
    mov x0, x19
    bl _vpp_jit_orphan_slot_internal
    b Ljit_guest_cleanup
Ljit_guest_done:
    ldp x19, x30, [sp], #16
    ret
.zerofill __DATA,__bss,_vpp_jit_segments,8,3
.zerofill __DATA,__bss,_vpp_jit_free_head,16,3
.zerofill __DATA,__bss,_vpp_jit_next,4,2
.zerofill __DATA,__bss,_vpp_jit_lock,4,2
.zerofill __DATA,__bss,_vpp_jit_orphan_count,4,2
