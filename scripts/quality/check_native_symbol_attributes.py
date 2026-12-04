#!/usr/bin/env python3
"""Test scoped Mach-O and COFF symbols through the production raw JIT linkers."""
import os
from pathlib import Path
import struct
import subprocess
import sys

from check_macos_native_macho_inputs import align8, archive, object_file
from prepare_raw_jit import ROOT, prepare


def macho_object(words, symbols, relocations=()):
    code = struct.pack('<' + 'I' * len(words), *words)
    rel_off = align8(232 + len(code))
    data = bytearray(object_file(b'_placeholder', code)[:rel_off])
    rels = b''.join(struct.pack('<II', offset, kind | index)
                    for offset, index, *kinds in relocations
                    for kind in (kinds[0] if kinds else 0x2d000000,))
    sym_off = rel_off + len(rels)
    strings = bytearray(b'\0')
    entries = bytearray()
    for name, kind, section, desc, value in symbols:
        name_offset = len(strings)
        strings += name + b'\0'
        if isinstance(value, bytes):
            target = value
            value = len(strings)
            strings += target + b'\0'
        entries += struct.pack('<IBBHQ', name_offset, kind, section, desc, value)
    struct.pack_into('<II', data, 160, rel_off if rels else 0, len(relocations))
    struct.pack_into('<4I', data, 192, sym_off, len(symbols), sym_off + len(entries), len(strings))
    return bytes(data + rels + entries + strings)


def macho_symbols(data):
    symoff, count, stroff, _ = struct.unpack_from('<4I', data, 192)
    result = []
    for i in range(count):
        name, kind, section, desc, value = struct.unpack_from('<IBBHQ', data, symoff + i * 16)
        start = stroff + name
        result.append((data[start:data.index(b'\0', start)], kind, section, desc, value))
    return result


def coff_object(code, symbols, relocations=()):
    rels = b''.join(struct.pack('<IIH', offset, index, kinds[0] if kinds else 4)
                    for offset, index, *kinds in relocations)
    symoff = 60 + len(code) + len(rels)
    header = struct.pack('<HHIIIHH', 0x8664, 1, 0, symoff, len(symbols), 0, 0)
    section = struct.pack('<8sIIIIIIHHI', b'.text', 0, 0, len(code), 60, 60 + len(code),
                          0, len(relocations), 0, 0x60500020)
    entries = bytearray()
    strings = bytearray()
    for symbol in symbols:
        if isinstance(symbol, bytes):
            assert len(symbol) == 18
            entries += symbol
            continue
        name, value, sect, kind, storage = symbol
        if len(name) > 8:
            name_field = struct.pack('<II', 0, 4 + len(strings))
            strings += name + b'\0'
        else:
            name_field = name.ljust(8, b'\0')
        entries += struct.pack('<8sIhHBB', name_field, value, sect, kind, storage,
                               1 if storage == 105 else 0)
    return header + section + code + rels + entries + struct.pack('<I', 4 + len(strings)) + strings


def coff_alias(index, search=3):
    return struct.pack('<II10x', index, search)



def coff_symbols(data):
    symoff, count = struct.unpack_from('<II', data, 8)
    return [(name.rstrip(b'\0'), value, sect, kind, storage)
            for name, value, sect, kind, storage, aux in
            (struct.unpack_from('<8sIhHBB', data, symoff + i * 18) for i in range(count))
            if aux == 0]


def coff_sections(sections, symbols):
    """Build COFF with independent sections and optional section-definition aux records."""
    layout = bytearray()
    records = bytearray()
    raw = bytearray()
    strings = bytearray()
    for name, chars, contents, relocations in sections:
        offset = 20 + 40 * len(sections) + len(raw)
        raw += contents
        rel = 0
        if relocations:
            rel = offset + len(contents)
            for offset_in_section, symbol, kind in relocations:
                raw += struct.pack('<IIH', offset_in_section, symbol, kind)
        layout += struct.pack('<8sIIIIIIHHI', name, 0, 0, len(contents), offset,
                              rel, 0, len(relocations), 0, chars)
    for record in symbols:
        if isinstance(record, bytes):
            assert len(record) == 18
            records += record
        else:
            name, value, section, storage, auxiliary = record
            if len(name) > 8:
                name_field = struct.pack('<II', 0, 4 + len(strings))
                strings += name + b'\0'
            else:
                name_field = name
            records += struct.pack('<8sIhHBB', name_field, value, section, 0, storage, auxiliary)
    return (struct.pack('<HHIIIHH', 0x8664, len(sections), 0, 20 + len(layout) + len(raw),
                        len(symbols), 0, 0) + layout + raw + records
            + struct.pack('<I', 4 + len(strings)) + strings)


def check_special_symbols(run):
    absolute = 0xfedcba988000002a
    main = macho_object([0x52800540, 0xd65f03c0, 0, 0],
                       [(b'_main', 15, 1, 0, 0), (b'_alias', 1, 0, 0, 0)],
                       [(8, 1, 0x0e000000)])
    small = macho_object([0xd65f03c0],
                        [(b'_shared', 1, 0, 0x600, 8), (b'_alias', 11, 0, 0, b'_literal'),
                         (b'_literal', 3, 0, 0, absolute)])
    large = macho_object([0xd65f03c0], [(b'_shared', 1, 0, 0x300, 80)])
    merged = run('macho-special-symbols', 'macho', archive(main, small, large)).read_bytes()
    symbols = {name: (kind, desc, value) for name, kind, _, desc, value in macho_symbols(merged)}
    assert symbols[b'_shared'] == (1, 0x600, 80)
    assert symbols[b'_literal'] == (3, 0, absolute)
    strings = struct.unpack_from('<I', merged, 200)[0]
    assert merged[strings + symbols[b'_alias'][2]:].startswith(b'_literal\0')
    executable = run('macho-absolute-indirect', 'macho-exe', merged)
    assert struct.unpack_from('<Q', executable.read_bytes(), 1032)[0] == absolute
    if sys.platform == 'darwin' and os.uname().machine == 'arm64':
        executable.chmod(0o700)
        subprocess.run(['codesign', '--force', '--sign', '-', str(executable)], check=True, capture_output=True)
        assert subprocess.run([str(executable)], timeout=10).returncode == 42
    common = macho_object([0x90000009, 0x91000129, 0xb9400120, 0x1100a800,
                           0xb9000120, 0xb9400120, 0xd65f03c0],
                          [(b'_main', 15, 1, 0, 0), (b'_alias', 11, 0, 0, b'_shared'),
                           (b'_shared', 1, 0, 0, 96)],
                          [(0, 1, 0x3d000000), (4, 1, 0x4c000000)])
    merged_common = run('macho-common-relocations', 'macho', archive(common)).read_bytes()
    executable = run('macho-common-storage', 'macho-exe', merged_common)
    assert executable.read_bytes()[16384:16384 + 96] == bytes(96)
    if sys.platform == 'darwin' and os.uname().machine == 'arm64':
        executable.chmod(0o700)
        subprocess.run(['codesign', '--force', '--sign', '-', str(executable)], check=True, capture_output=True)
        assert subprocess.run([str(executable)], timeout=10).returncode == 42

    cycle = macho_object([0xd65f03c0], [(b'_main', 15, 1, 0, 0),
                         (b'_a', 11, 0, 0, b'_b'), (b'_b', 11, 0, 0, b'_a')])
    run('macho-indirect-cycle', 'macho-exe', cycle, False)

    code = bytes.fromhex('8b050000000083c02ac3') + bytes(14)
    obj = coff_object(code, [(b'main', 0, 1, 32, 2), (b'shared', 16, 0, 0, 2),
                             (b'constant', 0xfedcba98, -1, 0, 2)],
                      [(2, 1), (16, 2, 1)])
    other = coff_object(b'\xc3', [(b'shared', 64, 0, 0, 2)])
    merged = run('coff-common-absolute', 'coff', archive(obj, other)).read_bytes()
    exe = run('pe-common-absolute', 'pe-exe', merged)
    data = exe.read_bytes()
    assert struct.unpack_from('<i', data, 514)[0] + 4096 + 6 == 8192
    assert struct.unpack_from('<Q', data, 528)[0] == 0xfedcba98
    assert struct.unpack_from('<8sIIII', data, 432) == (b'.bss\0\0\0\0', 64, 8192, 0, 0)
    if sys.platform == 'win32':
        executable = exe.with_suffix('.exe')
        exe.rename(executable)
        assert subprocess.run([str(executable)], timeout=10).returncode == 42

    def comdat(value, with_main):
        section = 2 if with_main else 1
        sections = []
        symbols = []
        if with_main:
            sections.append((b'.text', 0x60500020, bytes.fromhex('e900000000'), [(1, 3, 4)]))
            symbols.append((b'main', 0, 1, 2, 0))
        sections.append((b'.text$A', 0x60501020, b'\xb8' + struct.pack('<I', value) + b'\xc3', []))
        symbols.extend(((b'.text$A', 0, section, 3, 1),
                        struct.pack('<IHHIHBBH', 6, 0, 0, 0, section, 2, 0, 0),
                        (b'pick', 0, section, 2, 0)))
        return coff_sections(sections, symbols)

    merged = run('coff-comdat', 'coff', archive(comdat(42, True), comdat(19, False))).read_bytes()
    exe = run('pe-comdat-pick-first', 'pe-exe', merged).read_bytes()
    assert struct.unpack_from('<i', exe, 513)[0] == 11
    assert exe[528:534] == bytes.fromhex('b82a000000c3')

    # mov eax,[rip+_tls_index]; mov rcx,gs:[0x58]; mov rax,[rcx+rax*8];
    # mov eax,[rax+SECREL(tls_b)]; ret.
    code = bytes.fromhex('8b050000000065488b0c2558000000488b04c18b8000000000c3')
    obj = coff_sections(
        [(b'.text', 0x60500020, code, [(2, 1, 4), (21, 2, 11)]),
         (b'.tls$B', 0xc0300040, struct.pack('<I', 42), []),
         (b'.tls$A', 0xc0500040, struct.pack('<I', 17), [])],
        [(b'main', 0, 1, 2, 0), (b'_tls_index', 0, 0, 2, 0), (b'tls_b', 0, 2, 2, 0)])
    exe = run('pe-tls', 'pe-exe', obj)
    data = exe.read_bytes()
    directory, size = struct.unpack_from('<II', data, 152 + 112 + 9 * 8)
    assert size == 40
    start, end, index, callbacks, zeros, alignment = struct.unpack_from('<QQQQII', data,
                                                                      1024 + directory - 8192)
    assert (start, end, index, callbacks, zeros, alignment) == (
        0x140002000, 0x140002008, 0x140002008, 0, 0, 0x500000)
    assert struct.unpack_from('<II', data, 1024) == (17, 42)
    assert struct.unpack_from('<i', data, 514)[0] + 4096 + 6 == 8200
    assert struct.unpack_from('<i', data, 533)[0] == 4
    if sys.platform == 'win32':
        executable = exe.with_suffix('.exe')
        exe.rename(executable)
        assert subprocess.run([str(executable)], timeout=10).returncode == 42


def main():
    jit, out = map(lambda path: Path(path).resolve(), sys.argv[1:3])
    out.mkdir(parents=True, exist_ok=True)
    base = ROOT / 'gói/biên dịch/bản địa'
    source = out / 'symbols-source.vi'
    files = ('đối tượng.vi', 'trình liên kết macho.vi', 'trình liên kết macho executable.vi',
             'định dạng coff 64.vi', 'trình liên kết pe.vi', 'liên kết macho runtime.vi',
             'liên kết pe runtime.vi')
    source.write_text('\n'.join((base / name).read_text() for name in files) + '''
hàm chính() {
    biến kho = byte mới();
    biến kết quả = byte mới();
    biến đường vào = đối số lấy(1);
    biến đường ra = đối số lấy(2);
    biến chế độ = đối số lấy(3);
    nếu (elf bản địa đọc tệp(đường vào, kho) != 0) { trả về 2; };
    biến trạng thái = -1;
    nếu (byte bằng(chế độ, "macho") == 1) { trạng thái = macho hợp nhất mô đun(kho, kết quả); }
    hoặc nếu (byte bằng(chế độ, "coff") == 1) { trạng thái = coff hợp nhất mô đun(kho, kết quả); }
    hoặc nếu (byte bằng(chế độ, "macho-exe") == 1) { trạng thái = macho tạo executable(kho, kết quả); }
    hoặc nếu (byte bằng(chế độ, "pe-exe") == 1) { trạng thái = pe tạo executable(kho, kết quả); }
    hoặc nếu (byte bằng(chế độ, "pe-rt") == 1) {
        biến runtime = byte mới();
        nếu (elf bản địa đọc tệp(đối số lấy(4), runtime) != 0) { trả về 2; };
        trạng thái = pe rt tạo(kho, runtime, kết quả);
    }
    hoặc nếu (byte bằng(chế độ, "macho-rt") == 1) {
        biến runtime = byte mới();
        nếu (elf bản địa đọc tệp(đối số lấy(4), runtime) != 0) { trả về 2; };
        trạng thái = macho rt tạo(kho, runtime, kết quả);
    };
    nếu (trạng thái < 0) { trả về 1; };
    nếu (elf bản địa công bố theo chế độ(kết quả, đường ra, 0) != 0) { trả về 2; };
    trả về 0;
};
''')
    probe = prepare(source, out / 'symbols.vi')
    env = dict(os.environ, VPP_HOME=str(ROOT), VPP_NATIVE_NO_CACHE='1')

    def run(label, mode, data, success=True, extra=()):
        src, dst = out / (label + '.in'), out / (label + '.out')
        src.write_bytes(data)
        sentinel = b'prior output'
        dst.write_bytes(sentinel)
        result = subprocess.run([str(jit), '--raw-program', str(probe), str(src), str(dst), mode, *map(str, extra)],
                                env=env, capture_output=True, timeout=180)
        assert result.returncode == (0 if success else 1), (label, result.returncode, result.stdout, result.stderr)
        assert (dst.read_bytes() != sentinel) == success, label
        print(label + ': PASS', flush=True)
        return dst

    if sys.argv[3:] == ['--special']:
        check_special_symbols(run)
        return
    check_special_symbols(run)

    local = macho_object([0xd65f03c0], [(b'_main', 30, 1, 32, 0), (b'_helper', 14, 1, 0, 0)])
    caller = macho_object([0xa9bf7bfd, 0x94000000, 0xa8c17bfd, 0xd65f03c0],
                          [(b'_main', 15, 1, 32, 0), (b'_helper', 1, 0, 0, 0)], [(4, 1)])
    helper = macho_object([0x52800540, 0xd65f03c0], [(b'_helper', 31, 1, 32, 0)])
    merged = run('macho-private-scope', 'macho', archive(local, caller, helper)).read_bytes()
    assert macho_symbols(merged) == [(b'_main', 30, 1, 32, 0), (b'_helper', 14, 1, 0, 0),
                                     (b'_main', 15, 1, 32, 4), (b'_helper', 31, 1, 32, 20)]
    rel = struct.unpack_from('<I', merged, 160)[0]
    assert struct.unpack_from('<II', merged, rel) == (8, 0x2d000003)
    exe = run('macho-private-executable', 'macho-exe', merged)
    if sys.platform == 'darwin' and os.uname().machine == 'arm64':
        exe.chmod(0o700)
        subprocess.run(['codesign', '--force', '--sign', '-', str(exe)], check=True, capture_output=True)
        assert subprocess.run([str(exe)], timeout=10).returncode == 42
    missing = run('macho-local-import', 'macho', archive(local, caller)).read_bytes()
    assert macho_symbols(missing)[-1] == (b'_helper', 1, 0, 0, 0)
    run('macho-local-import-rejected', 'macho-exe', missing, False)
    run('macho-private-duplicate', 'macho', archive(helper, helper), False)

    weak = macho_object([0x52800260, 0xd65f03c0], [(b'_helper', 15, 1, 0x80, 0)])
    weak_second = macho_object([0x52800540, 0xd65f03c0], [(b'_helper', 31, 1, 0xa0, 0)])
    for label, objects, desc, value, expected in (
        ('weak-then-strong', (caller, weak, helper), 32, 24, 42),
        ('strong-then-weak', (caller, helper, weak), 32, 16, 42),
        ('first-weak-wins', (caller, weak, weak_second), 0x80, 16, 19),
    ):
        merged = run('macho-' + label, 'macho', archive(*objects)).read_bytes()
        assert macho_symbols(merged) == [(b'_main', 15, 1, 32, 0),
                                        (b'_helper', 15 if desc == 0x80 else 31, 1, desc, value)]
        rel = struct.unpack_from('<I', merged, 160)[0]
        assert struct.unpack_from('<II', merged, rel) == (4, 0x2d000001)
        exe = run('macho-exe-' + label, 'macho-exe', merged)
        if sys.platform == 'darwin' and os.uname().machine == 'arm64':
            exe.chmod(0o700)
            subprocess.run(['codesign', '--force', '--sign', '-', str(exe)], check=True, capture_output=True)
            assert subprocess.run([str(exe)], timeout=10).returncode == expected
    # A relocation to a discarded weak definition must follow the winner.
    weak_caller = macho_object([0xa9bf7bfd, 0x94000000, 0xa8c17bfd, 0xd65f03c0,
                                0x52800260, 0xd65f03c0],
                               [(b'_main', 15, 1, 0, 0), (b'_helper', 15, 1, 0x80, 16)], [(4, 1)])
    merged = run('macho-weak-self-reference', 'macho', archive(weak_caller, helper)).read_bytes()
    assert macho_symbols(merged)[-1] == (b'_helper', 31, 1, 32, 24)
    assert struct.unpack_from('<II', merged, struct.unpack_from('<I', merged, 160)[0]) == (4, 0x2d000001)
    run('macho-local-weak-rejected', 'macho', archive(macho_object([0xd65f03c0], [(b'_local', 14, 1, 0x80, 0)]), helper), False)

    weak_import = macho_object([0xa9bf7bfd, 0x94000000, 0xa8c17bfd, 0xd65f03c0],
                               [(b'_main', 15, 1, 32, 0), (b'_helper', 1, 0, 0x40, 0)], [(4, 1)])
    merged_weak_import = run('macho-weak-import', 'macho', archive(weak_import)).read_bytes()
    assert macho_symbols(merged_weak_import)[-1] == (b'_helper', 1, 0, 0x40, 0)
    run('macho-weak-import-unresolved', 'macho-exe', merged_weak_import, False)
    strong_import = macho_object([0xd65f03c0], [(b'_helper', 1, 0, 0, 0)])
    for label, objects in (('weak-strong-import', (weak_import, strong_import)),
                           ('strong-weak-import', (strong_import, weak_import))):
        obj = run('macho-' + label, 'macho', archive(*objects)).read_bytes()
        assert macho_symbols(obj)[-1] == (b'_helper', 1, 0, 0, 0)
    obj = run('macho-resolved-weak-import', 'macho', archive(weak_import, helper)).read_bytes()
    assert macho_symbols(obj)[-1] == (b'_helper', 31, 1, 32, 16)
    exe = run('macho-resolved-weak-import-exe', 'macho-exe', obj)
    if sys.platform == 'darwin' and os.uname().machine == 'arm64':
        exe.chmod(0o700)
        subprocess.run(['codesign', '--force', '--sign', '-', str(exe)], check=True, capture_output=True)
        assert subprocess.run([str(exe)], timeout=10).returncode == 42
    run('macho-defined-weak-reference-rejected', 'macho',
        archive(macho_object([0xd65f03c0], [(b'_helper', 15, 1, 0x40, 0)])), False)

    # The restricted runtime linker must apply the same policy across the
    # program and platform boundary, including a direct weak reference.
    for label, program, boundary, expected in (
        ('runtime-strong-wins', weak_caller, helper, 42),
        ('program-weak-first', weak_caller, weak_second, 19),
        ('program-strong-wins', merged, weak, 42),
        ('runtime-resolves-weak-import', weak_import, helper, 42),
    ):
        rt = out / (label + '.runtime.o')
        rt.write_bytes(boundary)
        exe = run('macho-' + label, 'macho-rt', program, extra=(rt,))
        if sys.platform == 'darwin' and os.uname().machine == 'arm64':
            exe.chmod(0o700)
            subprocess.run(['codesign', '--force', '--sign', '-', str(exe)], check=True, capture_output=True)
            assert subprocess.run([str(exe)], timeout=10).returncode == expected

    boundary = macho_object([0xa9bf7bfd, 0x12800000, 0x94000000, 0x52800540, 0xa8c17bfd, 0xd65f03c0],
                            [(b'_helper', 15, 1, 0, 0), (b'_close', 1, 0, 0x40, 0)], [(8, 1)])
    rt = out / 'weak-os-import.runtime.o'
    rt.write_bytes(boundary)
    exe = run('macho-runtime-weak-os-import', 'macho-rt', caller, extra=(rt,))
    assert b'\x41_close\0' in exe.read_bytes()
    if sys.platform == 'darwin' and os.uname().machine == 'arm64':
        exe.chmod(0o700)
        subprocess.run(['codesign', '--force', '--sign', '-', str(exe)], check=True, capture_output=True)
        assert subprocess.run([str(exe)], timeout=10).returncode == 42

    for first, second in ((0x40, 0x40), (0x40, 0), (0, 0x40)):
        label = f'macho-runtime-import-duplicate-{first}-{second}'
        rt = out / (label + '.runtime.o')
        rt.write_bytes(macho_object([0xa9bf7bfd, 0x12800000, 0x94000000, 0x52800540,
                                     0xa8c17bfd, 0xd65f03c0],
                                    [(b'_helper', 15, 1, 0, 0), (b'_close', 1, 0, first, 0),
                                     (b'_close', 1, 0, second, 0)], [(8, 2)]))
        exe = run(label, 'macho-rt', caller, extra=(rt,))
        flag = 0x41 if first and second else 0x40
        assert exe.read_bytes().count(bytes([flag]) + b'_close\0') == 1
        assert bytes([flag ^ 1]) + b'_close\0' not in exe.read_bytes()
        if sys.platform == 'darwin' and os.uname().machine == 'arm64':
            exe.chmod(0o700)
            subprocess.run(['codesign', '--force', '--sign', '-', str(exe)], check=True, capture_output=True)
            assert subprocess.run([str(exe)], timeout=10).returncode == 42
    rt = out / 'duplicate-main.runtime.o'
    rt.write_bytes(helper)
    run('macho-runtime-duplicate-program-definition', 'macho-rt',
        macho_object([0xd65f03c0], [(b'_main', 15, 1, 0, 0), (b'_main', 15, 1, 0, 0)]),
        False, extra=(rt,))

    local = coff_object(b'\xc3', [(b'main', 0, 1, 0, 3), (b'helper', 0, 1, 32, 3)])
    caller = coff_object(b'\xe8\0\0\0\0\xc3', [(b'main', 0, 1, 0, 2), (b'helper', 0, 0, 0, 2)], [(1, 1)])
    helper = coff_object(b'\xb8\x2a\0\0\0\xc3', [(b'helper', 0, 1, 32, 2)])
    merged = run('coff-static-scope', 'coff', archive(local, caller, helper)).read_bytes()
    assert coff_symbols(merged) == [(b'main', 0, 1, 0, 3), (b'helper', 0, 1, 32, 3),
                                    (b'main', 16, 1, 0, 2), (b'helper', 0, 0, 0, 2),
                                    (b'helper', 32, 1, 32, 2)]
    rel = struct.unpack_from('<I', merged, 44)[0]
    assert struct.unpack_from('<IIH', merged, rel) == (17, 3, 4)
    exe = run('pe-static-executable', 'pe-exe', merged).read_bytes()
    pe = struct.unpack_from('<I', exe, 60)[0]
    assert struct.unpack_from('<I', exe, pe + 40)[0] == 4096 + 16
    assert struct.unpack_from('<i', exe, 512 + 17)[0] == 11
    missing = run('coff-static-import', 'coff', archive(local, caller)).read_bytes()
    run('pe-static-import-rejected', 'pe-exe', missing, False)
    duplicate = run('coff-duplicate-global', 'coff', archive(caller, helper, helper)).read_bytes()
    run('pe-duplicate-global-rejected', 'pe-exe', duplicate, False)
    # COFF weak externals have auxiliary records containing raw symbol indices.
    code = b'\xe8\0\0\0\0\xc3'
    alias_symbols = [(b'main', 0, 1, 32, 2), (b'optional_long', 0, 0, 0, 105),
                     coff_alias(3), (b'fallback_long', 0, 0, 32, 2)]
    alias = coff_object(code, alias_symbols, [(1, 1)])
    fallback = coff_object(b'\xb8\x2a\0\0\0\xc3', [(b'fallback_long', 0, 1, 32, 2)])
    actual = coff_object(b'\xb8\x13\0\0\0\xc3', [(b'optional_long', 0, 1, 32, 2)])
    merged_alias = run('coff-weak-alias-remap', 'coff', archive(local, alias, fallback)).read_bytes()
    symoff, count = struct.unpack_from('<II', merged_alias, 8)
    assert count == 7
    assert struct.unpack_from('<II', merged_alias, symoff + 4 * 18) == (5, 3)
    assert struct.unpack_from('<IIH', merged_alias, struct.unpack_from('<I', merged_alias, 44)[0]) == (17, 3, 4)
    exe = run('pe-weak-alias-fallback', 'pe-exe', merged_alias).read_bytes()
    assert struct.unpack_from('<i', exe, 512 + 17)[0] == 11
    overridden = run('coff-weak-alias-override', 'coff', archive(alias, fallback, actual)).read_bytes()
    exe = run('pe-weak-alias-override', 'pe-exe', overridden).read_bytes()
    assert struct.unpack_from('<i', exe, 512 + 1)[0] == 27
    overridden = run('coff-weak-alias-override-no-fallback', 'coff', archive(alias, actual)).read_bytes()
    exe = run('pe-weak-alias-override-no-fallback', 'pe-exe', overridden).read_bytes()
    assert struct.unpack_from('<i', exe, 513)[0] == 11
    run('pe-weak-alias-unresolved', 'pe-exe', alias, False)
    chain = coff_object(code, [(b'main', 0, 1, 32, 2), (b'alias_a', 0, 0, 0, 105),
                               coff_alias(3), (b'alias_b', 0, 0, 0, 105),
                               coff_alias(5), (b'helper', 0, 0, 0, 2)], [(1, 1)])
    merged_chain = run('coff-weak-alias-chain', 'coff', archive(chain, helper)).read_bytes()
    exe = run('pe-weak-alias-chain', 'pe-exe', merged_chain).read_bytes()
    assert struct.unpack_from('<i', exe, 513)[0] == 11
    for label, index, search in (('aux-target', 2, 3), ('out-of-range', 4, 3),
                                 ('cycle', 1, 3), ('unsupported-search', 3, 2)):
        malformed = coff_object(code, [*alias_symbols[:2], coff_alias(index, search),
                                      alias_symbols[3]], [(1, 1)])
        run('coff-weak-alias-' + label, 'coff', archive(malformed, fallback), False)
        run('pe-weak-alias-' + label, 'pe-exe', malformed, False)
    malformed = coff_object(code, alias_symbols, [(1, 2)])
    run('coff-relocation-to-aux', 'coff', archive(malformed, fallback), False)
    with_aux_relocation = bytearray(merged_alias)
    struct.pack_into('<I', with_aux_relocation, struct.unpack_from('<I', with_aux_relocation, 44)[0] + 4, 4)
    run('pe-relocation-to-aux', 'pe-exe', with_aux_relocation, False)

    rt = out / 'pe-alias-runtime.o'
    rt.write_bytes(fallback)
    exe = run('pe-runtime-weak-alias-fallback', 'pe-rt', alias, extra=(rt,)).read_bytes()
    assert struct.unpack_from('<i', exe, 513)[0] == 11
    rt.write_bytes(actual)
    # Include a program fallback as well, while the runtime defines the alias name.
    program = run('coff-runtime-alias-override', 'coff', archive(alias, fallback)).read_bytes()
    exe = run('pe-runtime-weak-alias-override', 'pe-rt', program, extra=(rt,)).read_bytes()
    assert struct.unpack_from('<i', exe, 513)[0] == 27
    exe = run('pe-runtime-weak-alias-override-no-fallback', 'pe-rt', alias, extra=(rt,)).read_bytes()
    assert struct.unpack_from('<i', exe, 513)[0] == 11
    run('pe-runtime-relocation-to-aux', 'pe-rt', malformed, False, extra=(rt,))

    # Runtime-owned aliases must resolve before imports are allocated.
    program_main = coff_object(b'\xc3', [(b'main', 0, 1, 32, 2)])
    runtime_alias = [(b'rt_call', 0, 1, 32, 2), (b'optional_long', 0, 0, 0, 105),
                     coff_alias(3), (b'fallback_long', 6, 1, 32, 2)]
    runtime_code = code + b'\xb8\x2a\0\0\0\xc3'
    rt.write_bytes(coff_object(runtime_code, runtime_alias, [(1, 1)]))
    exe = run('pe-runtime-owned-alias-fallback', 'pe-rt', program_main, extra=(rt,)).read_bytes()
    assert struct.unpack_from('<i', exe, 512 + 17)[0] == 1
    program_override = coff_object(b'\xc3\xb8\x13\0\0\0\xc3',
                                   [(b'main', 0, 1, 32, 2), (b'optional_long', 1, 1, 32, 2)])
    exe = run('pe-runtime-owned-alias-override', 'pe-rt', program_override, extra=(rt,)).read_bytes()
    assert struct.unpack_from('<i', exe, 512 + 17)[0] == -20
    runtime_chain = [*runtime_alias[:2], coff_alias(3), (b'alias_b', 0, 0, 0, 105),
                     coff_alias(5), runtime_alias[3]]
    rt.write_bytes(coff_object(runtime_code, runtime_chain, [(1, 1)]))
    exe = run('pe-runtime-owned-alias-chain', 'pe-rt', program_main, extra=(rt,)).read_bytes()
    assert struct.unpack_from('<i', exe, 512 + 17)[0] == 1
    for label, target, search in (('aux-target', 2, 3), ('cycle', 1, 3),
                                  ('out-of-range', 4, 3), ('unsupported-search', 3, 2)):
        rt.write_bytes(coff_object(runtime_code, [*runtime_alias[:2], coff_alias(target, search),
                                                 runtime_alias[3]], [(1, 1)]))
        run('pe-runtime-owned-alias-' + label, 'pe-rt', program_main, False, extra=(rt,))
    rt.write_bytes(coff_object(runtime_code, runtime_alias, [(1, 2)]))
    run('pe-runtime-owned-alias-relocation-to-aux', 'pe-rt', program_main, False, extra=(rt,))

    # A program reference can activate an otherwise unused runtime alias.
    program_ref = coff_object(code, [(b'main', 0, 1, 32, 2),
                                    (b'optional_long', 0, 0, 0, 2)], [(1, 1)])
    rt.write_bytes(coff_object(runtime_code, runtime_alias))
    exe = run('pe-program-to-runtime-alias', 'pe-rt', program_ref, extra=(rt,)).read_bytes()
    assert struct.unpack_from('<i', exe, 513)[0] == 17
    rt.write_bytes(coff_object(runtime_code, runtime_chain))
    exe = run('pe-program-to-runtime-alias-chain', 'pe-rt', program_ref, extra=(rt,)).read_bytes()
    assert struct.unpack_from('<i', exe, 513)[0] == 17
    imported_alias = [*runtime_alias[:3], (b'VirtualAlloc', 0, 0, 0, 2)]
    rt.write_bytes(coff_object(runtime_code, imported_alias))
    exe = run('pe-program-to-runtime-alias-import', 'pe-rt', program_ref, extra=(rt,)).read_bytes()
    stub = 5 + struct.unpack_from('<i', exe, 513)[0]
    assert exe[512 + stub:514 + stub] == b'\xff\x25'
    assert b'VirtualAlloc\0' in exe
    rt.write_bytes(coff_object(runtime_code, [*runtime_alias[:3], (b'unknown_api', 0, 0, 0, 2)]))
    run('pe-program-to-runtime-alias-unknown-import', 'pe-rt', program_ref, False, extra=(rt,))




if __name__ == '__main__':
    main()
