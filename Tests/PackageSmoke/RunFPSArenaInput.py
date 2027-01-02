"""Exercise an installed FPS window with F11 and W. No global input or developer commands."""
import argparse
import json
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import time
import uuid

from RunFPSInputDispatch import Child, OwnedWindow, check_module_lifecycle, digest, plain, require


class ArenaChild(Child):
    # The shared runtime logs creation and teardown for each arena object.
    # Keep the dispatch probe's line, encoding, binary and deadline checks.
    max_stdout_bytes = 1024 * 1024


def sample(line):
    parts = line.strip().split()
    require(parts[0] == 'SPARK_FPS_ARENA', 'arena prefix')
    fields = dict(item.split('=', 1) for item in parts[1:])
    expected = 'frame keys active dev auto player camera health kills deaths respawns score'.split()
    require(len(parts) == 1 + len(expected) and set(fields) == set(expected), 'arena fields')
    for key in expected:
        if key in ('player', 'camera'):
            values = tuple(map(float, fields[key].split(',')))
            require(len(values) == 3 and all(map(math.isfinite, values)), 'invalid position')
            fields[key] = values
        elif key == 'health':
            fields[key] = float(fields[key])
            require(math.isfinite(fields[key]), 'invalid health')
        else:
            fields[key] = int(fields[key])
    require(fields['auto'] == 0, 'autopilot was active')
    return fields


def evaluate(frames, shipping):
    require(5 <= len(frames) <= 128, 'missing input transitions')
    require(all(a['frame'] < b['frame'] for a, b in zip(frames, frames[1:])), 'nonmonotonic input')
    require(all(f['dev'] == int(not shipping) for f in frames), 'unexpected developer command policy')
    require([f['keys'] for f in frames[:5]] == [0, 1, 0, 2, 0], 'expected F11 and W down/up')
    require(frames[0]['active'] == 0 and all(f['active'] == 1 for f in frames[1:5]), 'match did not start')
    require(all(f['health'] > 0 and f['deaths'] == 0 for f in frames[:5]), 'player not live during input')
    distance = {}
    for key in ('player', 'camera'):
        start, end = frames[2][key], frames[4][key]
        distance[key] = math.hypot(end[0] - start[0], end[2] - start[2])
        require(distance[key] >= 0.1, key + ' did not move horizontally')
    # Transitions are observed, never inferred from elapsed time or a successful exit.
    baseline = frames[0]
    kill = next((f for f in frames[4:] if f['kills'] > baseline['kills'] and
                 f['score'] > baseline['score']), None)
    death = next((f for f in frames if kill and f['frame'] > kill['frame'] and
                  f['deaths'] > kill['deaths'] and f['health'] <= 0), None)
    revived = any(death and f['frame'] > death['frame'] and f['respawns'] > death['respawns']
                  and f['health'] > 0 for f in frames)
    return {'movementMetres': distance, 'killAndScore': bool(kill), 'deathAfterKill': bool(death),
            'revivedAfterDeath': revived}


def hardware_identity(value):
    match = re.fullmatch(r'([0-9a-fA-F]{4}):([0-9a-fA-F]{4}):([^\r\n]+)', value)
    if not match or not match[3].strip() or match[1].lower() == '1414':
        raise argparse.ArgumentTypeError('expected hardware PCI vendor:device:name, e.g. 1002:13c0:AMD Radeon(TM) Graphics')
    return match[1].lower(), match[2].lower(), match[3].strip()


def adapter(lines, expected):
    devices = [s.strip() for s in lines if 'SPARK_D3D11_DEVICE' in s or 'SPARK_D3D11_ADAPTER' in s]
    require(len(devices) == 1, 'missing or ambiguous device')
    if not expected:
        require(devices[0] == 'SPARK_D3D11_DEVICE driver=warp certification=software-only', 'expected WARP')
    else:
        match = re.fullmatch(r'SPARK_D3D11_ADAPTER vendor=([0-9a-f]{4}) device=([0-9a-f]{4}) '
                             r'driver=(\d+\.\d+\.\d+\.\d+) name=(.+)', devices[0])
        require(match and match[3] != '0.0.0.0', 'hardware identity mismatch')
        if isinstance(expected, tuple):
            require((match[1], match[2], match[4]) == expected, 'hardware identity mismatch')
        else:
            require(match[1] == '10de' and match[4] == expected, 'hardware identity mismatch')
    return devices[0]


def check_build(build, source, revision, images, shipping, sdk_module_build=None):
    """Bind the staged files to the selected local build. This is not a build attestation."""
    cache = (build / 'CMakeCache.txt').read_text(encoding='utf-8').splitlines()
    roots = [line.partition('=')[2] for line in cache if line.startswith('CMAKE_HOME_DIRECTORY:INTERNAL=')]
    require(len(roots) == 1 and Path(roots[0]).resolve(strict=True) == source, 'wrong source tree')
    config = 'MinSizeRel' if shipping else 'Release'
    if shipping:
        require('SPARK_ENFORCE_WINDOWS_SHIPPING_TOOLCHAIN:BOOL=ON' in cache and
                'ENABLE_DEVCOMMANDS_IN_SHIPPING:BOOL=OFF' in cache, 'unlocked Shipping build')
    module_dir = build / 'bin' / config
    if sdk_module_build is not None:
        module_cache = (sdk_module_build / 'CMakeCache.txt').read_text(encoding='utf-8').splitlines()
        roots = [line.partition('=')[2] for line in module_cache if line.startswith('CMAKE_HOME_DIRECTORY:INTERNAL=')]
        require(len(roots) == 1 and Path(roots[0]).resolve(strict=True) == source / 'GameModules/SparkGameFPS',
                'wrong standalone FPS source tree')
        packages = [line.partition('=')[2] for line in module_cache if line.startswith('SparkEngine_DIR:PATH=')]
        require(len(packages) == 1 and (Path(packages[0]) / 'SparkEngineConfig.cmake').is_file(),
                'missing installed engine package')
        module_dir = sdk_module_build / config
        require(set(images) == {'SparkEngine.exe', 'SparkRuntime.dll', 'SparkGameFPS.dll', 'SparkGameFPS.dll.sparkabi'},
                'expected standalone host, runtime, module and sidecar')
    for name, expected in images.items():
        directory = build / 'bin' / config if name in ('SparkEngine.exe', 'SparkRuntime.dll') else module_dir
        require(digest(directory / name) == expected, 'installed/build mismatch: ' + name)
    require(re.fullmatch('[a-f0-9]{40}', revision), 'expected source commit')
    head = subprocess.check_output(['git', '-C', source, 'rev-parse', 'HEAD'], text=True, timeout=10).strip()
    require(head == revision, 'unexpected checkout revision')
    require(not subprocess.check_output(['git', '-C', source, 'status', '--porcelain'], timeout=30),
            'uncommitted source changes')
    return {'checkoutCommit': head, 'configuration': config, 'installedImagesMatchBuild': True,
            'standaloneSDKModule': sdk_module_build is not None}


def run(args):
    require(os.name == 'nt', 'Windows required')
    source = Path(__file__).resolve().parents[2]
    install = plain(args.install.resolve())
    host, module = (plain(install / 'bin' / name) for name in ('SparkEngine.exe', 'SparkGameFPS.dll'))
    require(not (host.parent / 'Startup.sparkscene').exists(), 'expected the authored FPS arena')
    require(not any((p / 'CMakeCache.txt').exists() for p in host.parents), 'build tree is not an install')
    identities = {p.name: digest(p) for p in (host, plain(host.parent / 'SparkRuntime.dll'), module,
                                               Path(str(module) + '.sparkabi'))}
    build = check_build(args.build_dir.resolve(), source, args.source_sha, identities, args.shipping,
                        args.sdk_module_build)
    root = args.out.resolve()
    root.mkdir(exist_ok=False)
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith('SPARK_')}
    for key, folder in (('LOCALAPPDATA', 'local'), ('APPDATA', 'roaming'), ('TEMP', 'tmp'), ('TMP', 'tmp')):
        (root / folder).mkdir(exist_ok=True)
        env[key] = str(root / folder)
    env.update(SPARK_RHI_BACKEND='d3d11', SPARK_D3D11_TRACE_ADAPTER='1', SPARK_FPS_ARENA_TRACE='1')
    if not args.hardware:
        env['SPARK_D3D11_DRIVER'] = 'warp'
    timeline = root / 'visual.exec'
    # The packaged game resolves OBJ paths relative to bin. Leave saves in
    # the isolated profile and give the capture a unique name in that cwd.
    require(not (host.parent / 'Saves').exists(), 'inherited cwd Saves migration source')
    capture = host.parent / f'fps-probe-{uuid.uuid4().hex}.png'
    timeline.write_text(f'0 gfx_screenshot {capture.name}\n', encoding='ascii')
    duration = 60 if args.require_combat else 8
    command = [host, '-game', module, '-require-game', '-test-seconds', str(duration),
               '-test-frames', '100000', '-window-size', '640x360', '-threads', '2',
               '-no-subprocess', '-exec', timeline, '-exec-audit', root / 'exec_audit.log']
    deadline = time.monotonic() + duration + 45
    child = ArenaChild(command, host.parent, env, source, deadline)
    window, frames = None, []
    actions = [(16, True), (16, False), (32, True), (32, False)]
    dispatched = 0
    try:
        while (line := child.next()) is not None:
            if line.startswith('SPARK_INPUT_CHILD '):
                require(window is None, 'duplicate child identity')
                window = OwnedWindow(int(line.split()[1]), host)
            elif line.startswith('SPARK_FPS_ARENA '):
                frames.append(sample(line))
            if window and len(frames) > dispatched and dispatched < len(actions):
                if dispatched == 3:
                    time.sleep(0.45)
                window.send(*actions[dispatched])
                dispatched += 1
        require(child.process.wait(timeout=max(.1, deadline - time.monotonic())) == 0, 'engine exit')
    finally:
        try:
            if window:
                window.close_handle()
        finally:
            try:
                child.close()
            finally:
                (root / 'runtime.log').write_text(''.join(child.lines), encoding='utf-8')
                if capture.is_file():
                    shutil.move(plain(capture), root / 'fps-visible.png')
    require(not any('tinyobj error:' in line for line in child.lines), 'arena model load failed')
    device = adapter(child.lines, args.hardware)
    check_module_lifecycle(child.lines)
    observations = evaluate(frames, args.shipping)
    checker = Path(__file__).with_name('CheckFPSVisibleFrame.ps1')
    shell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
    subprocess.run([shell, '-NoProfile', '-NonInteractive', '-File', checker, '-ImagePath',
                    root / 'fps-visible.png', '-LogPath', root / 'exec_audit.log',
                    '-ExpectedSceneDirectory', host.parent / 'Assets/Scenes'], timeout=30, check=True)
    for name, expected in identities.items():
        require(digest(host.parent / name) == expected, 'installation changed during test: ' + name)
    report = {'scope': 'local installed FPS input', 'device': device, 'images': identities, 'build': build,
              'developerCommands': bool(frames[0]['dev']), 'samples': frames, **observations}
    (root / 'observations.json').write_text(json.dumps(report, indent=2, allow_nan=False), encoding='utf-8')
    print(device, observations)
    if args.require_combat:
        require(observations['revivedAfterDeath'], 'combat loop incomplete')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--install', required=True, type=Path)
    parser.add_argument('--build-dir', required=True, type=Path)
    parser.add_argument('--sdk-module-build', type=Path,
                        help='Compare the module and sidecar to a separate installed-SDK build of SparkGameFPS')
    parser.add_argument('--source-sha', required=True)
    parser.add_argument('--out', required=True, type=Path)
    selection = parser.add_mutually_exclusive_group()
    selection.add_argument('--hardware', action='store_const', const='NVIDIA GeForce RTX 5070 Ti',
                           help='Require the RTX 5070 Ti')
    selection.add_argument('--expect-adapter', dest='hardware', type=hardware_identity, metavar='VENDOR:DEVICE:NAME',
                           help='Require this exact hardware identity. Does not change OS GPU selection.')
    parser.add_argument('--shipping', action='store_true', help='Require developer commands disabled')
    parser.add_argument('--require-combat', action='store_true',
                        help='Allow one minute for interactive play after W, require kill, score, death and revival')
    run(parser.parse_args())
