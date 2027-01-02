"""Contract tests for the installed arena probe. These fixtures do not run the engine."""
import argparse
import io
import queue
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from RunFPSArenaInput import ArenaChild, Child, adapter, check_build, digest, evaluate, hardware_identity, sample


class ArenaOutputTests(unittest.TestCase):
    def read_output(self, kind, payload):
        child = object.__new__(kind)
        child.lines, child.queue = [], queue.Queue()
        child.process = argparse.Namespace(stdout=io.BytesIO(payload))
        child._read()
        last = None
        while (item := child.queue.get_nowait()) is not None:
            last = item
        return last

    def test_verbose_arena_stays_bounded(self):
        line = b'x' * 1023 + b'\n'
        self.assertIsInstance(self.read_output(Child, line * 129), ValueError)
        self.assertEqual(self.read_output(ArenaChild, line * 1024), line.decode())
        for payload in (line * 1025, b'x' * 16385, b'bad\0line', b'\xff'):
            with self.subTest(size=len(payload)):
                self.assertIsInstance(self.read_output(ArenaChild, payload), ValueError)


def frame(index, keys, x, stats=(0, 0, 0, 0), hp=100):
    kills, deaths, respawns, score = stats
    return sample(f'SPARK_FPS_ARENA frame={index} keys={keys} active={int(index > 0)} dev=0 auto=0 '
                  f'player={x},1,0 camera={x},2,0 health={hp} kills={kills} deaths={deaths} '
                  f'respawns={respawns} score={score}')


class ArenaProbeTests(unittest.TestCase):
    def setUp(self):
        self.frames = [frame(i, mask, int(i == 4)) for i, mask in enumerate((0, 1, 0, 2, 0))]
        self.gpu = 'NVIDIA GeForce RTX 5070 Ti'
        self.device = 'SPARK_D3D11_ADAPTER vendor=10de device=2c05 driver=32.0.15.0001 name=' + self.gpu
        self.warp = 'SPARK_D3D11_DEVICE driver=warp certification=software-only'

    def test_motion_does_not_prove_combat(self):
        report = evaluate(self.frames, True)
        self.assertEqual(report['movementMetres'], {'player': 1, 'camera': 1})
        self.assertFalse(report['revivedAfterDeath'])

    def test_independent_camera_and_player_displacement(self):
        for key in ('player', 'camera'):
            with self.subTest(key=key), self.assertRaises(ValueError):
                evaluate(self.frames[:-1] + [dict(self.frames[-1], **{key: (0, 100, 0)})], True)

    def test_invalid_input_or_build(self):
        for change in ({'dev': 1}, {'frame': 3}, {'keys': 2}, {'health': 0}, {'active': 0}):
            with self.subTest(change=change), self.assertRaises(ValueError):
                evaluate(self.frames[:-1] + [dict(self.frames[-1], **change)], True)
        with self.assertRaises(ValueError):
            evaluate(self.frames, False)

    def test_requires_ordered_score_death_and_revive(self):
        kill = frame(5, 0, 1, (1, 0, 0, 100))
        death = frame(6, 0, 1, (1, 1, 0, 90), hp=0)
        revived = frame(7, 0, 1, (1, 1, 1, 90))
        self.assertTrue(evaluate(self.frames + [kill, death, revived], True)['revivedAfterDeath'])
        for sequence in ([death, revived], [kill, revived], [kill, death, dict(revived, health=0)],
                         [dict(kill, score=0), death, revived], [kill, dict(death, health=50), revived]):
            self.assertFalse(evaluate(self.frames + sequence, True)['revivedAfterDeath'])

    def test_standalone_module_and_host_must_match_their_own_builds(self):
        with tempfile.TemporaryDirectory() as temp:
            source = Path(temp).resolve()
            host = source / 'host'
            consumer = source / 'consumer'
            module = source / 'GameModules/SparkGameFPS'
            package = source / 'package'
            for folder in (host / 'bin/Release', consumer / 'Release', module, package):
                folder.mkdir(parents=True)
            (package / 'SparkEngineConfig.cmake').touch()
            (host / 'CMakeCache.txt').write_text(f'CMAKE_HOME_DIRECTORY:INTERNAL={source.as_posix()}\n', encoding='utf8')
            settings = (f'CMAKE_HOME_DIRECTORY:INTERNAL={module.as_posix()}\n'
                        f'SparkEngine_DIR:PATH={package.as_posix()}\n')
            (consumer / 'CMakeCache.txt').write_text(settings, encoding='utf8')
            images = {}
            files = [host / 'bin/Release/SparkEngine.exe', host / 'bin/Release/SparkRuntime.dll',
                     consumer / 'Release/SparkGameFPS.dll',
                     consumer / 'Release/SparkGameFPS.dll.sparkabi']
            for path in files:
                path.write_bytes(path.name.encode())
                images[path.name] = digest(path)
            revision = 'a' * 40
            with patch('subprocess.check_output', side_effect=[revision, b'']):
                self.assertTrue(check_build(host, source, revision, images, False, consumer)['standaloneSDKModule'])
            for path in files:
                path.write_bytes(b'changed')
                with self.assertRaisesRegex(ValueError, 'installed/build mismatch'):
                    check_build(host, source, revision, images, False, consumer)
                path.write_bytes(path.name.encode())
            (consumer / 'CMakeCache.txt').write_text(settings.replace(module.as_posix(), source.as_posix()), encoding='utf8')
            with self.assertRaisesRegex(ValueError, 'wrong standalone'):
                check_build(host, source, revision, images, False, consumer)

    def test_device_selection_is_exact(self):
        self.assertEqual(adapter([self.device], self.gpu), self.device)
        self.assertEqual(adapter([self.warp], None), self.warp)
        for lines in ([], [self.warp], [self.device, self.warp], [self.device + ' extra'],
                      [self.device.replace('10de', '1002')], [self.device.replace('32.0.15.0001', '0.0.0.0')]):
            with self.subTest(lines=lines), self.assertRaises(ValueError):
                adapter(lines, self.gpu)

    def test_explicit_hardware_identity_does_not_accept_a_fallback(self):
        expected = hardware_identity('1002:13C0:AMD Radeon(TM) Graphics')
        record = 'SPARK_D3D11_ADAPTER vendor=1002 device=13c0 driver=32.0.21045.29003 name=AMD Radeon(TM) Graphics'
        self.assertEqual(adapter([record], expected), record)
        for lines in ([self.warp], [self.device], [record, self.warp], [record.replace('13c0', '13c1')],
                      [record.replace('1002', '10de')], [record + ' extra'], [record.replace('32.0.21045.29003', '0.0.0.0')]):
            with self.subTest(lines=lines), self.assertRaises(ValueError):
                adapter(lines, expected)
        for bad in ('1002', '1002:13c0:', '1414:008c:Microsoft Basic Render Driver'):
            with self.subTest(bad=bad), self.assertRaises(argparse.ArgumentTypeError):
                hardware_identity(bad)

    def test_shipping_build_binding(self):
        with tempfile.TemporaryDirectory() as raw:
            source = Path(raw).resolve()
            build = source / 'build'
            module = build / 'bin' / 'MinSizeRel' / 'SparkGameFPS.dll'
            module.parent.mkdir(parents=True)
            module.write_bytes(b'local fixture')
            images = {module.name: digest(module)}
            cache = build / 'CMakeCache.txt'
            settings = (f'CMAKE_HOME_DIRECTORY:INTERNAL={source.as_posix()}\n'
                        'SPARK_ENFORCE_WINDOWS_SHIPPING_TOOLCHAIN:BOOL=ON\n'
                        'ENABLE_DEVCOMMANDS_IN_SHIPPING:BOOL=OFF\n')
            cache.write_text(settings, encoding='utf-8')
            revision = 'a' * 40
            with patch('subprocess.check_output', side_effect=[revision, b'']):
                result = check_build(build, source, revision, images, True)
                self.assertEqual(result['configuration'], 'MinSizeRel')
            for responses in (['b' * 40], [revision, b' M file']):
                with patch('subprocess.check_output', side_effect=responses), self.assertRaises(ValueError):
                    check_build(build, source, revision, images, True)
            module.write_bytes(b'new bytes')
            with self.assertRaisesRegex(ValueError, 'installed/build mismatch'):
                check_build(build, source, revision, images, True)
            cache.write_text(settings.replace('BOOL=OFF', 'BOOL=ON'), encoding='utf-8')
            with self.assertRaisesRegex(ValueError, 'unlocked Shipping'):
                check_build(build, source, revision, images, True)


if __name__ == '__main__':
    unittest.main()
