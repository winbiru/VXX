#!/usr/bin/env python3
"""Exercise the OS-thread boundary directly; guest worker ABI tests are separate."""
import ctypes as C
import errno
import os
from pathlib import Path
import platform
import stat
import struct
import subprocess
import tempfile
import threading
import time

ROOT = Path(__file__).resolve().parents[2]
OFFSET = 8388608
ARENA_SIZE = 269489152
ENTRY = C.CFUNCTYPE(C.c_int32, C.c_void_p, C.c_void_p)


def coff_boundary(path):
    data = path.read_bytes()
    machine, count, _, symbols, nsyms, optional, _ = struct.unpack_from('<HHIIIHH', data)
    assert machine == 0x8664 and optional == 0
    sections = {}
    for i in range(count):
        name, _, _, size, _, reloc, _, nreloc, _, flags = struct.unpack_from(
            '<8sIIIIIIHHI', data, 20 + i * 40)
        types = [struct.unpack_from('<H', data, reloc + j * 10 + 8)[0] for j in range(nreloc)]
        sections[name.rstrip(b'\0').decode('ascii')] = (size, flags, types)
    undefined = set()
    strings = symbols + nsyms * 18
    i = 0
    while i < nsyms:
        off = symbols + i * 18
        name = data[off:off + 8]
        _, section, _, storage, aux = struct.unpack_from('<IhHBB', data, off + 8)
        if section == 0 and storage == 2:
            if name[:4] == b'\0' * 4:
                start = strings + struct.unpack_from('<I', name, 4)[0]
                name = data[start:data.index(b'\0', start)]
            undefined.add(name.rstrip(b'\0').decode('utf-8'))
        i += 1 + aux
    return sections, undefined


def check_windows_boundaries(clang, directory):
    # The pinned i32 PE linker permits these legacy sections and imports.
    # A new full-runtime dependency must not accidentally enter that seed.
    legacy_imports = set('''BCryptCloseAlgorithmProvider BCryptCreateHash
        BCryptDestroyHash BCryptFinishHash BCryptHashData BCryptOpenAlgorithmProvider
        CloseHandle CommandLineToArgvW CreateFileW GetCommandLineW GetEnvironmentVariableW
        GetFileInformationByHandle GetLastError GetModuleFileNameW LocalFree MoveFileExW
        MultiByteToWideChar SetLastError VirtualAlloc WideCharToMultiByte _close _cwait
        _errno _get_osfhandle _lseeki64 _read _waccess _wgetcwd _wmkdir _wmktemp_s
        _wopen _write _wspawnvp _wunlink atexit calloc free malloc realloc'''.split())
    flags = {'.text': 0x60500020, '.data': 0xc0400040,
             '.bss': 0xc0300080, '.rdata': 0x40100040}
    windows = ROOT / 'scripts/ASM/windows'

    def assemble(name, source, *defines):
        target = directory / (name + '.obj')
        subprocess.run([clang, '-target', 'x86_64-pc-windows-msvc', '-c',
                        *defines, str(windows / source), '-o', str(target)], check=True)
        return coff_boundary(target)

    sections, imports = assemble('i32', 'vpp_aot_primitives_windows_x86_64.S',
        '-DVPP_NATIVE_RUNTIME_STACK_ABI=1', '-DVPP_JIT_DISABLED=1', '-DVPP_WINDOWS_I32_BOOTSTRAP=1')
    assert set(sections) == set(flags)
    assert sections['.bss'] == (0, flags['.bss'], [])
    for name, (size, characteristics, types) in sections.items():
        assert size <= 65536 and characteristics == flags[name]
        assert all(4 <= t <= 9 for t in types), (name, types)
    assert {name for name in imports if not name.startswith('vpp_fn_')} <= legacy_imports
    assert 'vpp_fn_vm_worker_entry' not in imports
    required = {'TlsAlloc', 'TlsGetValue', 'TlsSetValue', '_beginthreadex', 'WaitForSingleObject',
                'SetFileInformationByHandle'}
    for name, defines in [('native', []), ('raw', ['-DVPP_WINDOWS_RAW_BOUNDARY=1']),
                          ('vm', ['-DVPP_STANDALONE_VM_WORKER=1'])]:
        sections, imports = assemble(name, 'vpp_windows_full_runtime_x86_64.S', *defines)
        assert sections['.bss'][0] > 0 and required <= imports, (name, imports)
        assert ('vpp_fn_vm_worker_entry' in imports) == (name == 'vm'), name
    print('PASS Windows COFF boundaries: legacy i32 seed, native/raw/VM worker imports')


def check(dylib):
    lib = C.CDLL(str(dylib))

    def bind(name, result, *args):
        fn = getattr(lib, "vpp_native_" + name)
        fn.restype = result
        fn.argtypes = args
        return fn

    ptr, i32 = C.c_void_p, C.c_int32
    out = C.POINTER(i32)
    base = bind("memory_base", ptr)
    current = bind("memory_current", ptr)
    worker_current = bind("worker_current", ptr)
    read = bind("memory_read_i32", i32, i32)
    write = bind("memory_write_i32", i32, i32, i32)
    start = bind("worker_start", ptr, ENTRY, ptr)
    state = bind("worker_state", i32, ptr)
    cancel = bind("worker_request_cancel", i32, ptr)
    cancelled = bind("worker_cancelled", i32, ptr)
    join = bind("worker_join", i32, ptr)
    result = bind("worker_result", i32, ptr, out)
    remote_read = bind("worker_read_i32", i32, ptr, i32, out)
    dispose = bind("worker_dispose", i32, ptr)

    root = base()
    assert root and write(OFFSET, 99) == 0 and not worker_current()
    if platform.system() == "Linux" and platform.machine().lower() in ("aarch64", "arm64"):
        open_file = bind("os_open", i32, i32, i32)
        read_file = bind("os_read", i32, i32, i32, i32)
        write_file = bind("os_write", i32, i32, i32, i32)
        close_file = bind("os_close", i32, i32)
        seek_file = bind("os_seek", i32, i32, i32, i32)
        file_errno = bind("os_errno", i32)
        mkstemp_file = bind("os_mkstemp", i32, i32)
        rename_file = bind("os_rename", i32, i32, i32)
        stat_file = bind("os_stat", i32, i32, i32)
        lstat_file = bind("os_lstat", i32, i32, i32)
        fstat_file = bind("os_fstat", i32, i32, i32)
        access_exec = bind("os_access_exec", i32, i32)
        fchmod_file = bind("os_fchmod", i32, i32, i32)
        unlink_file = bind("os_unlink", i32, i32)
        mkdir_file = bind("os_mkdir", i32, i32)
        executable_path = bind("os_executable_path", i32, i32)
        cwd_path = bind("os_cwd", i32, i32)
        wait_child = bind("os_waitpid", i32, i32, i32)
        home_path = bind("os_home", i32, i32)
        env_copy = bind("os_env_copy", i32, i32, i32)
        pathname_offset, input_offset, output_offset = 65536, 69632, 73728
        payload = b"V++ Linux ARM64 native syscalls"
        with tempfile.TemporaryDirectory(prefix="vpp-arm64-file-syscall-") as tmp:
            pathname = os.fsencode(str(Path(tmp) / "data.bin")) + b"\0"
            C.memmove(root + pathname_offset, pathname, len(pathname))
            C.memmove(root + input_offset, payload, len(payload))
            fd = open_file(pathname_offset, 1537)
            assert fd >= 0, file_errno()
            try:
                assert write_file(fd, input_offset, len(payload)) == len(payload)
                assert seek_file(fd, 0, os.SEEK_SET) == 0
            finally:
                assert close_file(fd) == 0

            fd = open_file(pathname_offset, os.O_RDONLY)
            assert fd >= 0, file_errno()
            try:
                assert read_file(fd, output_offset, len(payload)) == len(payload)
                assert C.string_at(root + output_offset, len(payload)) == payload
                assert seek_file(fd, -1, os.SEEK_SET) == -1
                assert file_errno() == errno.EINVAL
                assert seek_file(fd, (1 << 31) - 1, os.SEEK_SET) == (1 << 31) - 1
                assert seek_file(fd, 1, os.SEEK_CUR) == -1
                assert file_errno() == errno.EOVERFLOW
            finally:
                assert close_file(fd) == 0

            fd = open_file(pathname_offset, 521)
            assert fd >= 0, file_errno()
            try:
                assert write_file(fd, input_offset, len(payload)) == len(payload)
            finally:
                assert close_file(fd) == 0
            assert (Path(tmp) / "data.bin").read_bytes() == payload * 2
            assert close_file(-1) == -1 and file_errno() == errno.EBADF
            assert read_file(-1, output_offset, 1) == -1
            assert file_errno() == errno.EBADF

            template_offset, renamed_offset, invalid_offset = 77824, 81920, 86016
            template = os.fsencode(str(Path(tmp) / "secure-XXXXXX")) + b"\0"
            renamed = Path(tmp) / "renamed.bin"
            renamed_path = os.fsencode(str(renamed)) + b"\0"
            C.memmove(root + template_offset, template, len(template))
            C.memmove(root + renamed_offset, renamed_path, len(renamed_path))

            secure_fd = mkstemp_file(template_offset)
            assert secure_fd >= 0, file_errno()
            created = Path(os.fsdecode(C.string_at(root + template_offset)))
            assert created.name.startswith("secure-") and len(created.name) == 13
            assert created.exists()
            try:
                assert os.fstat(secure_fd).st_mode & 0o177 == 0
                assert write_file(secure_fd, input_offset, len(payload)) == len(payload)
            finally:
                assert close_file(secure_fd) == 0

            assert rename_file(template_offset, renamed_offset) == 0
            assert not created.exists() and renamed.read_bytes() == payload
            assert rename_file(template_offset, renamed_offset) == -1
            assert file_errno() == errno.ENOENT
            invalid = os.fsencode(str(Path(tmp) / "invalid-XXXXX")) + b"\0"
            C.memmove(root + invalid_offset, invalid, len(invalid))
            assert mkstemp_file(invalid_offset) == -1
            assert file_errno() == errno.EINVAL

            # The Linux kernel stat layout is converted to the V++ header
            # shared with the Darwin runtime (mode at byte offset +4).
            def mode_at(offset):
                return C.c_uint32.from_address(root + offset + 4).value
            assert stat_file(renamed_offset, 3376) == 0
            assert stat.S_ISREG(mode_at(3376))
            assert stat_file(renamed_offset, 3584) == 0
            assert stat.S_ISREG(mode_at(3584))

            metadata_fd = open_file(renamed_offset, os.O_RDONLY)
            assert metadata_fd >= 0
            try:
                assert fstat_file(metadata_fd, 3376) == 0
                assert stat.S_ISREG(mode_at(3376))
                assert fchmod_file(metadata_fd, 0o700) == 0
                assert access_exec(renamed_offset) == 0
                assert fchmod_file(metadata_fd, 0o600) == 0
                assert access_exec(renamed_offset) == -1
                assert file_errno() == errno.EACCES
            finally:
                assert close_file(metadata_fd) == 0
            assert fchmod_file(-1, 0o600) == -1
            assert file_errno() == errno.EBADF

            directory_offset, link_offset, missing_offset = 90112, 94208, 98304
            directory = Path(tmp) / "private"
            link = Path(tmp) / "file-link"
            missing = Path(tmp) / "missing"
            for offset, path in ((directory_offset, directory),
                                 (link_offset, link), (missing_offset, missing)):
                encoded = os.fsencode(str(path)) + b"\0"
                C.memmove(root + offset, encoded, len(encoded))
            assert mkdir_file(directory_offset) == 0
            assert directory.is_dir() and directory.stat().st_mode & 0o777 == 0o700
            assert mkdir_file(directory_offset) == -1
            assert file_errno() == errno.EEXIST
            os.symlink(renamed, link)
            assert lstat_file(link_offset, 3376) == 0
            assert stat.S_ISLNK(mode_at(3376))
            assert stat_file(link_offset, 3376) == 0
            assert stat.S_ISREG(mode_at(3376))
            assert unlink_file(link_offset) == 0 and not link.is_symlink()
            assert unlink_file(link_offset) == -1
            assert file_errno() == errno.ENOENT
            assert unlink_file(directory_offset) == -1
            assert file_errno() == errno.EISDIR
            assert access_exec(missing_offset) == -1
            assert file_errno() == errno.ENOENT
            assert stat_file(missing_offset, 3376) == -1
            assert file_errno() == errno.ENOENT
            assert lstat_file(missing_offset, 3376) == -1
            assert file_errno() == errno.ENOENT
            assert stat_file(renamed_offset, 0) == -1
            assert stat_file(-1, 3376) == -1
            assert unlink_file(renamed_offset) == 0 and not renamed.exists()
            directory.rmdir()

        path_offset = 102400
        executable_length = executable_path(path_offset)
        assert executable_length > 0
        assert C.string_at(root + path_offset, executable_length) == os.fsencode(
            os.readlink("/proc/self/exe"))
        cwd_length = cwd_path(path_offset)
        assert cwd_length == len(os.fsencode(os.getcwd()))
        assert C.string_at(root + path_offset, cwd_length + 1) == os.fsencode(
            os.getcwd()) + b"\0"

        child_pid = os.fork()
        if child_pid == 0:
            os._exit(37)
        status_offset = 106496
        assert wait_child(child_pid, status_offset) == child_pid
        assert os.waitstatus_to_exitcode(C.c_int32.from_address(root + status_offset).value) == 37
        assert wait_child(child_pid, status_offset) == -1
        assert file_errno() == errno.ECHILD

        key_offset, env_output_offset = 110592, 114688
        key = "VPP_ARM64_ENV_LOOKUP_TEST"
        previous_home = os.environ.get("VPP_HOME")
        previous_value = os.environ.get(key)
        C.memmove(root + key_offset, key.encode() + b"\0", len(key) + 1)
        try:
            os.environ["VPP_HOME"] = "arm64-test-home"
            os.environ[key] = "arm64-test-value"
            assert home_path(env_output_offset) == len("arm64-test-home")
            assert C.string_at(root + env_output_offset) == b"arm64-test-home"
            assert env_copy(key_offset, env_output_offset) == len("arm64-test-value")
            assert C.string_at(root + env_output_offset) == b"arm64-test-value"
            os.environ[key] = ""
            assert env_copy(key_offset, env_output_offset) == 0
            assert C.string_at(root + env_output_offset, 1) == b"\0"
            os.environ[key] = "x" * 4096
            assert env_copy(key_offset, env_output_offset) == -1
            del os.environ[key]
            assert env_copy(key_offset, env_output_offset) == -1
        finally:
            if previous_home is None:
                del os.environ["VPP_HOME"]
            else:
                os.environ["VPP_HOME"] = previous_home
            if previous_value is not None:
                os.environ[key] = previous_value
        print("PASS Linux ARM64 native filesystem, paths, process wait and environment syscalls")

        # All callers race the very first worker start. Exactly one caller
        # must create both pthread keys and transfer the root arena to TLS.
        ready_to_start = threading.Barrier(16, timeout=15)
        startup_errors = []

        @ENTRY
        def startup_entry(record, context):
            return 17 if worker_current() == record and current() != root else -1

        def start_from_thread():
            try:
                ready_to_start.wait()
                record = start(startup_entry, None)
                assert record
                try:
                    assert join(record) == 0
                    value = i32()
                    assert result(record, C.byref(value)) == 0 and value.value == 17
                finally:
                    assert dispose(record) == 0
            except BaseException as exc:
                startup_errors.append(repr(exc))

        starters = [threading.Thread(target=start_from_thread) for _ in range(16)]
        for starter in starters:
            starter.start()
        for starter in starters:
            starter.join(20)
            assert not starter.is_alive()
        assert not startup_errors, startup_errors
        assert current() == root and read(OFFSET) == 99

    count = 24
    ready = threading.Barrier(count + 1, timeout=20)
    release = threading.Event()
    errors = []
    arenas = {}
    records = []

    @ENTRY
    def entry(record, context):
        try:
            n = int(context)
            assert worker_current() == record
            arena = current()
            assert arena and arena != root and read(OFFSET) == 0
            arenas[n] = arena
            assert write(OFFSET, n) == 0
            ready.wait()
            assert release.wait(20)
            assert current() == arena and read(OFFSET) == n
            # Cancellation is cooperative and visible on the worker thread.
            if n % 2:
                deadline = time.monotonic() + 10
                while not cancelled(record):
                    assert time.monotonic() < deadline
                    time.sleep(0.001)
                return -n
            assert not cancelled(record)
            return n * 10
        except BaseException as exc:
            errors.append(repr(exc))
            return -999

    try:
        for n in range(1, count + 1):
            record = start(entry, n)
            assert record
            records.append(record)
        ready.wait()
        assert len(set(arenas.values())) == count
        assert current() == root and read(OFFSET) == 99 and not worker_current()
        value = i32()
        for n, record in enumerate(records, 1):
            assert state(record) == 0
            assert remote_read(record, OFFSET, C.byref(value)) == -1
            assert result(record, C.byref(value)) == -1
            assert dispose(record) == -1
            if n % 2:
                assert cancel(record) == 1
                assert cancel(record) == 0
        release.set()
        for n, record in enumerate(records, 1):
            assert join(record) == 0 and join(record) == 0
            assert state(record) == 1
            assert cancel(record) == 0
            assert cancelled(record) == n % 2
            assert result(record, C.byref(value)) == 0
            assert value.value == (-n if n % 2 else n * 10)
            assert remote_read(record, OFFSET, C.byref(value)) == 0
            assert value.value == n
            assert remote_read(record, -1, C.byref(value)) == -1
            assert remote_read(record, ARENA_SIZE - 3, C.byref(value)) == -1
            assert remote_read(record, OFFSET, None) == -1
        assert not errors, errors
        assert read(OFFSET) == 99
    finally:
        release.set()
        for record in records:
            cancel(record)
        for record in records:
            if join(record) == 0:
                assert dispose(record) == 0

    # Race cancellation against a returning callback. Exactly one transition
    # wins; the cancellation flag remains stable after completion publication.
    for _ in range(64):
        gate = threading.Event()

        @ENTRY
        def racing_entry(record, context):
            gate.wait(10)
            return 42

        record = start(racing_entry, None)
        assert record
        try:
            gate.set()
            won = cancel(record)
            assert won in (0, 1)
            assert join(record) == 0 and state(record) == 1
            assert cancelled(record) == won
            assert cancel(record) == 0
            assert cancelled(record) == won
        finally:
            assert dispose(record) == 0

    # A worker can start and join its own child; root arena is unchanged.
    @ENTRY
    def child(record, context):
        return 42 if read(OFFSET) == 0 and write(OFFSET, 123) == 0 else -1

    @ENTRY
    def parent(record, context):
        try:
            assert worker_current() == record
            assert write(OFFSET, 77) == 0
            nested = start(child, None)
            assert nested
            try:
                assert join(nested) == 0
                value = i32()
                assert result(nested, C.byref(value)) == 0 and value.value == 42
                assert remote_read(nested, OFFSET, C.byref(value)) == 0
                assert value.value == 123 and read(OFFSET) == 77
            finally:
                assert dispose(nested) == 0
            assert worker_current() == record
            return 7
        except BaseException as exc:
            errors.append(repr(exc))
            return -1

    record = start(parent, None)
    assert record
    try:
        assert join(record) == 0
        value = i32()
        assert result(record, C.byref(value)) == 0 and value.value == 7
        assert not errors, errors
        assert current() == root and read(OFFSET) == 99
    finally:
        assert dispose(record) == 0
    registry_start = bind("worker_registry_start", i32, ENTRY, ptr)
    registry_record = bind("worker_registry_record", ptr, i32)
    registry_self = bind("worker_registry_self", i32, ptr)
    wait_begin = bind("worker_registry_wait_begin", i32, i32, i32)
    wait_end = bind("worker_registry_wait_end", None, i32)
    shutdown = bind("worker_registry_shutdown", i32)
    open_registry = bind("worker_registry_open", i32)
    assert open_registry() == 0
    registered = {}
    registry_ready = threading.Barrier(4, timeout=10)
    finished = []

    @ENTRY
    def registered_entry(record, context):
        try:
            handle = registry_self(record)
            assert handle > 0 and registry_record(handle) == record
            registered[int(context)] = handle
            registry_ready.wait()
            deadline = time.monotonic() + 10
            while not cancelled(record):
                assert time.monotonic() < deadline
                time.sleep(0.001)
            # Once shutdown closes the root, no new worker can be published.
            assert registry_start(child, None) == -1
            finished.append(handle)
            return 0
        except BaseException as exc:
            errors.append(repr(exc))
            return -1

    try:
        handles = [registry_start(registered_entry, n) for n in range(1, 4)]
        assert handles == [1, 2, 3]
        registry_ready.wait()
        assert registered == {n: n for n in handles}
        assert not registry_record(0) and not registry_record(-1)
        assert not registry_record(4) and open_registry() == -1
        assert wait_begin(0, 1) == 0
        assert wait_begin(1, 1) == -2
        assert wait_begin(1, 4) == -1
        assert wait_begin(1, 2) == 0
        assert wait_begin(1, 3) == -2
        assert wait_begin(2, 3) == 0
        assert wait_begin(3, 1) == -2
        wait_end(2)
        assert wait_begin(3, 1) == 0
        wait_end(1)
        wait_end(3)
    finally:
        assert shutdown() == 0
    assert sorted(finished) == handles and not errors, errors
    assert not registry_record(1)
    assert registry_start(child, None) == -1
    assert open_registry() == 0
    handle = registry_start(child, None)
    assert handle == 1
    assert shutdown() == 0 and not registry_record(handle)
    # A snapshot must finish copying before spawn returns; a later mutation
    # of the caller's source must be invisible to the worker. Copy-out must
    # fail while running and support repeated readers after completion.
    start_copy = bind("worker_registry_start_copy", i32, ENTRY, i32, i32, i32)
    copy_result = bind("worker_registry_copy_result", i32, i32, i32, i32, i32)
    source, dest, output = OFFSET, OFFSET + 8192, OFFSET + 16384
    payload = bytes((i * 37 + 17) % 256 for i in range(4099))
    C.memmove(root + source, payload, len(payload))
    snapshot_release = threading.Event()

    @ENTRY
    def snapshot_entry(record, context):
        try:
            assert context == dest
            assert snapshot_release.wait(10)
            assert C.string_at(current() + dest, len(payload)) == payload
            C.memmove(current() + dest, payload[::-1], len(payload))
            return 123
        except BaseException as exc:
            errors.append(repr(exc))
            return -1

    assert open_registry() == 0
    try:
        for bad_source, bad_length, bad_dest in [(-1, 1, dest), (source, -1, dest),
                                                (ARENA_SIZE - 1, 2, dest),
                                                (source, 2, ARENA_SIZE - 1)]:
            assert start_copy(snapshot_entry, bad_source, bad_length, bad_dest) == -1
        handle = start_copy(snapshot_entry, source, len(payload), dest)
        assert handle == 1
        C.memset(root + source, 0, len(payload))
        assert copy_result(handle, dest, len(payload), output) == -1
        snapshot_release.set()
        deadline = time.monotonic() + 10
        while state(registry_record(handle)) == 0:
            assert time.monotonic() < deadline
            time.sleep(0.001)
        assert state(registry_record(handle)) == 1
        for _ in range(3):
            assert copy_result(handle, dest, len(payload), output) == 0
            assert C.string_at(root + output, len(payload)) == payload[::-1]
            C.memset(root + output, 0, len(payload))
        assert copy_result(0, dest, len(payload), output) == -1
        assert copy_result(handle, -1, 1, output) == -1
        assert copy_result(handle, dest, -1, output) == -1
        assert copy_result(handle, dest, 2, ARENA_SIZE - 1) == -1
        assert not errors, errors
    finally:
        snapshot_release.set()
        assert shutdown() == 0
    # Fast callbacks may complete before the spawning thread sees readiness.
    # Raw callbacks retain entire arenas until shutdown. Exercise all 64
    # spawns across four root lifecycles to bound Windows commit charge.
    for _ in range(4):
        assert open_registry() == 0
        try:
            for n in range(1, 17):
                assert start_copy(child, source, 0, dest) == n
            for n in range(1, 17):
                record = registry_record(n)
                assert join(record) == 0
                assert result(record, C.byref(value)) == 0 and value.value == 42
                assert remote_read(record, OFFSET, C.byref(value)) == 0
                assert value.value == 123
        finally:
            assert shutdown() == 0
    release = bind("worker_registry_release", i32, i32)
    # Fail TLS initialization after the slot is allocated but before readiness.
    # The failed slot must be revoked and queued immediately.
    if platform.system() == "Darwin" and platform.machine().lower() == "arm64":
        fail_start = bind("worker_test_fail_start", None)
        assert open_registry() == 0
        try:
            fail_start()
            assert start_copy(child, source, 0, dest) == -1
            assert not registry_record(1)
            handle = start_copy(child, source, 0, dest)
            assert handle == (1 << 20) | 1
            assert join(registry_record(handle)) == 0
            assert release(handle) == 0
        finally:
            assert shutdown() == 0
        print("PASS worker startup failure: unpublished slot revoked and reused")

    # A raw callback that exits without wait_end must not keep its target pinned.
    @ENTRY
    def abandoned_wait(record, context):
        try:
            assert wait_begin(registry_self(record), int(context)) == 0
            return 0
        except BaseException as exc:
            errors.append(repr(exc))
            return -1

    assert open_registry() == 0
    try:
        target = start_copy(child, source, 0, dest)
        waiter = registry_start(abandoned_wait, target)
        assert target == 1 and waiter == 2
        assert join(registry_record(waiter)) == 0
        assert join(registry_record(target)) == 0
        assert release(target) == -2
        assert release(waiter) == 0
        assert release(target) == 0
        assert not errors, errors
    finally:
        assert shutdown() == 0
    print("PASS worker release: abandoned outgoing wait unpinned")
    # Exercise the pointer-safe i32 service that will be used by the VM.
    service = bind("worker_service", i32, i32, i32, i32)
    set_entry = bind("worker_set_entry", i32, ptr)
    staging = 89000000
    descriptor = OFFSET + 24576
    service_release = threading.Event()

    @ENTRY
    def service_entry(record, context):
        try:
            assert context == staging and worker_current() == record
            self_handle = service(4, 0, 0)
            assert self_handle > 0
            assert service(6, self_handle, 0) == -2
            assert service(10, 0, 0) == -1
            assert service(11, 0, 0) == -1
            assert set_entry(None) == -1
            assert C.string_at(current() + staging, len(payload)) == payload
            assert service_release.wait(10)
            if service(5, 0, 0):
                return -staging
            C.memmove(current() + staging, payload[::-1], len(payload))
            return staging
        except BaseException as exc:
            errors.append(repr(exc))
            return -1

    assert service(0, 0, 0) == 0
    assert service(1, source, len(payload)) == -1
    assert service(11, 0, 0) == 0
    assert set_entry(C.cast(service_entry, ptr)) == 0
    first_epoch = service(13, 0, 0)
    assert first_epoch > 0
    try:
        assert service(0, 0, 0) == 1
        assert service(4, 0, 0) == service(5, 0, 0) == 0
        assert service(-1, 0, 0) == service(12, 0, 0) == -1
        assert service(2, 0, 0) == service(3, -1, 0) == -1
        assert service(1, source, 31000001) == -1
        C.memmove(root + source, payload, len(payload))
        h1 = service(1, source, len(payload))
        h2 = service(1, source, len(payload))
        assert (h1, h2) == (1, 2)
        assert set_entry(None) == -1
        C.memset(root + source, 0, len(payload))
        assert service(2, h1, 0) == service(2, h2, 0) == 0
        assert service(14, h1, 0) == service(14, h2, 0) == -2
        assert service(6, h1, 0) == service(7, 0, 0) == 0
        assert service(8, h1, 0) == -1
        assert service(3, h2, 0) == 1
        assert service(3, h2, 0) == 0
        assert service(2, h2, 0) == 0
        service_release.set()
        deadline = time.monotonic() + 10
        while service(2, h1, 0) == 0 or service(2, h2, 0) == 0:
            assert time.monotonic() < deadline
            time.sleep(0.001)
        assert service(2, h1, 0) == 1
        assert service(2, h2, 0) == 2
        assert service(3, h1, 0) == service(3, h2, 0) == 0
        assert service(8, h1, 0) == staging
        assert service(8, h2, 0) == -staging
        assert write(descriptor, staging) == 0
        assert write(descriptor + 4, len(payload)) == 0
        assert write(descriptor + 8, output) == 0
        assert service(9, h1, -1) == -1
        assert service(9, h1, ARENA_SIZE - 11) == -1
        for _ in range(3):
            assert service(9, h1, descriptor) == 0
            assert C.string_at(root + output, len(payload)) == payload[::-1]
            C.memset(root + output, 0, len(payload))
        assert not errors, errors
    finally:
        service_release.set()
        assert service(10, 0, 0) == 0
    assert service(0, 0, 0) == 0
    assert service(2, h1, 0) == -1
    # Trusted guest callbacks release their arena before publishing a result.
    # Check the actual mapping as well as the registry metadata: a changed
    # pointer alone would not detect a leaked original arena.
    import struct
    compact = bind("worker_compact_result", i32, ptr, i32)
    if platform.system() == "Windows":
        class MemoryInfo(C.Structure):
            _fields_ = [("base", ptr), ("allocation_base", ptr),
                        ("allocation_protect", C.c_uint32),
                        ("partition_id", C.c_uint16), ("size", C.c_size_t),
                        ("state", C.c_uint32), ("protect", C.c_uint32),
                        ("type", C.c_uint32)]

        query = C.WinDLL("kernel32").VirtualQuery
        query.argtypes = [ptr, C.POINTER(MemoryInfo), C.c_size_t]
        query.restype = C.c_size_t

        def mapped(address):
            info = MemoryInfo()
            assert query(address, C.byref(info), C.sizeof(info)) == C.sizeof(info)
            return info.state != 0x10000  # MEM_FREE

    elif platform.system() == "Linux":
        def mapped(address):
            with open("/proc/self/maps", encoding="ascii") as mappings:
                for line in mappings:
                    start, end = (int(part, 16) for part in line.split()[0].split("-"))
                    if start <= address < end:
                        return True
            return False

    else:
        libc = C.CDLL(None)
        region = libc.mach_vm_region
        u32, u64 = C.c_uint32, C.c_uint64
        region.argtypes = [u32, C.POINTER(u64), C.POINTER(u64), C.c_int,
                           C.POINTER(i32), C.POINTER(u32), C.POINTER(u32)]
        region.restype = C.c_int
        task = u32.in_dll(libc, "mach_task_self_").value
        libc.mach_port_deallocate.argtypes = [u32, u32]
        libc.mach_port_deallocate.restype = C.c_int

        def mapped(address):
            start, size = u64(address), u64()
            info, count, object_name = (i32 * 32)(), u32(32), u32()
            rc = region(task, C.byref(start), C.byref(size), 9, info,
                        C.byref(count), C.byref(object_name))
            if object_name.value:
                assert libc.mach_port_deallocate(task, object_name) == 0
            assert rc in (0, 1), rc  # KERN_SUCCESS / KERN_INVALID_ADDRESS
            return rc == 0 and start.value <= address < start.value + size.value

    packet_offset = OFFSET + 16
    packet = struct.pack("<4I", 0x57505001, 16 + len(payload), 0, 0) + payload
    original_arenas = {}

    def word(record, offset):
        return i32.from_address(record + offset).value

    def arena_pointer(record):
        return ptr.from_address(record + 24).value

    if hasattr(lib, "vpp_native_worker_test_fail_unmap"):
        fail_unmap = bind("worker_test_fail_unmap", None)

        @ENTRY
        def failed_unmap_entry(record, context):
            try:
                arena = current()
                C.memmove(arena + packet_offset, packet, len(packet))
                fail_unmap()
                assert compact(record, packet_offset) == packet_offset
                assert current() == arena, "failed unmap lost the worker's TLS arena"
                assert arena_pointer(record) == arena and word(record, 60) == 0
                return packet_offset
            except BaseException as exc:
                errors.append(repr(exc))
                return -1

        record = start(failed_unmap_entry, None)
        assert record and join(record) == 0
        try:
            assert not errors, errors
            assert remote_read(record, packet_offset, C.byref(value)) == 0
            assert value.value == 0x57505001
        finally:
            assert dispose(record) == 0

    @ENTRY
    def compact_entry(record, context):
        try:
            arena = current()
            original_arenas[record] = arena
            mode = C.c_ubyte.from_address(arena + staging).value
            C.memmove(arena + packet_offset, packet, len(packet))
            offset = packet_offset
            if mode == 1:
                offset = -offset
            elif mode == 2:
                offset = -1
            elif mode == 3:
                C.memset(arena + packet_offset, 0, 4)
            elif mode == 4:
                offset = OFFSET
            elif mode == 5:
                write(packet_offset + 4, 31000001)
            # The arena is no longer accessible after successful compaction.
            return compact(record, offset)
        except BaseException as exc:
            errors.append(repr(exc))
            return -1

    assert service(11, 0, 0) == 0
    assert set_entry(C.cast(compact_entry, ptr)) == 0
    assert service(13, 0, 0) == first_epoch + 1
    try:
        # Keep the result packets live across many sequential jobs. Retaining
        # an arena per job would consume over 16 GiB of virtual mappings.
        retained = []
        for n in range(134):
            mode = n if n < 6 else n % 3
            C.c_ubyte.from_address(root + source).value = mode
            handle = service(1, source, 1)
            assert handle == n + 1
            record = registry_record(handle)
            deadline = time.monotonic() + 10
            while service(2, handle, 0) == 0:
                assert time.monotonic() < deadline
                time.sleep(0.001)
            assert word(record, 44) == 1, "terminal OS thread was not reaped"
            assert not errors, errors
            old = original_arenas[record]
            if mode >= 3:
                assert arena_pointer(record) == old and word(record, 60) == 0
                continue
            assert arena_pointer(record) != old
            # Probe an interior page unlikely to be reused by an unrelated
            # small mapping. Query the OS mapping, rather than page residency.
            assert not mapped(old + 64 * 1024 * 1024)
            signed = -1 if mode == 2 else (-packet_offset if mode == 1 else packet_offset)
            assert service(8, handle, 0) == signed
            assert service(2, handle, 0) == (1 if mode == 0 else 3)
            if mode == 2:
                assert arena_pointer(record) is None and word(record, 60) == 0
                assert copy_result(handle, packet_offset, 1, output) == -1
                assert remote_read(record, packet_offset, C.byref(value)) == -1
                continue
            assert word(record, 60) == len(packet)
            retained.append((handle, record))
            assert remote_read(record, packet_offset, C.byref(value)) == 0
            assert value.value == 0x57505001
            assert remote_read(record, packet_offset - 4, C.byref(value)) == -1
            assert remote_read(record, packet_offset + len(packet) - 3, C.byref(value)) == -1
            assert copy_result(handle, packet_offset - 1, 1, output) == -1
            assert copy_result(handle, packet_offset, len(packet) + 1, output) == -1
        for handle, record in retained:
            for length in (16, len(packet), len(packet)):
                assert copy_result(handle, packet_offset, length, output) == 0
                assert C.string_at(root + output, length) == packet[:length]
                C.memset(root + output, 0, length)
        # Concurrent observers can reap/read the same completed record safely.
        # No guest arena is needed by these host-only status/read operations.
        C.c_ubyte.from_address(root + source).value = 0
        handle = service(1, source, 1)
        record = registry_record(handle)
        deadline = time.monotonic() + 10
        while state(record) == 0:
            assert time.monotonic() < deadline
            time.sleep(0.001)
        assert word(record, 44) == 0
        observers_ready = threading.Barrier(8, timeout=10)

        def observe():
            try:
                observers_ready.wait()
                for _ in range(100):
                    observed = i32()
                    assert service(2, handle, 0) == 1
                    assert remote_read(record, packet_offset, C.byref(observed)) == 0
                    assert observed.value == 0x57505001
            except BaseException as exc:
                errors.append(repr(exc))

        readers = [threading.Thread(target=observe) for _ in range(8)]
        for reader in readers:
            reader.start()
        for reader in readers:
            reader.join(10)
            assert not reader.is_alive()
        assert word(record, 44) == 1
        assert not errors, errors
        # Retain the registry across the old 4096-slot limit while releasing
        # each worker arena immediately. Mode 2 has no result allocation.
        C.c_ubyte.from_address(root + source).value = 2
        for expected in range(136, 4101):
            handle = service(1, source, 1)
            assert handle == expected
            deadline = time.monotonic() + 10
            while service(2, handle, 0) == 0:
                assert time.monotonic() < deadline
                time.sleep(0.001)
            assert service(2, handle, 0) == 3
            assert word(registry_record(handle), 44) == 1
        assert service(2, 1, 0) == 1
        assert service(2, 4100, 0) == 3
        # Both root and worker wait dependencies pin the result until copy-out.
        assert wait_begin(0, 1) == 0
        assert wait_begin(2, 1) == 0
        assert service(14, 1, 0) == -2
        wait_end(0)
        assert service(14, 1, 0) == -2
        assert copy_result(1, packet_offset, len(packet), output) == 0
        wait_end(2)
        # Release across segment boundaries in deliberately non-numeric order.
        released = [65, 1, 4100]
        for old in released:
            assert service(14, old, 0) == 0
            assert service(14, old, 0) == -1
            assert not registry_record(old)
            for op in (2, 3, 8, 9):
                assert service(op, old, descriptor if op == 9 else 0) == -1
        reused = []
        for old in released:
            handle = service(1, source, 1)
            assert handle == (1 << 20) | old
            reused.append(handle)
            assert not registry_record(old)
            deadline = time.monotonic() + 10
            while service(2, handle, 0) == 0:
                assert time.monotonic() < deadline
                time.sleep(0.001)
        # Repeated generation reuse must retire a slot before wraparound.
        handle = reused[0]
        for generation in range(1, 256):
            assert handle == (generation << 20) | 65
            assert service(14, handle, 0) == 0
            assert service(14, handle, 0) == -1
            handle = service(1, source, 1)
            deadline = time.monotonic() + 10
            while service(2, handle, 0) == 0:
                assert time.monotonic() < deadline
                time.sleep(0.001)
        assert handle == 4101
        assert not registry_record(65)
        # Concurrent status and output observers must see either the completed
        # worker or an invalid token while release destroys the native record.
        barrier = threading.Barrier(5, timeout=10)
        def observe_release():
            try:
                barrier.wait()
                for _ in range(500):
                    assert service(2, reused[1], 0) in (3, -1)
                    assert service(8, reused[1], 0) == -1
            except BaseException as exc:
                errors.append(repr(exc))
        readers = [threading.Thread(target=observe_release) for _ in range(4)]
        for reader in readers:
            reader.start()
        barrier.wait()
        assert service(14, reused[1], 0) == 0
        for reader in readers:
            reader.join(10)
            assert not reader.is_alive()
        assert not errors, errors
        print("PASS worker release: active and pinned rejection, FIFO across segments, stale IDs, generation retirement, concurrent release")
    finally:
        assert service(10, 0, 0) == 0
    assert not registry_record(1)
    assert not registry_record(4100)
    print("PASS worker compaction: 4100 jobs, dynamic segments beyond 4096, released arena mappings, signed packets, fallback, repeated reads and terminal reaping")
    print("PASS worker machine: 24 concurrent arenas, atomic cancel/completion, result reads, join/dispose, nested worker, root registry, wait cycles, input snapshots and repeated result copies, TLS identity and i32 worker service")


def check_linux_arm64_mapping(dylib):
    lib = C.CDLL(str(dylib))
    def bind(name, result, *args):
        fn = getattr(lib, "vpp_native_" + name)
        fn.restype = result
        fn.argtypes = args
        return fn

    i32, ptr = C.c_int32, C.c_void_p
    service = bind("jit_service", i32, i32, i32, i32)
    base = bind("memory_base", ptr)
    start = bind("worker_start", ptr, ENTRY, ptr)
    join = bind("worker_join", i32, ptr)
    result = bind("worker_result", i32, ptr, C.POINTER(i32))
    dispose = bind("worker_dispose", i32, ptr)
    compact = bind("worker_compact_result", i32, ptr, i32)
    cleanup = bind("jit_guest_end", None)

    def packet(offset, size, length=8):
        arena = base()
        C.c_int32.from_address(arena + 32).value = length
        C.memmove(arena + 4096, struct.pack("<ii", offset, size), 8)
        return 128

    assert service(0, 0, 0) == 0
    for size in (-1, 0, 16777217):
        assert service(18, size, 0) == -1
    handle = service(18, 16777216, 0)
    assert handle > 0
    assert service(19, handle, 0) == 0
    assert service(19, handle, 16777215) == 0
    assert service(20, handle, 0xffffffab) == 0
    assert service(19, handle, 16777215) == 171
    assert service(19, handle, 16777216) == -1
    assert service(19, handle, -1) == -1
    for op in (1, 2, 4, 5, 6, 7, 10, 11, 12, 13, 14, 15, 16):
        assert service(op, handle, 0) == -1
    handles = [service(18, 1, 0) for _ in range(140)]
    assert all(h > 0 for h in handles) and len(set(handles)) == 140
    for h in handles:
        assert service(20, h, 256) == -1
        assert service(3, h, 0) == 0
        assert service(19, h, 0) == -1
    recycled = [service(18, 1, 0) for _ in handles]
    assert all(h > handles[-1] for h in recycled)
    for h in recycled:
        assert service(3, h, 0) == 0

    # Simultaneous owners exercise the registry lock and segment growth.
    barrier = threading.Barrier(12)
    concurrent_handles = []
    concurrent_errors = []

    @ENTRY
    def concurrent_worker(record, context):
        try:
            owned = [service(18, 4096, 0) for _ in range(12)]
            assert all(h > 0 for h in owned)
            concurrent_handles.extend(owned)
            barrier.wait(15)
            assert service(19, handle, 0) == -1
            for h in owned:
                assert service(20, h, 77) == 0
                assert service(19, h, 0) == 77
                assert service(3, h, 0) == 0
            return 42
        except BaseException as exc:
            concurrent_errors.append(exc)
            barrier.abort()
            return -2

    records = [start(concurrent_worker, None) for _ in range(12)]
    assert all(records)
    for record in records:
        assert join(record) == 0
        value = i32()
        assert result(record, C.byref(value)) == 0
        assert value.value == 42, concurrent_errors
        assert dispose(record) == 0
    assert len(set(concurrent_handles)) == 144 and not concurrent_errors
    assert all(service(19, h, 0) == -1 for h in concurrent_handles)

    with tempfile.TemporaryDirectory(prefix="vpp-arm64-mapping-") as tmp:
        path = Path(tmp) / "mapping.bin"
        path.write_bytes(b"\0" * 65536 + b"abc" + b"\0" * 4093)
        fd = os.open(path, os.O_RDWR)
        ro_fd = os.open(path, os.O_RDONLY)
        pipe = os.pipe()
        directory = os.open(tmp, os.O_RDONLY)
        try:
            for offset, size in ((-65536, 1), (1, 1), (65536, 4097), (0, 0), (0, 16777217), (2147418112, 65536)):
                assert service(21, fd, packet(offset, size)) == -1
            assert service(21, fd, packet(0, 8, 7)) == -1
            assert service(21, fd, -1) == -1
            assert service(21, pipe[0], packet(0, 1)) == -1
            assert service(21, directory, packet(0, 1)) == -1
            assert service(22, ro_fd, packet(65536, 3)) == -2
            ro = service(21, ro_fd, packet(65536, 3))
            rw = service(22, fd, packet(65536, 4096))
            assert ro > 0 and rw > 0
            os.close(ro_fd)
            ro_fd = -1
            assert service(19, ro, 0) == ord('a')
            assert service(20, ro, 90) == -1
            assert service(20, rw, (1 << 8) | 90) == 0
            assert service(19, ro, 1) == 90
            assert os.pread(fd, 3, 65536) == b"aZc"
            assert service(3, ro, 0) == service(3, rw, 0) == 0

            errors = []
            worker_handles = []
            @ENTRY
            def worker(record, context):
                try:
                    assert service(19, handle, 0) == -1
                    assert service(3, handle, 0) == -1
                    h = service(22, fd, packet(65536, 4096))
                    assert h > 0
                    worker_handles.append(h)
                    assert service(20, h, 81) == 0
                    if context:
                        return compact(record, -1)
                    return 42
                except BaseException as exc:
                    errors.append(exc)
                    return -2

            for mode in (0, 1):
                record = start(worker, mode)
                assert record and join(record) == 0
                value = i32()
                assert result(record, C.byref(value)) == 0
                assert value.value == (-1 if mode else 42), errors
                assert dispose(record) == 0
                assert not errors, errors
                assert str(path) not in Path('/proc/self/maps').read_text()
            assert len(set(worker_handles)) == 2
            assert all(service(19, h, 0) == -1 for h in worker_handles)
            assert os.pread(fd, 1, 65536) == b"Q"
        finally:
            for opened in (fd, ro_fd, *pipe, directory):
                if opened >= 0:
                    os.close(opened)
    assert service(19, handle, 16777215) == 171
    cleanup()
    assert service(19, handle, 0) == -1
    print("PASS Linux ARM64 mapping: anonymous/file RO/RW, bounds, 140 handles, 12 concurrent owners, stale IDs, arena isolation and worker cleanup")


if __name__ == "__main__":
    system, arch = platform.system(), platform.machine().lower()
    if system == "Linux" and arch == "x86_64":
        clang = os.environ.get("VPP_CLANG", "clang")
        with tempfile.TemporaryDirectory(prefix="vpp-worker-linux-") as tmp:
            executable = Path(tmp) / "worker-test"
            for mode in ([], ["-DVPP_STANDALONE_VM_WORKER=1"]):
                subprocess.run([clang, *mode, "-nostdlib", "-static", "-Wl,-e,_start",
                                "-Wl,--no-undefined", "-Wl,-z,noexecstack",
                                "-I", str(ROOT / "scripts/ASM/common/posix"),
                                "-I", str(ROOT / "scripts/quality/fixtures"),
                                str(ROOT / "scripts/quality/fixtures/worker_machine_linux_x86_64.S"),
                                str(ROOT / "scripts/ASM/linux/vpp_linux_syscalls_x86_64.S"),
                                "-o", str(executable)], check=True)
                result = subprocess.run([str(executable)], timeout=90)
                if result.returncode:
                    raise SystemExit(f"Linux worker test failed: phase={result.returncode}, mode={mode}")
        print("PASS Linux freestanding workers: 24 arenas, private errno, cancellation, 135 compact snapshots, repeated copies, nested workers, self-wait detection and shutdown/join")
        raise SystemExit(0)
    if system == "Linux" and arch in ("aarch64", "arm64"):
        clang = os.environ.get("VPP_CLANG", "clang")
        with tempfile.TemporaryDirectory(prefix="vpp-worker-linux-arm64-") as tmp:
            dylib = Path(tmp) / "worker.so"
            subprocess.run([clang, "-shared", "-fPIC", "-pthread", "-Wl,-z,noexecstack",
                            str(ROOT / "scripts/quality/fixtures/worker_machine_linux_aarch64.S"),
                            "-o", str(dylib)], check=True)
            symbols = subprocess.check_output(["nm", "-D", "--undefined-only", str(dylib)], text=True)
            unresolved = {line.split()[-1].split("@")[0] for line in symbols.splitlines() if line.split()}
            assert not ({"mmap", "munmap", "memcpy", "stat", "lstat", "fstat",
                         "access", "fchmod", "unlink", "mkdir", "readlink", "getcwd",
                         "waitpid", "getenv"} & unresolved), unresolved
            check(dylib)
            check_linux_arm64_mapping(dylib)
        raise SystemExit(0)
    windows = system == "Windows" and arch in ("amd64", "x86_64")
    macos = system == "Darwin" and arch in ("arm64", "x86_64")
    if not (macos or windows):
        raise SystemExit("Worker machine test requires Linux x86_64, macOS ARM64/x86_64 or Windows x64")
    cleanup_options = {"ignore_cleanup_errors": True} if windows else {}
    with tempfile.TemporaryDirectory(prefix="vpp-worker-machine-", **cleanup_options) as tmp:
        dylib = Path(tmp) / ("worker.dll" if windows else "worker.dylib")
        clang = os.environ.get("VPP_CLANG", os.environ.get("VPP_CI_CLANG", "clang"))
        check_windows_boundaries(clang, Path(tmp))
        if windows:
            args = ["-shared", "-Wl,--export-all-symbols", "-I", str(ROOT / "scripts/ASM/windows"),
                    str(ROOT / "scripts/quality/fixtures/worker_machine_windows_x86_64.S")]
        elif arch == "x86_64":
            args = ["-arch", "x86_64", "-dynamiclib", "-I", str(ROOT / "scripts/ASM/common/posix"),
                    str(ROOT / "scripts/quality/fixtures/worker_machine_posix_x86_64.S")]
        else:
            args = ["-dynamiclib", "-I", str(ROOT / "scripts/ASM/macos"),
                    str(ROOT / "scripts/quality/fixtures/worker_machine_macos_arm64.S")]
        subprocess.run([clang, *args, "-o", str(dylib)], check=True)
        check(dylib)
