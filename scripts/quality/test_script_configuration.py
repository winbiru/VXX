#!/usr/bin/env python3
"""Regression checks for build-cache invalidation and test-runner configuration."""
import gzip
import importlib.util
import io
import json
import os
import re
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
QUALITY = ROOT / 'scripts/quality'


class ResourceDiagnosticsTests(unittest.TestCase):
    def setUp(self):
        spec = importlib.util.spec_from_file_location('native_regression', QUALITY / 'run_native_regression.py')
        self.runner = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(self.runner)

    def test_process_tree_includes_detached_group_members_and_descendants(self):
        output = '\n'.join([
            '10 1 10 100 1000 1.0 S runner',
            '11 10 11 200 2000 2.0 R child',
            '12 11 12 300 3000 3.0 R grandchild',
            '13 1 10 400 4000 4.0 S group member',
            '14 1 14 500 5000 5.0 S unrelated',
        ])
        processes = self.runner.resource_process_tree(output, 10)
        self.assertEqual([p['pid'] for p in processes], [10, 11, 12, 13])
        self.assertEqual(sum(p['rss_kib'] for p in processes), 1000)
        self.assertEqual(processes[-1]['executable'], 'group member')

    def test_snapshot_refreshes_for_a_new_process(self):
        stale = ('10 1 10 100 1000 1.0 S old', {})
        fresh = '11 1 11 200 2000 1.0 R new'
        with mock.patch.object(self.runner, 'RESOURCE_SNAPSHOT', (self.runner.time.monotonic(), *stale)), \
             mock.patch.object(self.runner.sys, 'platform', 'linux'), \
             mock.patch.object(self.runner.os, 'getloadavg', return_value=(1, 2, 3), create=True), \
             mock.patch.object(self.runner.subprocess, 'check_output', return_value=fresh) as sample:
            self.assertEqual(self.runner.resource_snapshot(10), stale)
            output, fields = self.runner.resource_snapshot(11)
            self.assertEqual(output, fresh)
            self.assertEqual(fields['process_sample_source'], 'ps')
            sample.assert_called_once()

    def test_partial_resource_samples_and_trace_tail(self):
        self.assertIsNone(self.runner.resource_total([{'rss_kib': None}], 'rss_kib'))
        self.assertEqual(self.runner.resource_total([{'rss_kib': 4096}, {'rss_kib': None}], 'rss_kib'), 4096)
        with tempfile.TemporaryDirectory() as tmp:
            trace = Path(tmp) / 'runtime.trace.jsonl'
            trace.write_text(''.join(json.dumps({'event': 'gc.begin', 'op': i, 'rss_bytes': 8192}) + '\n' for i in range(200)) + '{incomplete')
            diagnostics = self.runner.ResourceDiagnostics.__new__(self.runner.ResourceDiagnostics)
            diagnostics.trace = str(trace)
            tail = diagnostics.trace_tail()
            self.assertEqual(tail['runtime_trace_bytes'], trace.stat().st_size)
            self.assertEqual([event['op'] for event in tail['runtime_trace_tail']], list(range(192, 200)))

    @unittest.skipUnless(os.name == 'posix', 'resource monitoring is POSIX only')
    def test_monitor_writes_case_samples_and_exit_status(self):
        with tempfile.TemporaryDirectory() as tmp:
            logs = Path(tmp)
            for suffix in ('stdout', 'stderr'):
                (logs / f'run.{suffix}').touch()
            process = mock.Mock(pid=12345)
            snapshot = ('12345 1 12345 2048 4096 25.0 R guest', {'host_load': (1, 2, 3)})
            with mock.patch.object(self.runner, 'resource_snapshot', return_value=snapshot), \
                 mock.patch.object(self.runner.threading, 'Thread') as thread:
                diagnostics = self.runner.ResourceDiagnostics(process, ['guest'], logs, 'run', 900,
                                                               {'VPP_REGRESSION_CASE_ID': 'fixture'})
                with mock.patch.object(diagnostics.stop, 'wait', side_effect=lambda _: diagnostics.stop.set()):
                    diagnostics.monitor()
                diagnostics.finish(7, None)
                thread.return_value.join.assert_called_once()
            events = [json.loads(line) for line in (logs / 'run.resources.jsonl').read_text().splitlines()]
            self.assertEqual([e['event'] for e in events], ['start', 'sample', 'finish'])
            self.assertTrue(all(e['case'] == 'fixture' for e in events))
            self.assertEqual(events[1]['rss_kib'], 2048)
            self.assertEqual(events[1]['active_stages'][0]['pid'], 12345)
            self.assertEqual(events[2]['exit_code'], 7)
            self.assertEqual(events[2]['peak_rss_kib'], 2048)
            self.assertEqual(self.runner.RESOURCE_ACTIVE, {})

    @unittest.skipUnless(os.name == 'posix', 'resource monitoring is POSIX only')
    def test_sampling_failure_does_not_report_zero_memory(self):
        with tempfile.TemporaryDirectory() as tmp, \
             mock.patch.object(self.runner.threading, 'Thread'), \
             mock.patch.object(self.runner, 'resource_snapshot', side_effect=OSError('ps unavailable')):
            logs = Path(tmp)
            diagnostics = self.runner.ResourceDiagnostics(mock.Mock(pid=12345), ['guest'], logs, 'run', 900, {})
            with mock.patch.object(diagnostics.stop, 'wait', side_effect=lambda _: diagnostics.stop.set()):
                diagnostics.monitor()
            diagnostics.finish(-9, 'TimeoutExpired')
            events = [json.loads(line) for line in (logs / 'run.resources.jsonl').read_text().splitlines()]
            self.assertEqual([e['event'] for e in events], ['start', 'sampling_error', 'finish'])
            self.assertEqual(events[-1]['samples'], 0)
            self.assertIsNone(events[-1]['peak_rss_kib'])
            self.assertEqual(events[-1]['exit_code'], -9)


class DNSMockOutputTests(unittest.TestCase):
    def test_resource_diagnostics_do_not_corrupt_dns_mock_stdout(self):
        with mock.patch.object(sys, 'path', [str(QUALITY), *sys.path]):
            spec = importlib.util.spec_from_file_location('run_vm_dns_mock', QUALITY / 'run_vm_dns_mock.py')
            dns_mock = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(dns_mock)

        with tempfile.TemporaryDirectory() as temporary:
            def run_with_diagnostics(server, vm, directory, env, work, mode, queries, image):
                print('RESOURCE diagnostic')
                (work / 'client.stdout').write_bytes(b'203.0.113.47\nDNS VM VI OK\n')

            for mode, expected in ((0, b'203.0.113.47\nDNS VM VI OK\n'),
                                   (10, b'VPP DNS VM REJECTED\n')):
                with self.subTest(mode=mode):
                    output_bytes = io.BytesIO()
                    stdout = io.TextIOWrapper(output_bytes, encoding='utf-8', write_through=True)
                    stderr = io.StringIO()
                    argv = ['run_vm_dns_mock.py', 'server', 'vm', 'image', str(mode), '1', temporary]
                    with mock.patch.object(sys, 'argv', argv), \
                         mock.patch.object(sys, 'stdout', stdout), \
                         mock.patch.object(sys, 'stderr', stderr), \
                         mock.patch.object(dns_mock, 'run_dns_mode', side_effect=run_with_diagnostics):
                        dns_mock.main()
                    self.assertEqual(output_bytes.getvalue(), expected)
                    self.assertIn('RESOURCE diagnostic', stderr.getvalue())


class VMLogRetentionTests(unittest.TestCase):
    def test_vm_diagnostics_preserve_normal_logs_and_scope_profiling(self):
        spec = importlib.util.spec_from_file_location('native_regression', QUALITY / 'run_native_regression.py')
        runner = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(runner)
        manifest = runner.load_manifest()
        by_id = {case['id']: case for case in manifest['cases']}
        vm_ids = ('kiem_tra_bien_dich_chuong_trinh_vm', 'kiem_tra_bien_dich_khi_vm',
                  'kiem_tra_embedded_vm', 'kiem_tra_luong_vm', 'standalone-vm-socket')
        for name in vm_ids:
            self.assertTrue(runner.is_vm_test(by_id[name]), name)
        cases = [
            {'id': 'ordinary', 'suite': 'full', 'source': 'scripts/test/ordinary.vi'},
            {'id': 'vm-source', 'suite': 'full', 'source': 'scripts/test/kiem_tra_vm_ieee754.vi'},
        ]
        with tempfile.TemporaryDirectory() as temporary:
            observed = {}

            def build(compiler, source, binary, cwd, env, logs, timeout):
                observed[logs.name] = dict(env)
                (logs / 'build.stdout').write_text(logs.name)
                binary.touch()
                return 0

            def direct(selected, compiler, jit, logs, env, timeout, jobs, record, **kwargs):
                self.assertNotIn('VPP_REGRESSION_RESOURCE_DIAGNOSTICS', env)
                self.assertNotIn('VPP_COMPILER_PROFILE_FILE', env)
                for case in selected:
                    directory = logs / case['id']
                    self.assertTrue(runner.run_case(case, sys.executable, directory, env, timeout, phase='build'))
                    record(case, 'PASS', '', 0)

            argv = ['runner', '--backend', 'jit', '--jit', sys.executable,
                    '--vm-diagnostics', '--logs', temporary]
            output = io.StringIO()
            with mock.patch.dict(os.environ, {}, clear=True), \
                 mock.patch.object(sys, 'argv', argv), \
                 mock.patch.object(sys, 'stdout', output), \
                 mock.patch.object(runner, 'load_manifest', return_value={'cases': cases}), \
                 mock.patch.object(runner, 'direct_regression', side_effect=direct), \
                 mock.patch.object(runner, 'build', side_effect=build):
                self.assertEqual(runner.main(), 0)
            logs, = Path(temporary).glob('run-*')
            self.assertEqual({p.name for p in logs.iterdir()}, {'ordinary', 'vm-source', 'results.json'})
            self.assertIn('PASS ordinary', output.getvalue())
            self.assertIn('PASS vm-source', output.getvalue())
            self.assertNotIn('VPP_REGRESSION_RESOURCE_DIAGNOSTICS', observed['ordinary'])
            self.assertNotIn('VPP_COMPILER_PROFILE_FILE', observed['ordinary'])
            self.assertEqual(observed['vm-source']['VPP_REGRESSION_RESOURCE_DIAGNOSTICS'], '1')
            self.assertEqual(observed['vm-source']['VPP_REGRESSION_CASE_ID'], 'vm-source')
            self.assertEqual(Path(observed['vm-source']['VPP_COMPILER_PROFILE_FILE']),
                             (logs / 'vm-source/compiler.profile').resolve())
            self.assertNotIn('VPP_REGRESSION_TRACE_FILE', observed['ordinary'])
            if sys.platform == 'darwin':
                trace = logs / 'vm-source/runtime.trace.jsonl'
                self.assertEqual(Path(observed['vm-source']['VPP_REGRESSION_TRACE_FILE']), trace.resolve())
                self.assertTrue(trace.is_file())
                self.assertEqual(trace.stat().st_mode & 0o777, 0o600)
            else:
                self.assertNotIn('VPP_REGRESSION_TRACE_FILE', observed['vm-source'])
            self.assertEqual(len(json.loads((logs / 'results.json').read_text())), 2)

    def test_keep_only_registered_vm_test_directories(self):
        spec = importlib.util.spec_from_file_location('native_regression', QUALITY / 'run_native_regression.py')
        runner = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(runner)
        cases = [
            {'id': 'ordinary', 'source': 'scripts/test/ordinary.vi'},
            {'id': 'vm-source', 'source': 'scripts/test/kiem_tra_vm_ieee754.vi'},
            {'id': 'vm-harness', 'source': 'scripts/test/fixtures/vm_asm.vi', 'vm_phase': 'core'},
        ]
        with tempfile.TemporaryDirectory() as temporary:
            logs = Path(temporary)
            for name in ('ordinary', 'vm-source', 'vm-harness', 'shared-vm', 'http-fixture'):
                directory = logs / name
                directory.mkdir()
                (directory / 'run.stdout').write_text(name)
            (logs / 'results.json').write_text('[]')
            runner.keep_vm_test_logs(logs, cases)
            self.assertEqual({p.name for p in logs.iterdir()}, {'vm-source', 'vm-harness'})
            self.assertEqual((logs / 'vm-source/run.stdout').read_text(), 'vm-source')

    def test_runner_prunes_non_vm_logs_on_success_and_exception(self):
        spec = importlib.util.spec_from_file_location('native_regression', QUALITY / 'run_native_regression.py')
        runner = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(runner)
        cases = [
            {'id': 'ordinary', 'suite': 'full', 'source': 'scripts/test/ordinary.vi'},
            {'id': 'vm-harness', 'suite': 'full', 'source': 'scripts/test/fixtures/vm_asm.vi',
             'vm_phase': 'core'},
        ]
        for crash in (False, True):
            with self.subTest(crash=crash), tempfile.TemporaryDirectory() as temporary:
                def direct(selected, compiler, jit, logs, env, timeout, jobs, record, **kwargs):
                    for case in selected:
                        directory = logs / case['id']
                        directory.mkdir()
                        (directory / 'run.stdout').write_text(case['id'])
                        if not crash:
                            record(case, 'PASS', '', 0)
                    if crash:
                        raise RuntimeError('runner aborted')

                argv = ['runner', '--backend', 'jit', '--jit', sys.executable,
                        '--vm-logs-only', '--logs', temporary]
                with mock.patch.object(sys, 'argv', argv), \
                     mock.patch.object(runner, 'load_manifest', return_value={'cases': cases}), \
                     mock.patch.object(runner, 'direct_regression', side_effect=direct):
                    if crash:
                        with self.assertRaisesRegex(RuntimeError, 'runner aborted'):
                            runner.main()
                    else:
                        self.assertEqual(runner.main(), 0)
                logs, = Path(temporary).glob('run-*')
                self.assertEqual({p.name for p in logs.iterdir()}, {'vm-harness'})
                self.assertEqual((logs / 'vm-harness/run.stdout').read_text(), 'vm-harness')


class MachoProbeTimeoutTests(unittest.TestCase):
    def test_cold_jit_probes_have_compilation_budget(self):
        spec = importlib.util.spec_from_file_location('macho_layout', QUALITY / 'check_native_macho_layout.py')
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        self.assertEqual(module.probe_timeout(['vpp-jit', '--dynamic', 'probe.vi'], 30), 900)
        self.assertEqual(module.probe_timeout(['vpp-jit', '--dynamic', 'probe.vi'], 1800), 1800)
        self.assertEqual(module.probe_timeout(Path('probe'), 30), 30)


class MachoSymbolLayoutTests(unittest.TestCase):
    def test_symbol_records_preserve_description_for_all_supported_bindings(self):
        from check_native_macho_layout import object_file, parse

        with tempfile.TemporaryDirectory() as temporary:
            path = object_file(Path(temporary) / 'symbols.o', [(0, 16, 2, [])], [
                ('_main', 15, 1, 0),
                ('_local', 14, 1, 4),
                ('_private', 31, 1, 8, 0x20),
                ('_weak', 15, 1, 12, 0x80),
                ('_optional', 1, 0, 0, 0x40),
            ])
            sections, symbols = parse(path)
            self.assertEqual(sections, [(0, 0, 16, 4, [])])
            self.assertEqual(symbols, [
                ('_main', 15, 0, 0, 0),
                ('_local', 14, 0, 4, 0),
                ('_private', 31, 0, 8, 0x20),
                ('_weak', 15, 0, 12, 0x80),
                ('_optional', 1, -1, 0, 0x40),
            ])


class HTTPFixtureTests(unittest.TestCase):
    def test_mock_bind_does_not_resolve_hostname(self):
        spec = importlib.util.spec_from_file_location('regression_runner_mock', QUALITY / 'regression_runner_mock.py')
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        server = module.LoopbackHTTPServer.__new__(module.LoopbackHTTPServer)
        def bind(instance):
            instance.server_address = ('127.0.0.1', 49152)
        with mock.patch.object(module.socketserver.TCPServer, 'server_bind', bind), \
             mock.patch('socket.getfqdn', side_effect=AssertionError('unexpected DNS lookup')):
            server.server_bind()
        self.assertEqual(server.server_name, '127.0.0.1')
        self.assertEqual(server.server_port, 49152)

    def test_unpublished_mock_port_does_not_probe_fixed_port(self):
        spec = importlib.util.spec_from_file_location('native_regression', QUALITY / 'run_native_regression.py')
        runner = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(runner)
        process = mock.Mock()
        process.poll.return_value = None
        opener = mock.Mock()
        with tempfile.TemporaryDirectory() as tmp, \
             mock.patch.object(runner, 'fixture_process', return_value=(['mock-server'], {})), \
             mock.patch.object(runner.subprocess, 'Popen', return_value=process), \
             mock.patch.object(runner.urllib.request, 'build_opener', return_value=opener), \
             mock.patch.object(runner.time, 'monotonic', side_effect=[0, 0, 2]), \
             mock.patch.object(runner.time, 'sleep'), \
             mock.patch.object(runner, 'stop_http') as stop:
            directory = Path(tmp)
            (directory / 'server.port').write_text('18080')  # stale port from a previous process
            with self.assertRaisesRegex(RuntimeError, r'unpublished port .*fixture=mock; last error=FileNotFoundError'):
                runner.start_prepared_http(directory / 'server', directory, {}, timeout=1)
            self.assertFalse((directory / 'server.port').exists())
        opener.open.assert_not_called()
        stop.assert_called_once_with(process)


@unittest.skipUnless(os.name == 'posix', 'Bash bootstrap runs on POSIX hosts')
class RuntimeCacheTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='vpp-runtime-cache-')
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        for relative in ('scripts/ASM/common', 'gói/biên dịch/bản địa', 'gói/lõi', 'tools'):
            (self.root / relative).mkdir(parents=True)
        for name in ('build-vpp-aot-runtime.sh', 'build-vpp-progress.sh'):
            shutil.copyfile(ROOT / 'scripts' / name, self.root / 'scripts' / name)
        self.seed = self.root / 'seed'
        self.seed.write_text(f'#!{sys.executable}\n' + '''import os, pathlib, shutil, sys
output = pathlib.Path(sys.argv[sys.argv.index('-o') + 1])
if sys.argv[1] == 'build':
    with open(os.environ['VPP_CACHE_TEST_CALLS'], 'a') as log:
        log.write('build\\n')
    shutil.copyfile(__file__, output)
    output.chmod(0o755)
else:
    output.write_bytes(b'runtime object')
''')
        self.seed.chmod(0o755)
        # Exercise Linux validation without an actual compiler, linker or ELF.
        for name, source in {
            'uname': '#!/bin/sh\nif [ "$1" = -s ]; then echo Linux; else echo x86_64; fi\n',
            'readelf': '#!/bin/sh\nprintf "Type: REL (Relocatable file)\\nMachine: Advanced Micro Devices X86-64\\n"\n',
        }.items():
            path = self.root / 'tools' / name
            path.write_text(source)
            path.chmod(0o755)
        self.calls = self.root / 'calls'
        self.env = dict(os.environ, PATH=str(self.root / 'tools') + os.pathsep + os.environ['PATH'],
                        VPP_CACHE_TEST_CALLS=str(self.calls))
        self.run_build()

    def run_build(self):
        result = subprocess.run(['bash', str(self.root / 'scripts/build-vpp-aot-runtime.sh'),
                                 str(self.root / 'output'), str(self.seed)], env=self.env,
                                capture_output=True, encoding='utf-8', timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return self.calls.read_text().count('build\n')

    def test_unchanged_inputs_reuse_compiler(self):
        self.assertEqual(self.run_build(), 1)

    def assert_dependency_rebuilds(self, relative):
        dependency = self.root / relative
        dependency.write_text('// changed dependency\n')
        newer = (self.root / 'output/vpp-i32').stat().st_mtime + 2
        os.utime(dependency, (newer, newer))
        self.assertEqual(self.run_build(), 2)

    def test_transitive_vpp_import_invalidates_compiler(self):
        self.assert_dependency_rebuilds('gói/lõi/transitive.vi')

    def test_asm_include_invalidates_compiler(self):
        self.assert_dependency_rebuilds('scripts/ASM/common/boundary.inc')


@unittest.skipUnless(os.name == 'posix', 'Source boundary audit runs in sh')
class SourceBoundaryTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='vpp-source-archive-')
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        (self.root / 'scripts/quality').mkdir(parents=True)
        self.audit = self.root / 'scripts/quality/audit_vi_asm_boundary.sh'
        shutil.copyfile(QUALITY / self.audit.name, self.audit)
        (self.root / 'gói').symlink_to(ROOT / 'gói', target_is_directory=True)
        (self.root / 'scripts/ASM').symlink_to(ROOT / 'scripts/ASM', target_is_directory=True)

    def run_audit(self):
        env = dict(os.environ)
        env.pop('VPP_AUDIT_BINARY', None)
        return subprocess.run(['sh', str(self.audit)], env=env,
                              capture_output=True, encoding='utf-8', timeout=30)

    def test_archive_without_src_passes_without_find_errors(self):
        result = self.run_audit()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(result.stderr, '')

    def test_archive_with_legacy_header_fails(self):
        (self.root / 'src').mkdir()
        (self.root / 'src/legacy.h').write_text('// forbidden legacy header\n')
        result = self.run_audit()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('src/legacy.h', result.stderr)


class OpcodeAbiTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='vpp-abi-check-')
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        for relative in ('gói/biên dịch/mã thao tác.vi', 'gói/biên dịch/nội tại.vi',
                         'gói/biên dịch/asm chương trình.vi', 'gói/máy ảo/host ABI.vi'):
            target = self.root / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / relative, target)

    def check_abi(self):
        cmake = shutil.which('cmake') or str(ROOT / '.tools/bin/cmake')
        return subprocess.run([cmake, '-DVPP_ROOT=' + str(self.root), '-P',
                               str(QUALITY / 'check_vpp_opcodes.cmake')],
                              capture_output=True, encoding='utf-8', timeout=30)

    def test_source_archive_without_cpp_headers(self):
        result = self.check_abi()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_vm_numeric_abi_drift_is_rejected(self):
        path = self.root / 'gói/máy ảo/host ABI.vi'
        source = path.read_text(encoding='utf-8')
        self.assertIn('op == 99', source)
        path.write_text(source.replace('op == 99', 'op == 999', 1), encoding='utf-8')
        result = self.check_abi()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('ASM VM host ABI mismatch', result.stderr)


class DiagnosticCatalogTests(unittest.TestCase):
    def setUp(self):
        spec = importlib.util.spec_from_file_location('diagnostic_catalog', QUALITY / 'generate_diagnostic_catalog.py')
        self.catalog = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(self.catalog)

    def source(self, name):
        return (ROOT / 'gói/chẩn đoán' / name).read_text(encoding='utf-8')

    def test_full_bootstrap_seeds_include_intrinsics(self):
        source = (ROOT / 'gói/biên dịch/nội tại.vi').read_text(encoding='utf-8')
        names = re.findall(r'ca\s+"([^"\n]+)":\s*\{\s*trả về\s*\[biên dịch mã thao tác\(', source)
        self.assertTrue(names, 'No compiler intrinsic registrations found')
        for platform in ('linux-x86_64', 'macos-arm64', 'windows-x86_64'):
            with self.subTest(platform=platform):
                seed = gzip.decompress((ROOT / 'bootstrap' / platform / 'vpp-full.S.gz').read_bytes())
                missing = []
                for name in names:
                    escaped = ''.join(chr(byte) if 32 <= byte < 127 else f'\\{byte:03o}'
                                      for byte in name.encode('utf-8'))
                    if f'.asciz "{escaped}"'.encode('ascii') not in seed:
                        missing.append(name)
                self.assertEqual(missing, [], 'Refresh the full compiler assembly seed')

    def test_generated_catalogs_and_abi(self):
        self.catalog.verify_abi(ROOT)
        for name in self.catalog.CATALOGS:
            with self.subTest(name=name):
                source = self.source(name)
                self.assertEqual(self.catalog.regenerate(source), source)
                entries = self.catalog.rows(source)
                size, length = map(int, re.search(r'chẩn đoán tra bảng\(bảng, (\d+), (\d+),', source).groups())
                words = []
                for line in source.splitlines():
                    if line.startswith('    chẩn đoán nạp bảng(bảng, '):
                        for word in line.removeprefix('    chẩn đoán nạp bảng(bảng, ').removesuffix(');').split(', '):
                            words.append(-2147483648 if word == '(0 - 2147483647 - 1)' else int(word))
                packed = b''.join(word.to_bytes(4, 'little', signed=True) for word in words)[:size]
                raw = bytearray()
                cursor = 0
                while cursor < size:
                    flags = packed[cursor]
                    cursor += 1
                    for bit in range(8):
                        if len(raw) == length:
                            break
                        self.assertLess(cursor, size)
                        if flags & (1 << bit):
                            self.assertLess(cursor + 1, size)
                            ref = int.from_bytes(packed[cursor:cursor + 2], 'little')
                            cursor += 2
                            distance = (ref >> 5) + 1
                            self.assertLessEqual(distance, len(raw))
                            for _ in range((ref & 31) + 3):
                                raw.append(raw[-distance])
                        else:
                            raw.append(packed[cursor])
                            cursor += 1
                self.assertEqual(len(raw), length)
                self.assertEqual(cursor, size)
                self.assertEqual(raw.decode('utf-8').split('\0'),
                                 [entries.get(i, '') for i in range(max(entries) + 1)] + [''])
                self.assertLessEqual(max(len(v.encode('utf-8')) for v in entries.values()), 208)

    def test_runtime_error_coverage(self):
        codes = {0}
        for source in (ROOT / 'gói/máy ảo').rglob('*.vi'):
            codes.update(map(int, re.findall(r'\bvm_error\(\s*(\d+)\s*\)', source.read_text(encoding='utf-8'))))
        self.assertEqual(set(self.catalog.rows(self.source('mã lỗi.vi'))), codes)

    def test_duplicate_stale_and_out_of_range_entries(self):
        source = self.source('mã lỗi.vi')
        with self.assertRaisesRegex(ValueError, 'Duplicate'):
            self.catalog.rows(source + '\n// 16: Trùng mã\n')
        changed = source.replace('// 16: Ngoại lệ chưa được xử lý.', '// 16: Ngoại lệ mới.')
        self.assertNotEqual(self.catalog.regenerate(changed), changed)
        generated = self.catalog.regenerate(source + '\n// 25: Lỗi mới.\n')
        self.assertIn('mã >= 0 && mã <= 25', generated)


class RegressionShardTests(unittest.TestCase):
    def test_stderr_golden_requires_exact_diagnostic_and_exit(self):
        spec = importlib.util.spec_from_file_location('native_regression', QUALITY / 'run_native_regression.py')
        runner = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(runner)
        cases = runner.load_manifest()['cases']
        case = next(c for c in cases if c['id'] == 'kiem_tra_stack_trace')
        golden = (ROOT / case['expected_stderr']).read_bytes()
        absolute = golden.replace(b'(scripts/', b'(' + ROOT.as_posix().encode() + b'/scripts/').replace(
            b'[m\xc3\xb4 \xc4\x91un=scripts/',
            b'[m\xc3\xb4 \xc4\x91un=' + ROOT.as_posix().encode() + b'/scripts/')
        self.assertEqual(case['stdout'], '')
        self.assertEqual(case['exit'], 1)
        for backend in ('aot', 'jit'):
            for stderr, stdout, status, error in (
                (golden, b'', 1, None),
                (golden.replace(b'\n', b'\r\n'), b'', 1, None),
                (absolute, b'', 1, None),
                (absolute.replace(b':5:20)', b':5:21)'), b'', 1, 'stderr differs from golden'),
                (absolute.replace(ROOT.as_posix().encode() + b'/', b'/other/'), b'', 1, 'stderr differs from golden'),
                (golden + b'\nunexpected', b'', 1, 'stderr differs from golden'),
                (b'', golden, 1, 'stderr differs from golden'),
                (golden, b'extra', 1, 'stdout differs from golden'),
                (golden, b'', 0, 'run exit 0, expected 1'),
            ):
                with self.subTest(backend=backend, error=error), tempfile.TemporaryDirectory() as temporary:
                    root = Path(temporary)
                    binary = root / 'program'
                    if backend == 'aot':
                        binary.touch()
                    def execute(command, cwd, env, logs, name, timeout):
                        self.assertEqual(name, 'run')
                        (logs / 'run.stdout').write_bytes(stdout)
                        (logs / 'run.stderr').write_bytes(stderr)
                        return status
                    with mock.patch.object(runner, 'execute', side_effect=execute):
                        def run():
                            runner.run_case(case, None, root / 'logs', os.environ, 1,
                                            prepared_binary=binary if backend == 'aot' else None,
                                            phase='run' if backend == 'aot' else 'both',
                                            jit=Path(sys.executable) if backend == 'jit' else None)
                        if error:
                            with self.assertRaisesRegex(RuntimeError, error):
                                run()
                        else:
                            run()
                        if error == 'stderr differs from golden':
                            self.assertEqual((root / 'logs/expected.stderr').read_bytes(), golden)

    def test_manual_tests_require_opt_in(self):
        spec = importlib.util.spec_from_file_location('native_regression', QUALITY / 'run_native_regression.py')
        runner = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(runner)
        cases = [dict(id='automatic', suite='full'),
                 dict(id='network', suite='full', manual='public network')]
        for options, expected in (([], ['automatic']), (['--include-manual'], ['automatic', 'network']),
                                  (['--case', 'network'], ['network'])):
            with self.subTest(options=options), tempfile.TemporaryDirectory() as temporary:
                selected = []
                def direct(cases, *args, **kwargs):
                    selected.extend(c['id'] for c in cases)
                argv = ['runner', '--jit', str(Path(sys.executable)), '--logs', temporary, *options]
                with mock.patch.object(sys, 'argv', argv), \
                     mock.patch.object(runner, 'load_manifest', return_value={'cases': cases}), \
                     mock.patch.object(runner, 'direct_regression', side_effect=direct):
                    self.assertEqual(runner.main(), 0)
                self.assertEqual(selected, expected)
                results, = Path(temporary).glob('run-*/results.json')
                skipped = [c['id'] for c in json.loads(results.read_text()) if c['status'] == 'MANUAL']
                self.assertEqual(skipped, ['network'] if not options else [])

    def test_hosts_fixture_and_profiles_are_isolated(self):
        spec = importlib.util.spec_from_file_location('native_regression', QUALITY / 'run_native_regression.py')
        runner = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(runner)
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            observed = []
            def execute(command, cwd, env, logs, name, timeout):
                hosts = Path(env['VPP_DNS_VI_HOSTS_FILE'])
                self.assertTrue(hosts.is_relative_to(cwd))
                self.assertIn('203.0.113.21 fixture.test alias.test\n', hosts.read_text())
                self.assertEqual(env['VPP_DNS_VI_SERVER'], '')
                self.assertEqual(env['VPP_SOCKET_VI_ONLY'], '0')
                self.assertEqual(env['PATH'], runner.jit_environment({})['PATH'])
                profile = Path(env['VPP_COMPILER_PROFILE_FILE'])
                self.assertEqual(profile, logs / 'compiler.profile')
                observed.append(profile)
                (logs / 'run.stdout').write_bytes(b'ok\n')
                (logs / 'run.stderr').write_bytes(b'')
                return 0
            env = dict(os.environ, VPP_COMPILER_PROFILE_FILE=str(root / 'shared.profile'))
            case = dict(id='hosts', suite='i32', source='unused.vi', hosts_fixture=True, stdout='ok\n')
            with mock.patch.object(runner, 'execute', side_effect=execute):
                for index in range(2):
                    runner.run_case(case, None, root / str(index), env, 1, jit=Path(sys.executable))
            self.assertNotEqual(*observed)
            self.assertEqual(env['VPP_COMPILER_PROFILE_FILE'], str(root / 'shared.profile'))

    def test_reviewed_sources_skip_copies_and_edits_restore_isolation(self):
        spec = importlib.util.spec_from_file_location('native_regression', QUALITY / 'run_native_regression.py')
        runner = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(runner)
        cases = runner.load_manifest()['cases']
        case = next(c for c in cases if c['id'] == 'anonymous_functions')
        for reviewed in runner.FIXTURE_FREE_SOURCES:
            matching = [c for c in cases if c['source'] == reviewed and runner.fixture_free(c, ROOT / reviewed)]
            self.assertTrue(matching, f'fixture-free review no longer matches: {reviewed}')
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            checkout = root / 'checkout'
            tests = checkout / 'scripts/test'
            source = checkout / case['source']
            expected = checkout / case['expected']
            source.parent.mkdir(parents=True)
            expected.parent.mkdir(parents=True)
            (checkout / 'gói').mkdir()
            shutil.copyfile(ROOT / case['source'], source)
            shutil.copyfile(ROOT / case['expected'], expected)
            observed = []
            def execute(command, cwd, env, logs, name, timeout):
                self.assertEqual(command[1:3], ['--dynamic', source])
                self.assertEqual(Path(env['VPP_PREFERENCES_HOME']), cwd / 'preferences')
                observed.append(cwd)
                for relative in ('scripts/test', 'gói', 'fixtures', 'expected'):
                    self.assertEqual((cwd / relative).is_dir(), len(observed) > 1)
                if len(observed) > 1:
                    (cwd / 'scripts/test' / source.relative_to(tests)).write_bytes(b'private edit')
                    self.assertNotEqual(source.read_bytes(), b'private edit')
                (logs / 'run.stdout').write_bytes(expected.read_bytes())
                (logs / 'run.stderr').write_bytes(b'')
                return 0
            with mock.patch.object(runner, 'ROOT', checkout), \
                 mock.patch.object(runner, 'TESTS', tests), \
                 mock.patch.object(runner, 'execute', side_effect=execute):
                runner.run_case(case, None, root / 'first', os.environ, 1, jit=Path(sys.executable))
                source.write_bytes(source.read_bytes() + b'\n// changed\n')
                runner.run_case(case, None, root / 'second', os.environ, 1, jit=Path(sys.executable))
            self.assertNotEqual(*observed)
            self.assertFalse(any(cwd.exists() for cwd in observed))

    def test_raw_jit_abi_matches_both_assembly_resolvers(self):
        source = (ROOT / 'gói/biên dịch/JIT.vi').read_text(encoding='utf-8')
        arm = (ROOT / 'scripts/ASM/macos/aot_arm64/jit.inc').read_text(encoding='utf-8')
        x86 = (ROOT / 'scripts/ASM/common/vpp_jit_x86_64.inc').read_text(encoding='utf-8')
        mapping = {int(i): name for name, i in re.findall(
            r'nếu \(tên == "(vpp_native_\w+)"\) \{ id = (\d+); \}', source)}
        arm_mapping = {int(i): name for i, name in re.findall(
            r'Ljit_abi_(\d+):\n    adrp x24, _(vpp_native_\w+)@PAGE', arm)}
        x86_mapping = {int(i): name for i, name in re.findall(
            r'\.Lvpp_jit_abi_(\d+):\n    leaq (vpp_native_\w+)\(%rip\)', x86)}
        self.assertTrue(mapping)
        self.assertEqual(mapping, arm_mapping)
        self.assertEqual(mapping, x86_mapping)
        for i in mapping:
            self.assertIn(f'cmp w20, #{i}\n    b.eq Ljit_abi_{i}', arm)
            self.assertIn(f'cmpl ${i}, %r12d\n    je .Lvpp_jit_abi_{i}', x86)

    def test_full_jit_includes_i32_without_shards(self):
        spec = importlib.util.spec_from_file_location('native_regression', QUALITY / 'run_native_regression.py')
        runner = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(runner)
        expected = [c['id'] for c in runner.load_manifest()['cases'] if c['suite'] in ('full', 'i32', 'guest')]
        blocked = [(c['id'], runner.toolchain_reason(c, jit_mode=True))
                   for c in runner.load_manifest()['cases'] if c['id'] in expected
                   and runner.toolchain_reason(c, jit_mode=True)]
        self.assertEqual(blocked, [])
        result = subprocess.run([sys.executable, str(QUALITY / 'run_native_regression.py'),
                                 '--suite', 'full', '--backend', 'jit', '--list'],
                                capture_output=True, encoding='utf-8', check=True)
        self.assertCountEqual([line.split(' [')[0] for line in result.stdout.splitlines()], expected)
        self.assertIn('kiem_tra_jit_guest_boundary', expected)
        self.assertNotIn('kiem_tra_jit_vpp', expected)
        host = subprocess.run([sys.executable, str(QUALITY / 'run_native_regression.py'),
                               '--suite', 'host', '--backend', 'aot', '--list'],
                              capture_output=True, encoding='utf-8', check=True)
        self.assertIn('kiem_tra_jit_vpp', host.stdout)
        self.assertNotIn('kiem_tra_jit_guest_boundary', host.stdout)
        for suite, backend in (('host', 'jit'), ('guest', 'aot')):
            invalid = subprocess.run([sys.executable, str(QUALITY / 'run_native_regression.py'),
                                      '--suite', suite, '--backend', backend, '--list'],
                                     capture_output=True, encoding='utf-8')
            self.assertNotEqual(invalid.returncode, 0)
            self.assertIn('requires --backend', invalid.stderr)

    def test_raw_jit_keeps_production_function_bodies(self):
        spec = importlib.util.spec_from_file_location('prepare_raw_jit', QUALITY / 'prepare_raw_jit.py')
        raw = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(raw)
        originals = {}
        paths = [ROOT / 'gói/biên dịch/bản địa/môi trường thực thi.vi',
                 ROOT / 'gói/biên dịch/bản địa/trình liên kết elf.vi']
        paths += [ROOT / 'gói/máy ảo' / (part + '.vi') for part in raw.VM_PARTS]
        stems = ('native_heap_allocator', 'native_directory_decode', 'native_socket_cleanup',
                 'native_elf_partial_linker_archive', 'native_elf_linker_archive')
        paths += [ROOT / 'scripts/test/fixtures' / (stem + '.vi') for stem in stems]
        for path in paths:
            for name, definition in raw.functions(path.read_text(encoding='utf-8'), path):
                if name != 'chính':
                    originals[name] = definition[0]
        with tempfile.TemporaryDirectory() as directory:
            for stem in stems:
                source = ROOT / 'scripts/test/fixtures' / (stem + '.vi')
                destination = raw.prepare(source, Path(directory) / (stem + '.vi'),
                                          vm_core=stem in stems[:3])
                selected = dict(raw.functions(destination.read_text(encoding='utf-8'), destination))
                self.assertIn('chính', selected)
                for name, definition in selected.items():
                    if name != 'chính':
                        self.assertEqual(definition[0], originals[name])
                self.assertNotIn('thực thi liên kết bên ngoài', selected)

    def test_raw_runtime_abi_matches_bootstrap_arities(self):
        abi = (ROOT / 'gói/biên dịch/abi lõi bản địa.vi').read_text(encoding='utf-8')
        parser = (ROOT / 'gói/biên dịch/bản địa/phân tích cú pháp.vi').read_text(encoding='utf-8')
        lowerer = (ROOT / 'gói/biên dịch/mã máy hạ biểu diễn trung gian.vi').read_text(encoding='utf-8')
        arities = {int(i): int(n) for i, n in re.findall(
            r'nếu \(mã định danh == (\d+)\) \{ trả về (\d+);', parser)}
        entries = re.findall(r'"id": (\d+), "symbol": "(vpp_native_\w+)", "arity": (\d+)', abi)
        for i, symbol, arity in entries:
            if int(i) in range(62, 76):
                self.assertEqual(int(arity), arities[int(i)], symbol)
                self.assertIn(f' nếu (mục ký hiệu == "{symbol}") {{ trả về {arity}; }};', lowerer)

    def test_diagnostics_are_eligible_for_jit(self):
        spec = importlib.util.spec_from_file_location('native_regression', QUALITY / 'run_native_regression.py')
        runner = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(runner)
        cases = runner.load_manifest()['cases']
        diagnostic_cases = [case for case in cases if any(k in case for k in
                            ('run_diagnostic_regex', 'run_forbidden_regex', 'diagnostic', 'compile_reject'))]
        self.assertTrue(diagnostic_cases)
        self.assertTrue(all(runner.jit_eligible(case, True) for case in diagnostic_cases))

    def test_full_shards_keep_all_cases_and_module_groups(self):
        spec = importlib.util.spec_from_file_location('native_regression', QUALITY / 'run_native_regression.py')
        runner = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(runner)
        cases = [c for c in runner.load_manifest()['cases'] if c['suite'] == 'full']
        for module_suites in (False, True):
            shards = runner.partition(cases, 4, module_suites)
            self.assertCountEqual([c['id'] for shard in shards for c in shard],
                                  [c['id'] for c in cases])
            self.assertTrue(all(shards))
            self.assertTrue(all(not c.get('http') for shard in shards[1:] for c in shard))
            for host in ('Darwin', 'Linux', 'Windows'):
                def active(selection):
                    return [c for c in selection if 'pending' not in c and
                            (not c.get('platforms') or host in c['platforms'])]
                applicable = active(cases)
                self.assertCountEqual([c['id'] for shard in shards for c in active(shard)],
                                      [c['id'] for c in applicable])
                if module_suites:
                    expected = runner.plan_module_suites(applicable)
                    actual = {}
                    for shard in shards:
                        for name, members in runner.plan_module_suites(active(shard)).items():
                            self.assertNotIn(name, actual)
                            actual[name] = [c['id'] for c, _ in members]
                    self.assertEqual(actual, {name: [c['id'] for c, _ in members]
                                              for name, members in expected.items()})

    def test_nested_runner_uses_http_port_before_outer_server(self):
        spec = importlib.util.spec_from_file_location('native_regression', QUALITY / 'run_native_regression.py')
        runner = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(runner)
        cases = [{'id': 'http-client', 'suite': 'full', 'http': True},
                 {'id': 'kiem_tra_regression_runner', 'suite': 'full', 'tooling_test': True}]
        events = []
        def run_case(case, *args, phase, **kwargs):
            events.append((phase, case['id']))
            return True
        def start_http(*args):
            events.append(('start', 'http-server'))
            return object()
        with tempfile.TemporaryDirectory() as tmp, \
             mock.patch.object(runner, 'run_case', side_effect=run_case), \
             mock.patch.object(runner, 'prepare_http', return_value=Path(tmp) / 'server'), \
             mock.patch.object(runner, 'start_prepared_http', side_effect=start_http), \
             mock.patch.object(runner, 'stop_http'):
            record = mock.Mock()
            runner.staged_regression(cases, Path(tmp) / 'vpp', Path(tmp), {}, 1, 2, record)
        self.assertLess(events.index(('run', 'kiem_tra_regression_runner')),
                        events.index(('start', 'http-server')))
        self.assertLess(events.index(('start', 'http-server')),
                        events.index(('run', 'http-client')))
        self.assertEqual(record.call_count, 2)
        self.assertTrue(all(c.args[1] == 'PASS' for c in record.call_args_list))

    def test_prebuilt_helpers_and_nested_http_lifecycle_never_compile(self):
        spec = importlib.util.spec_from_file_location('native_regression', QUALITY / 'run_native_regression.py')
        runner = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(runner)
        cases = [{'id': 'http-client', 'suite': 'full', 'http': True},
                 {'id': 'dns-client', 'suite': 'full', 'dns_mock': True},
                 {'id': 'kiem_tra_regression_runner', 'suite': 'full', 'tooling_test': True}]
        events = []
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            artifacts, logs = root / 'artifact', root / 'logs'
            logs.mkdir()
            ready = []
            for index, case in enumerate(cases):
                directory = artifacts / str(index)
                directory.mkdir(parents=True)
                binary = directory / runner.executable_name('program')
                binary.write_text('prebuilt')
                if case.get('dns_mock'):
                    (directory / runner.executable_name('dns-server')).write_text('DNS helper')
                ready.append(dict(id=case['id'], directory=str(index),
                                  binary=binary.relative_to(artifacts).as_posix(), selector=None))
            server = artifacts / runner.executable_name('server')
            server.write_text('HTTP helper')
            plan = dict(ready=ready, checks=[], http=server.name)

            def run_case(case, *args, phase, work, prepared_binary, **kwargs):
                self.assertEqual(phase, 'run')
                self.assertEqual(prepared_binary.read_text(), 'prebuilt')
                if case.get('dns_mock'):
                    self.assertEqual((work / runner.executable_name('dns-server')).read_text(), 'DNS helper')
                events.append(case['id'])

            def start_http(binary, *args):
                self.assertEqual(binary.read_text(), 'HTTP helper')
                events.append('start-http')
                return object()

            with mock.patch.object(runner, 'build', side_effect=AssertionError('unexpected compilation')), \
                 mock.patch.object(runner, 'run_case', side_effect=run_case), \
                 mock.patch.object(runner, 'start_prepared_http', side_effect=start_http), \
                 mock.patch.object(runner, 'stop_http') as stop:
                record = mock.Mock()
                runner.run_prepared_regression(cases, root / 'vpp', artifacts, plan, logs, {}, 1, record)
            self.assertEqual(events, ['kiem_tra_regression_runner', 'start-http', 'http-client', 'dns-client'])
            self.assertTrue(all(c.args[1] == 'PASS' for c in record.call_args_list))
            stop.assert_called_once()


class WindowsRunnerTests(unittest.TestCase):
    def test_packaged_runner_preserves_selection_paths_and_exit_code(self):
        spec = importlib.util.spec_from_file_location('windows_bootstrap', QUALITY / 'check_windows_full_bootstrap.py')
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        with tempfile.TemporaryDirectory(prefix='vpp windows runner ') as directory:
            package = Path(directory)
            clang = package / 'clang.exe'
            compiler = package / 'custom compiler.exe'
            clang.touch()
            compiler.touch()
            argv = ['runner', '--clang', str(clang), 'regression', str(package),
                    '--suite', 'smoke', '--backend', 'mixed', '--compiler', str(compiler),
                    '--case', 'kiem_tra_aot_i32_run', '--timeout', '37', '--shard-count', '4',
                    '--shard-index', '2', '--phase', 'run', '--artifacts', str(package / 'tests'),
                    '--jit', str(package / 'bin/vpp-jit.exe'), '--logs', str(package / 'logs')]
            with mock.patch.object(sys, 'argv', argv), \
                 mock.patch.object(module.platform, 'system', return_value='Windows'), \
                 mock.patch.object(module.platform, 'machine', return_value='AMD64'), \
                 mock.patch.object(module.subprocess, 'call', return_value=7) as run:
                self.assertEqual(module.main(), 7)
            command = run.call_args.args[0]
            for option, value in (('--compiler', str(compiler.resolve())), ('--suite', 'smoke'), ('--backend', 'mixed'),
                                  ('--case', 'kiem_tra_aot_i32_run'), ('--timeout', '37'),
                                  ('--shard-count', '4'), ('--shard-index', '2'),
                                  ('--phase', 'run'), ('--artifacts', str((package / 'tests').resolve())),
                                  ('--jit', str((package / 'bin/vpp-jit.exe').resolve()))):
                self.assertEqual(command[command.index(option) + 1], value)
            env = run.call_args.kwargs['env']
            self.assertEqual(env['VPP_HOME'], (package.resolve() / 'share/vpp').as_posix())
            self.assertEqual(env['VPP_AOT_ASSEMBLER'], clang.resolve().as_posix())


@unittest.skipUnless(os.name == 'posix', 'Fake executables use a Python shebang')
class PreparedRegressionTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='vpp prepared tests ')
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        for name in ('scripts/quality', 'scripts/test/fixtures', 'gói', 'bin'):
            (self.root / name).mkdir(parents=True)
        for name in ('run_native_regression.py', 'native_golden_costs.tsv'):
            shutil.copyfile(QUALITY / name, self.root / 'scripts/quality' / name)
        cases = []
        names = ['kiem_tra_bo_qua', 'kiem_tra_boolean', 'kiem_tra_so_thuc',
                 *[f'regular{i}' for i in range(16)], 'reject', 'dump']
        for name in names:
            source = f'scripts/test/{name}.vi'
            (self.root / source).write_text('hàm chính() { in "ok"; };\n', encoding='utf-8')
            case = dict(id=name, source=source, suite='full')
            if name == 'regular0':
                case['jit'] = True
            if name == 'reject':
                case['compile_reject'] = True
            elif name == 'dump':
                case['dump'] = 'dump-ir'
            else:
                case['expected'] = f'scripts/test/{name}.expected'
                (self.root / case['expected']).write_text('ok\n')
            cases.append(case)
        (self.root / 'scripts/test/regression.json').write_text(
            json.dumps(dict(cases=cases, unregistered_sources={})), encoding='utf-8')
        self.compiler = self.root / 'bin/vpp'
        self.calls = self.root / 'compiler-calls'
        self.compiler.write_text(f'#!{sys.executable}\n' + '''import json, os, pathlib, sys
with open(os.environ['VPP_PREPARED_TEST_CALLS'], 'a') as log:
    log.write(json.dumps(sys.argv[1:]) + '\\n')
program = "#!" + sys.executable + "\\n" + """from pathlib import Path
import os
assert not Path('run-once').exists(), 'dirty test workspace'
Path('run-once').touch()
print('bad' if os.environ.get('VPP_PREPARED_TEST_FAIL') else 'ok')
"""
def publish(source, output):
    if pathlib.Path(source).stem == 'reject':
        sys.exit(1)
    path = pathlib.Path(output)
    path.write_text(program)
    path.chmod(0o755)
if sys.argv[1] == 'build':
    publish(sys.argv[2], sys.argv[4])
elif sys.argv[1] == 'batch-build':
    for index in range(2, len(sys.argv), 2):
        publish(sys.argv[index], sys.argv[index+1])
        print('VPP_BATCH_BUILD', index-1, 1)
else:
    print('stable compiler dump')
''')
        self.compiler.chmod(0o755)
        self.artifacts = self.root / 'build-artifact'

    def invoke(self, phase, *options, status=0, fail=False):
        result = subprocess.run([
            sys.executable, str(self.root / 'scripts/quality/run_native_regression.py'),
            '--compiler', str(self.compiler), '--phase', phase,
            *(['--artifacts', str(self.artifacts)] if phase != 'all' else []),
            '--logs', str(self.root / 'logs'), *options],
            env=dict(os.environ, VPP_PREPARED_TEST_CALLS=str(self.calls),
                     VPP_PREPARED_TEST_FAIL='1' if fail else ''),
            capture_output=True, encoding='utf-8', timeout=30)
        self.assertEqual(result.returncode, status, result.stdout + result.stderr)
        return result

    def test_relocated_artifact_runs_twice_without_compiler_or_dirty_workspace(self):
        options = ('--case', 'regular0', '--case', 'reject', '--case', 'dump')
        self.invoke('build', *options)
        self.assertNotIn('run-once', [p.name for p in self.artifacts.rglob('*')])
        calls = self.calls.read_text()
        relocated = self.root / 'extracted artifact'
        self.artifacts.rename(relocated)
        self.artifacts = relocated
        self.compiler.chmod(0o644)  # A run job cannot execute this compiler.
        for _ in range(2):
            result = self.invoke('run', *options)
            self.assertIn('3 passed, 0 failed', result.stdout)
            self.assertIn('checked during build', result.stdout)
        self.assertEqual(self.calls.read_text(), calls)
        self.assertFalse(any(p.name == 'run-once' for p in self.artifacts.rglob('*')))

    def test_batches_and_shared_modules_are_reused_and_runtime_failures_still_fail(self):
        options = tuple(arg for name in ('kiem_tra_bo_qua', 'kiem_tra_boolean', 'kiem_tra_so_thuc',
                                          'regular0', 'regular1') for arg in ('--case', name))
        self.invoke('build', *options, '--jobs', '1', '--batch-size', '2', '--module-suites')
        calls = [json.loads(line) for line in self.calls.read_text().splitlines()]
        self.assertEqual([c[0] for c in calls].count('batch-build'), 1)
        self.assertEqual([c[0] for c in calls].count('build'), 1)
        self.compiler.chmod(0o644)
        self.invoke('run', *options, status=1, fail=True)
        result = self.invoke('run', *options)
        self.assertIn('5 passed, 0 failed', result.stdout)
        self.assertEqual(len(self.calls.read_text().splitlines()), 2)

    def test_jit_runs_source_without_build_or_fallback(self):
        jit = self.root / 'bin/vpp-jit'
        jit_calls = self.root / 'jit-calls'
        jit.write_text(f'#!{sys.executable}\n' + """import os, pathlib, sys
assert sys.argv[1] == '--dynamic'
assert pathlib.Path(sys.argv[2]).is_absolute()
assert os.environ['VPP_AOT_ASSEMBLER'] == '/assembler-must-not-run'
assert os.environ['VPP_AOT_LINKER'] == '/linker-must-not-run'
assert not pathlib.Path('program').exists()
with open(""" + repr(str(jit_calls)) + """, 'a') as log:
    log.write(pathlib.Path(sys.argv[2]).stem + '\\n')
print('bad' if os.environ.get('VPP_PREPARED_TEST_FAIL') else 'ok')
""")
        jit.chmod(0o755)
        options = ('--case', 'regular0', '--case', 'regular1', '--jit', str(jit))
        self.invoke('build', *options)
        plan = json.loads((self.artifacts / 'build.json').read_text(encoding='utf-8'))
        self.assertEqual(plan['jit_cases'], ['regular0'])
        self.assertEqual([c['id'] for c in plan['ready']], ['regular1'])
        self.assertFalse(jit_calls.exists())
        calls = self.calls.read_text()
        self.assertEqual(len(calls.splitlines()), 1)
        self.compiler.chmod(0o644)
        for _ in range(2):
            result = self.invoke('run', *options)
            self.assertIn('2 passed, 0 failed', result.stdout)
        result = self.invoke('run', *options, status=1, fail=True)
        self.assertIn('FAIL regular0', result.stdout)
        self.assertEqual(jit_calls.read_text().splitlines(), ['regular0'] * 3)
        self.assertEqual(self.calls.read_text(), calls)
        with jit.open('a') as stream:
            stream.write('# changed JIT\n')
        self.invoke('run', *options, status=2)

    def test_direct_jit_checks_args_and_syntax_without_aot(self):
        manifest_path = self.root / 'scripts/test/regression.json'
        manifest = json.loads(manifest_path.read_text(encoding='utf-8'))
        next(c for c in manifest['cases'] if c['id'] == 'regular1')['args'] = ['đối số']
        manifest_path.write_text(json.dumps(manifest), encoding='utf-8')
        jit = self.root / 'bin/vpp-jit'
        jit.write_text(f'#!{sys.executable}\n' + """import os, pathlib, sys
assert os.environ['VPP_AOT_ASSEMBLER'] == '/assembler-must-not-run'
assert not pathlib.Path('program').exists()
name = pathlib.Path(sys.argv[2]).stem
if name == 'reject':
    assert sys.argv[1] == '--check-dynamic'
    print('unrelated failure' if os.environ.get('VPP_PREPARED_TEST_FAIL') else 'V++ JIT: từ chối cú pháp')
    sys.exit(1)
assert sys.argv[1] == '--dynamic'
assert sys.argv[3:] == (['đối số'] if name == 'regular1' else [])
print('ok')
""", encoding='utf-8')
        jit.chmod(0o755)
        options = ('--backend', 'jit', '--jit', str(jit), '--jobs', '2',
                   '--case', 'regular0', '--case', 'regular1', '--case', 'reject')
        result = self.invoke('all', *options)
        self.assertIn('3 passed, 0 failed', result.stdout)
        self.assertFalse(self.calls.exists())
        result = self.invoke('all', *options, status=1, fail=True)
        self.assertIn('FAIL reject', result.stdout)
        self.assertFalse(self.calls.exists())

    def test_mixed_regression_routes_only_qualified_guests_to_jit(self):
        jit = self.root / 'bin/vpp-jit'
        jit.write_text(f'#!{sys.executable}\n' + """import os, pathlib, sys
name = pathlib.Path(sys.argv[2]).stem
if name == 'reject':
    assert sys.argv[1] == '--check-dynamic'
    print('V++ JIT: từ chối cú pháp')
    sys.exit(1)
assert name == 'regular0' and sys.argv[1] == '--dynamic'
print('bad' if os.environ.get('VPP_PREPARED_TEST_FAIL') else 'ok')
""", encoding='utf-8')
        jit.chmod(0o755)
        options = ('--backend', 'mixed', '--jit', str(jit), '--jobs', '2', '--case', 'regular0',
                   '--case', 'regular1', '--case', 'reject')
        result = self.invoke('all', *options)
        self.assertIn('2 direct JIT cases, 1 AOT/toolchain cases', result.stdout)
        self.assertIn('3 passed, 0 failed', result.stdout)
        calls = [json.loads(line) for line in self.calls.read_text().splitlines()]
        self.assertEqual(len(calls), 1)
        self.assertEqual(Path(calls[0][1]).stem, 'regular1')
        result = self.invoke('all', *options, status=1, fail=True)
        self.assertIn('FAIL regular0', result.stdout)
        calls = [json.loads(line) for line in self.calls.read_text().splitlines()]
        self.assertEqual([Path(call[1]).stem for call in calls], ['regular1', 'regular1'])

    def test_full_jit_runs_dump_without_toolchain(self):
        jit = self.root / 'bin/vpp-jit'
        jit.write_text(f'#!{sys.executable}\n' + """import os, pathlib, sys
assert sys.argv[1] == '--dynamic'
assert pathlib.Path(sys.argv[2]).stem in ('regular0', 'regular1', 'dump')
if pathlib.Path(sys.argv[2]).stem == 'dump':
    assert pathlib.Path(os.environ['VPP_TEST_SOURCE']).stem == 'dump'
    print('stable compiler dump')
else:
    print('bad' if os.environ.get('VPP_PREPARED_TEST_FAIL') else 'ok')
""")
        jit.chmod(0o755)
        selection = ('--case', 'regular0', '--case', 'regular1', '--case', 'dump')
        self.compiler.unlink()
        command = [sys.executable, str(self.root / 'scripts/quality/run_native_regression.py'),
                   '--jit', str(jit), '--logs', str(self.root / 'logs'), *selection]
        for failed in (False, True):
            result = subprocess.run(command, env=dict(os.environ, VPP_PREPARED_TEST_FAIL='1' if failed else ''),
                                    capture_output=True, encoding='utf-8', timeout=30)
            self.assertEqual(result.returncode, int(failed), result.stdout + result.stderr)
            self.assertIn('PASS dump', result.stdout)
            self.assertIn('3 direct JIT cases, 0 cases requiring JIT migration; no builds', result.stdout)
            self.assertFalse(self.calls.exists())

    def test_toolchain_mode_runs_only_backend_specific_checks(self):
        result = self.invoke('all', '--backend', 'toolchain', '--case', 'regular0', '--case', 'dump', '--jobs', '1')
        self.assertIn('1 passed, 0 failed', result.stdout)
        calls = [json.loads(line) for line in self.calls.read_text().splitlines()]
        self.assertEqual([call[0] for call in calls], ['dump-ir', 'dump-ir'])

    def test_missing_binary_fails_without_rebuild(self):
        options = ('--case', 'regular0')
        self.invoke('build', *options)
        calls = self.calls.read_text()
        plan = json.loads((self.artifacts / 'build.json').read_text(encoding='utf-8'))
        (self.artifacts / plan['ready'][0]['binary']).unlink()
        result = self.invoke('run', *options, status=2)
        self.assertIn('missing artifact file', result.stderr)
        self.assertEqual(self.calls.read_text(), calls)

    def test_changed_compiler_or_source_rejects_stale_artifact(self):
        options = ('--case', 'regular0')
        self.invoke('build', *options)
        source = self.root / 'scripts/test/regular0.vi'
        original = source.read_bytes()
        source.write_bytes(original + b'// changed\n')
        self.invoke('run', *options, status=2)
        source.write_bytes(original)
        with self.compiler.open('a') as stream:
            stream.write('# changed compiler\n')
        self.invoke('run', *options, status=2)
        self.assertEqual(len(self.calls.read_text().splitlines()), 1)


if __name__ == '__main__':
    unittest.main()
