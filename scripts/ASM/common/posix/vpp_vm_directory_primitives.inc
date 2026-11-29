// The native host maps the expanded arena on all supported targets.
#define VM_DIR_X86_ARENA 269489152
// ABI i32: identity(loại), directory(lệnh, điều khiển, dữ liệu). Lệnh: 0 mở(đường, ô16), 1 đọc(ô16,
// đệm8192), 2 đóng(ô16), 3 xóa thư mục(đường), 4 tạo thư mục(đường, 0777). Con trỏ DIR giữ tại đây;
// V++ giải mã bản ghi. Lệnh 5 đọc liên kết (đường, đệm4096); 6 trả nền tảng (0 Darwin, 1 Linux), 7 realpath Darwin.
// Native hosts: lệnh 6 với đối số thứ hai bằng 1 trả giới hạn heap mở rộng.
#if defined(__APPLE__)
#define VM_DIR_SYM(x) _##x
#define VM_DIR_LIB(x) _##x
#else
#define VM_DIR_SYM(x) x
#define VM_DIR_LIB(x) x@PLT
#endif
.text
#if defined(__aarch64__) || defined(__arm64__)
.globl VM_DIR_SYM(vpp_native_os_identity)
VM_DIR_SYM(vpp_native_os_identity):
    cmp w0, #5
    b.hi Lvm_dinh_danh_sai_bat
#if defined(__APPLE__)
    mov x16, #20              // getpid
    cbz w0, 1f
    mov x16, #39              // getppid
    cmp w0, #1
    b.eq 1f
    mov x16, #24              // getuid
    cmp w0, #2
    b.eq 1f
    mov x16, #25              // geteuid
    cmp w0, #3
    b.eq 1f
    mov x16, #47              // getgid
    cmp w0, #4
    b.eq 1f
    mov x16, #43              // getegid
1:  svc #0x80
    b.cc 2f
    neg w0, w0
#else
    mov x8, #172
    cbz w0, 1f
    mov x8, #173
    cmp w0, #1
    b.eq 1f
    mov x8, #174              // getuid
    cmp w0, #2
    b.eq 1f
    mov x8, #175              // geteuid
    cmp w0, #3
    b.eq 1f
    mov x8, #176              // getgid
    cmp w0, #4
    b.eq 1f
    mov x8, #177              // getegid
1:  svc #0
#endif
2:  ret
Lvm_dinh_danh_sai_bat:
    mov w0, #-22
    ret

.macro VM_VAO_THU_MUC
    stp x19, x20, [sp, #-80]!
    stp x21, x22, [sp, #16]
    stp x23, x30, [sp, #32]
    mov w19, w0
    mov w20, w1
    mov w22, w2
    bl VM_DIR_SYM(vpp_native_memory_base)
    mov x21, x0
    cbz x21, Lvm_thu_muc_sai_bat
.endm
.macro VM_TRA_THU_MUC
    ldp x23, x30, [sp, #32]
    ldp x21, x22, [sp, #16]
    ldp x19, x20, [sp], #80
    ret
.endm
.globl VM_DIR_SYM(vpp_native_os_directory)
VM_DIR_SYM(vpp_native_os_directory):
    VM_VAO_THU_MUC
    cmp w19, #9
    b.eq Lvm_pwrite_arm
    cmp w19, #10
    b.eq Lvm_fsync_arm
    cmp w19, #11
    b.eq Lvm_dirsync_arm
    cmp w19, #12
    b.eq Lvm_lock_arm
    cmp w19, #13
    b.eq Lvm_link_arm
    cmp w19, #7
    b.hi Lvm_thu_muc_sai_bat
    cmp w19, #6
    b.ne 1f
#if defined(__APPLE__) || defined(__linux__)
    cmp w20, #1
    b.ne 2f
    mov w0, #(120000000 & 0xffff)
    movk w0, #(120000000 >> 16), lsl #16
    VM_TRA_THU_MUC
2:
#endif
#if defined(__APPLE__)
    mov w0, #0
#else
    mov w0, #1
#endif
    VM_TRA_THU_MUC
1:
    cbz w19, Lvm_thu_muc_duong_bat
    cmp w19, #3
    b.hs Lvm_thu_muc_duong_bat
// Khối điều khiển giữ mã tài nguyên OS đủ 64 bit và cờ còn hoạt động.
    tbnz w20, #31, Lvm_thu_muc_sai_bat
    tst w20, #7
    b.ne Lvm_thu_muc_sai_bat
    mov w10, #0x13f0
    movk w10, #0x1010, lsl #16
    cmp w20, w10
    b.hi Lvm_thu_muc_sai_bat
    add x23, x21, w20, uxtw
    ldr w10, [x23, #8]
    mov w11, #0x4944
    movk w11, #0x4452, lsl #16
    cmp w10, w11
    b.ne Lvm_thu_muc_da_dong_bat
    cmp w19, #2
    b.eq Lvm_thu_muc_dong_bat
    tbnz w22, #31, Lvm_thu_muc_sai_bat
    mov w10, #0xf400           // Kích thước vùng nhớ trừ 8192 = 0x80ff400
    movk w10, #0x100f, lsl #16
    cmp w22, w10
    b.hi Lvm_thu_muc_sai_bat
    add x22, x21, w22, uxtw
#if defined(__APPLE__)
    bl ___error
    str wzr, [x0]
    ldr x0, [x23]
    bl _readdir
    cbz x0, Lvm_thu_muc_errno_bat // errno=0 phân biệt hết tệp với lỗi
    ldrh w19, [x0, #16]
    cmp w19, #22
    b.lo Lvm_thu_muc_nhap_xuat_bat
    cmp w19, #1048
    b.hi Lvm_thu_muc_nhap_xuat_bat
    mov x1, x0
    mov x0, x22
    uxtw x2, w19
    bl _memcpy                // Chép byte dirent, V++ giải mã
    mov w0, w19
#else
    ldr x0, [x23]
    mov x1, x22
    mov x2, #8192
    mov x8, #61               // getdents64
    svc #0
#endif
    VM_TRA_THU_MUC
Lvm_thu_muc_dong_bat:
    ldr x0, [x23]
    str wzr, [x23, #8]       // Thu hồi ngay cả khi đóng tài nguyên OS thất bại
    str xzr, [x23]
#if defined(__APPLE__)
    bl _closedir
    cbnz w0, Lvm_thu_muc_errno_bat
#else
    mov x8, #57
    svc #0
#endif
    VM_TRA_THU_MUC
// Durability commands: 9 pwrite([fd,count,offset64,bytes]), 10 fsync(fd),
// 11 fsync an opened directory. Return bytes/status or negative OS errno.
Lvm_pwrite_arm:
    mov w10, #0x13f0
    movk w10, #0x1010, lsl #16
    cmp w20, w10
    b.hi Lvm_thu_muc_sai_bat
    add x23, x21, w20, uxtw
    ldr w0, [x23]
    ldr w2, [x23, #4]
    cbz w2, Lvm_thu_muc_sai_bat
    cmp w2, #16, lsl #12
    b.hi Lvm_thu_muc_sai_bat
    sub w10, w10, w20
    cmp w2, w10
    b.hi Lvm_thu_muc_sai_bat
    ldr x3, [x23, #8]
    tbnz x3, #63, Lvm_thu_muc_sai_bat
    add x1, x23, #16
#if defined(__APPLE__)
    mov x16, #154
    svc #0x80
    b.cc 1f
    neg w0, w0
1:
#else
    mov x8, #68
    svc #0
#endif
    VM_TRA_THU_MUC
Lvm_fsync_arm:
    mov w0, w20
#if defined(__APPLE__)
    mov x16, #95
    svc #0x80
    b.cc 1f
    neg w0, w0
1:
#else
    mov x8, #82
    svc #0
#endif
    VM_TRA_THU_MUC
Lvm_dirsync_arm:
    mov w10, #0x400
    movk w10, #0x1010, lsl #16
    cmp w20, w10
    b.hi Lvm_thu_muc_sai_bat
    add x20, x21, w20, uxtw
    mov x9, x20
    mov w10, #4096
1:  ldrb w11, [x9], #1
    cbz w11, 2f
    subs w10, w10, #1
    b.ne 1b
    b Lvm_thu_muc_sai_bat
2:
#if defined(__APPLE__)
    mov x0, x20
    mov x1, #0x1100000        // O_DIRECTORY | O_CLOEXEC
    mov x2, #0
    mov x16, #5
    svc #0x80
    b.cs 3f
    mov w23, w0
    mov x16, #95
    svc #0x80
    b.cc 4f
    neg w0, w0
4:  mov w20, w0
    mov w0, w23
    mov x16, #6
    svc #0x80
    b.cc 5f
    neg w0, w0
5:  cbz w20, 6f
    mov w0, w20
6:  VM_TRA_THU_MUC
3:  neg w0, w0
#else
    mov x0, #-100
    mov x1, x20
    mov x2, #0x80000          // ARM64 O_DIRECTORY | O_CLOEXEC
    orr x2, x2, #0x4000
    mov x3, #0
    mov x8, #56
    svc #0
    tbnz x0, #63, 6f
    mov w23, w0
    mov x8, #82
    svc #0
    mov w20, w0
    mov w0, w23
    mov x8, #57
    svc #0
    cbz w20, 6f
    mov w0, w20
6:
#endif
    VM_TRA_THU_MUC

// Exclusive, nonblocking lock on the original open file description.
Lvm_lock_arm:
    mov w0, w20
    mov w1, #6
#if defined(__APPLE__)
    mov x16, #131
    svc #0x80
    b.cc 1f
    neg w0, w0
1:
#else
    mov x8, #32
    svc #0
#endif
    VM_TRA_THU_MUC
// Validate both NUL-terminated paths before passing them to the OS.
Lvm_link_arm:
    mov w10, #0x400
    movk w10, #0x1010, lsl #16
    cmp w20, w10
    b.hi Lvm_thu_muc_sai_bat
    cmp w22, w10
    b.hi Lvm_thu_muc_sai_bat
    add x20, x21, w20, uxtw
    add x22, x21, w22, uxtw
    mov x9, x20
    mov w10, #4096
1:  ldrb w11, [x9], #1
    cbz w11, 2f
    subs w10, w10, #1
    b.ne 1b
    b Lvm_thu_muc_sai_bat
2:  mov x9, x22
    mov w10, #4096
3:  ldrb w11, [x9], #1
    cbz w11, 4f
    subs w10, w10, #1
    b.ne 3b
    b Lvm_thu_muc_sai_bat
4:
#if defined(__APPLE__)
    mov x0, x20
    mov x1, x22
    mov x16, #9
    svc #0x80
    b.cc 5f
    neg w0, w0
5:
#else
    mov x0, #-100
    mov x1, x20
    mov x2, #-100
    mov x3, x22
    mov x4, #0
    mov x8, #37
    svc #0
#endif
    VM_TRA_THU_MUC

Lvm_thu_muc_duong_bat:
    tbnz w20, #31, Lvm_thu_muc_sai_bat
    mov w10, #0x400
    movk w10, #0x1010, lsl #16 // Kích thước vùng nhớ trừ 4096
    cmp w20, w10
    b.hi Lvm_thu_muc_sai_bat
    add x20, x21, w20, uxtw
    cmp w19, #5
    b.eq Lvm_thu_muc_doc_lien_ket_bat
    cmp w19, #7
    b.eq Lvm_thu_muc_doc_lien_ket_bat
    cmp w19, #4
    b.eq Lvm_thu_muc_tao_thu_muc_bat
    cmp w19, #3
    b.eq Lvm_thu_muc_xoa_bat
    tbnz w22, #31, Lvm_thu_muc_sai_bat
    tst w22, #7
    b.ne Lvm_thu_muc_sai_bat
    mov w10, #0x13f0
    movk w10, #0x1010, lsl #16
    cmp w22, w10
    b.hi Lvm_thu_muc_sai_bat
    add x23, x21, w22, uxtw
    str wzr, [x23, #8]
#if defined(__APPLE__)
    mov x0, x20
    mov w1, #0
    mov x2, #4096
    bl _memchr
    cbz x0, Lvm_thu_muc_sai_bat
    mov x0, x20
    bl _opendir
    cbz x0, Lvm_thu_muc_errno_bat
#else
    mov x0, #-100
    mov x1, x20
    mov x2, #0x90000          // O_DIRECTORY | O_CLOEXEC
    mov x3, #0
    mov x8, #56               // openat
    svc #0
    tbnz x0, #63, Lvm_thu_muc_tra_ve_bat
#endif
    str x0, [x23]
    mov w10, #0x4944
    movk w10, #0x4452, lsl #16
    str w10, [x23, #8]
    mov w0, #0
Lvm_thu_muc_tra_ve_bat:
    VM_TRA_THU_MUC
Lvm_thu_muc_doc_lien_ket_bat:
    cmp w22, w10
    b.hi Lvm_thu_muc_sai_bat
    mov x9, x20
    mov w10, #4096
1:  ldrb w11, [x9], #1
    cbz w11, 2f
    subs w10, w10, #1
    b.ne 1b
    b Lvm_thu_muc_sai_bat
2:  add x22, x21, w22, uxtw
#if defined(__APPLE__)
    cmp w19, #7
    b.ne 3f
    mov x0, x20
    mov x1, x22
    bl _realpath
    cbz x0, Lvm_thu_muc_errno_bat
    mov w0, #0
4:  ldrb w10, [x22, w0, uxtw]
    cbz w10, Lvm_thu_muc_tra_ve_bat
    add w0, w0, #1
    cmp w0, #4096
    b.lo 4b
    b Lvm_thu_muc_nhap_xuat_bat
3:  mov x0, x20
    mov x1, x22
    mov x2, #4096
    mov x16, #58             // readlink
    svc #0x80
    b.cc Lvm_thu_muc_tra_ve_bat
    neg w0, w0
#else
    cmp w19, #7
    b.eq Lvm_thu_muc_sai_bat
    mov x0, #-100
    mov x1, x20
    mov x2, x22
    mov x3, #4096
    mov x8, #78              // readlinkat
    svc #0
#endif
    VM_TRA_THU_MUC
Lvm_thu_muc_xoa_bat:
#if defined(__APPLE__)
    mov x0, x20
    mov x16, #137             // rmdir
    svc #0x80
    b.cc Lvm_thu_muc_tra_ve_bat
    neg w0, w0
#else
    mov x0, #-100
    mov x1, x20
    mov x2, #512              // AT_REMOVEDIR
    mov x8, #35               // unlinkat
    svc #0
#endif
    VM_TRA_THU_MUC
Lvm_thu_muc_tao_thu_muc_bat:
#if defined(__APPLE__)
    mov x0, x20
    mov x1, #511
    mov x16, #136             // mkdir với quyền 0777, chịu ảnh hưởng umask
    svc #0x80
    b.cc Lvm_thu_muc_tra_ve_bat
    neg w0, w0
#else
    mov x0, #-100
    mov x1, x20
    mov x2, #511
    mov x8, #34               // mkdirat
    svc #0
#endif
    VM_TRA_THU_MUC
#if defined(__APPLE__)
Lvm_thu_muc_errno_bat:
    bl ___error
    ldr w0, [x0]
    neg w0, w0
    VM_TRA_THU_MUC
#endif
Lvm_thu_muc_da_dong_bat:
    mov w0, #-9
    VM_TRA_THU_MUC
Lvm_thu_muc_sai_bat:
    mov w0, #-22
    VM_TRA_THU_MUC
Lvm_thu_muc_nhap_xuat_bat:
    mov w0, #-5
    VM_TRA_THU_MUC

#elif defined(__x86_64__)
.globl VM_DIR_SYM(vpp_native_os_identity)
VM_DIR_SYM(vpp_native_os_identity):
    cmpl $5, %edi
    ja Lvm_dinh_danh_sai_x86
#if defined(__APPLE__)
    movl $0x2000014, %eax
    testl %edi, %edi
    jz 1f
    movl $0x2000027, %eax
    cmpl $1, %edi
    je 1f
    movl $0x2000018, %eax     // getuid
    cmpl $2, %edi
    je 1f
    movl $0x2000019, %eax     // geteuid
    cmpl $3, %edi
    je 1f
    movl $0x200002f, %eax     // getgid
    cmpl $4, %edi
    je 1f
    movl $0x200002b, %eax     // getegid
1:  syscall
    jnc 2f
    negl %eax
#else
    movl $39, %eax
    testl %edi, %edi
    jz 1f
    movl $110, %eax
    cmpl $1, %edi
    je 1f
    movl $102, %eax          // getuid
    cmpl $2, %edi
    je 1f
    movl $107, %eax          // geteuid
    cmpl $3, %edi
    je 1f
    movl $104, %eax          // getgid
    cmpl $4, %edi
    je 1f
    movl $108, %eax          // getegid
1:  syscall
#endif
2:  ret
Lvm_dinh_danh_sai_x86:
    movl $-22, %eax
    ret

.macro VM_VAO_THU_MUC
    pushq %rbp
    movq %rsp, %rbp
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    subq $32, %rsp
    movl %edi, -36(%rbp)
    movl %esi, -40(%rbp)
    movl %edx, -44(%rbp)
    call VM_DIR_SYM(vpp_native_memory_base)
    movq %rax, %r12
    testq %r12, %r12
    jz Lvm_thu_muc_sai_x86
    movl -36(%rbp), %r15d
    movl -40(%rbp), %r13d
    movl -44(%rbp), %r14d
.endm
.macro VM_TRA_THU_MUC
    leaq -32(%rbp), %rsp
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    leave
    ret
.endm
.globl VM_DIR_SYM(vpp_native_os_directory)
VM_DIR_SYM(vpp_native_os_directory):
    VM_VAO_THU_MUC
    cmpl $9, %r15d
    je Lvm_pwrite_x86
    cmpl $10, %r15d
    je Lvm_fsync_x86
    cmpl $11, %r15d
    je Lvm_dirsync_x86
    cmpl $12, %r15d
    je Lvm_lock_x86
    cmpl $13, %r15d
    je Lvm_link_x86
    cmpl $7, %r15d
    ja Lvm_thu_muc_sai_x86
    cmpl $6, %r15d
    jne 1f
    cmpl $1, %r13d
    jne 2f
    movl $120000000, %eax
    VM_TRA_THU_MUC
2:
#if defined(__APPLE__)
    xorl %eax, %eax
#else
    movl $1, %eax
#endif
    VM_TRA_THU_MUC
1:
    testl %r15d, %r15d
    jz Lvm_thu_muc_duong_x86
    cmpl $3, %r15d
    jae Lvm_thu_muc_duong_x86
    cmpl $(VM_DIR_X86_ARENA - 16), %r13d
    ja Lvm_thu_muc_sai_x86
    testl $7, %r13d
    jnz Lvm_thu_muc_sai_x86
    addq %r12, %r13
    cmpl $0x44524944, 8(%r13)
    jne Lvm_thu_muc_da_dong_x86
    cmpl $2, %r15d
    je Lvm_thu_muc_dong_x86
    cmpl $(VM_DIR_X86_ARENA - 8192), %r14d
    ja Lvm_thu_muc_sai_x86
    addq %r12, %r14
#if defined(__APPLE__)
    call VM_DIR_LIB(__error)
    movl $0, (%rax)
    movq (%r13), %rdi
    call VM_DIR_LIB(readdir)
    testq %rax, %rax
    jz Lvm_thu_muc_errno_x86
    movzwl 16(%rax), %r15d
    cmpl $22, %r15d
    jb Lvm_thu_muc_nhap_xuat_x86
    cmpl $1048, %r15d
    ja Lvm_thu_muc_nhap_xuat_x86
    movq %rax, %rsi
    movq %r14, %rdi
    movl %r15d, %edx
    call VM_DIR_LIB(memcpy)
    movl %r15d, %eax
#else
    movq (%r13), %rdi
    movq %r14, %rsi
    movl $8192, %edx
    movl $217, %eax
    syscall
#endif
    VM_TRA_THU_MUC
Lvm_thu_muc_dong_x86:
    movq (%r13), %rdi
    movl $0, 8(%r13)
    movq $0, (%r13)
#if defined(__APPLE__)
    call VM_DIR_LIB(closedir)
    testl %eax, %eax
    jnz Lvm_thu_muc_errno_x86
#else
    movl $3, %eax
    syscall
#endif
    VM_TRA_THU_MUC
// Durability commands share the validated arena and return negative errno.
Lvm_pwrite_x86:
    cmpl $(269489152 - 16), %r13d
    ja Lvm_thu_muc_sai_x86
    leaq (%r12,%r13), %r14
    movl (%r14), %edi
    movl 4(%r14), %edx
    testl %edx, %edx
    jz Lvm_thu_muc_sai_x86
    cmpl $65536, %edx
    ja Lvm_thu_muc_sai_x86
    movl $(269489152 - 16), %eax
    subl %r13d, %eax
    cmpl %eax, %edx
    ja Lvm_thu_muc_sai_x86
    movq 8(%r14), %r10
    testq %r10, %r10
    js Lvm_thu_muc_sai_x86
    leaq 16(%r14), %rsi
#if defined(__APPLE__)
    movl $0x200009a, %eax
    syscall
    jnc 1f
    negl %eax
1:
#else
    movl $18, %eax
    syscall
#endif
    VM_TRA_THU_MUC
Lvm_fsync_x86:
    movl %r13d, %edi
#if defined(__APPLE__)
    movl $0x200005f, %eax
    syscall
    jnc 1f
    negl %eax
1:
#else
    movl $74, %eax
    syscall
#endif
    VM_TRA_THU_MUC
Lvm_dirsync_x86:
    cmpl $(269489152 - 4096), %r13d
    ja Lvm_thu_muc_sai_x86
    leaq (%r12,%r13), %r13
    movq %r13, %rax
    movl $4096, %ecx
1:  cmpb $0, (%rax)
    je 2f
    incq %rax
    decl %ecx
    jnz 1b
    jmp Lvm_thu_muc_sai_x86
2:
#if defined(__APPLE__)
    movq %r13, %rdi
    movl $0x1100000, %esi
    xorl %edx, %edx
    movl $0x2000005, %eax
    syscall
    jc 3f
    movl %eax, %r14d
    movl %eax, %edi
    movl $0x200005f, %eax
    syscall
    jnc 4f
    negl %eax
4:  movl %eax, %r15d
    movl %r14d, %edi
    movl $0x2000006, %eax
    syscall
    jnc 5f
    negl %eax
5:  testl %r15d, %r15d
    jz 6f
    movl %r15d, %eax
6:  VM_TRA_THU_MUC
3:  negl %eax
#else
    movq $-100, %rdi
    movq %r13, %rsi
    movl $0x90000, %edx
    xorl %r10d, %r10d
    movl $257, %eax
    syscall
    testq %rax, %rax
    js 6f
    movl %eax, %r14d
    movl %eax, %edi
    movl $74, %eax
    syscall
    movl %eax, %r15d
    movl %r14d, %edi
    movl $3, %eax
    syscall
    testl %r15d, %r15d
    jz 6f
    movl %r15d, %eax
6:
#endif
    VM_TRA_THU_MUC

Lvm_lock_x86:
    movl %r13d, %edi
    movl $6, %esi
#if defined(__APPLE__)
    movl $0x2000083, %eax
    syscall
    jnc 1f
    negl %eax
1:
#else
    movl $73, %eax
    syscall
#endif
    VM_TRA_THU_MUC
Lvm_link_x86:
    cmpl $(269489152 - 4096), %r13d
    ja Lvm_thu_muc_sai_x86
    cmpl $(269489152 - 4096), %r14d
    ja Lvm_thu_muc_sai_x86
    addq %r12, %r13
    addq %r12, %r14
    movq %r13, %rax
    movl $4096, %ecx
1:
    cmpb $0, (%rax)
    je 2f
    incq %rax
    decl %ecx
    jnz 1b
    jmp Lvm_thu_muc_sai_x86
2:
    movq %r14, %rax
    movl $4096, %ecx
3:
    cmpb $0, (%rax)
    je 4f
    incq %rax
    decl %ecx
    jnz 3b
    jmp Lvm_thu_muc_sai_x86
4:
    movq %r13, %rdi
    movq %r14, %rsi
#if defined(__APPLE__)
    movl $0x2000009, %eax
    syscall
    jnc 5f
    negl %eax
5:
#else
    movl $86, %eax
    syscall
#endif
    VM_TRA_THU_MUC

Lvm_thu_muc_duong_x86:
    cmpl $(VM_DIR_X86_ARENA - 4096), %r13d
    ja Lvm_thu_muc_sai_x86
    addq %r12, %r13
#if !defined(__APPLE__)
// Nhân Linux đọc đường dẫn kết thúc NUL. Kiểm tra đủ 4096 byte nằm trong vùng nhớ trước khi truyền
// con trỏ vào syscall.
    movq %r13, %rax
    movl $4096, %ecx
1:  cmpb $0, (%rax)
    je 2f
    incq %rax
    decl %ecx
    jnz 1b
    jmp Lvm_thu_muc_sai_x86
2:
#endif
    cmpl $5, %r15d
    je Lvm_thu_muc_doc_lien_ket_x86
    cmpl $7, %r15d
    je Lvm_thu_muc_doc_lien_ket_x86
    cmpl $4, %r15d
    je Lvm_thu_muc_tao_thu_muc_x86
    cmpl $3, %r15d
    je Lvm_thu_muc_xoa_x86
    cmpl $(VM_DIR_X86_ARENA - 16), %r14d
    ja Lvm_thu_muc_sai_x86
    testl $7, %r14d
    jnz Lvm_thu_muc_sai_x86
    addq %r12, %r14
    movl $0, 8(%r14)
#if defined(__APPLE__)
    movq %r13, %rdi
    xorl %esi, %esi
    movl $4096, %edx
    call VM_DIR_LIB(memchr)
    testq %rax, %rax
    jz Lvm_thu_muc_sai_x86
    movq %r13, %rdi
    call VM_DIR_LIB(opendir)
    testq %rax, %rax
    jz Lvm_thu_muc_errno_x86
#else
    movl $-100, %edi
    movq %r13, %rsi
    movl $0x90000, %edx
    xorl %r10d, %r10d
    movl $257, %eax
    syscall
    testq %rax, %rax
    js Lvm_thu_muc_tra_ve_x86
#endif
    movq %rax, (%r14)
    movl $0x44524944, 8(%r14)
    xorl %eax, %eax
Lvm_thu_muc_tra_ve_x86:
    VM_TRA_THU_MUC
Lvm_thu_muc_doc_lien_ket_x86:
    cmpl $(VM_DIR_X86_ARENA - 4096), %r14d
    ja Lvm_thu_muc_sai_x86
    movq %r13, %rax
    movl $4096, %ecx
1:  cmpb $0, (%rax)
    je 2f
    incq %rax
    decl %ecx
    jnz 1b
    jmp Lvm_thu_muc_sai_x86
2:  addq %r12, %r14
#if defined(__APPLE__)
    cmpl $7, %r15d
    jne 3f
    movq %r13, %rdi
    movq %r14, %rsi
    call VM_DIR_LIB(realpath)
    testq %rax, %rax
    jz Lvm_thu_muc_errno_x86
    xorl %eax, %eax
4:  cmpb $0, (%r14,%rax)
    je Lvm_thu_muc_tra_ve_x86
    incl %eax
    cmpl $4096, %eax
    jb 4b
    jmp Lvm_thu_muc_nhap_xuat_x86
3:  movq %r13, %rdi
    movq %r14, %rsi
    movl $4096, %edx
    movl $0x200003a, %eax
    syscall
    jnc Lvm_thu_muc_tra_ve_x86
    negl %eax
#else
    cmpl $7, %r15d
    je Lvm_thu_muc_sai_x86
    movl $-100, %edi
    movq %r13, %rsi
    movq %r14, %rdx
    movl $4096, %r10d
    movl $267, %eax
    syscall
#endif
    VM_TRA_THU_MUC
Lvm_thu_muc_xoa_x86:
#if defined(__APPLE__)
    movq %r13, %rdi
    movl $0x2000089, %eax
    syscall
    jnc Lvm_thu_muc_tra_ve_x86
    negl %eax
#else
    movl $-100, %edi
    movq %r13, %rsi
    movl $512, %edx
    movl $263, %eax
    syscall
#endif
    VM_TRA_THU_MUC
Lvm_thu_muc_tao_thu_muc_x86:
#if defined(__APPLE__)
    movq %r13, %rdi
    movl $511, %esi
    movl $0x2000088, %eax
    syscall
    jnc Lvm_thu_muc_tra_ve_x86
    negl %eax
#else
    movl $-100, %edi
    movq %r13, %rsi
    movl $511, %edx
    movl $258, %eax
    syscall
#endif
    VM_TRA_THU_MUC
#if defined(__APPLE__)
Lvm_thu_muc_errno_x86:
    call VM_DIR_LIB(__error)
    movl (%rax), %eax
    negl %eax
    VM_TRA_THU_MUC
#endif
Lvm_thu_muc_da_dong_x86:
    movl $-9, %eax
    VM_TRA_THU_MUC
Lvm_thu_muc_sai_x86:
    movl $-22, %eax
    VM_TRA_THU_MUC
Lvm_thu_muc_nhap_xuat_x86:
    movl $-5, %eax
    VM_TRA_THU_MUC
#endif
#undef VM_DIR_SYM
#undef VM_DIR_LIB
