"""Bounded diagnostic for the child process launched here; never controls other games."""
import argparse
import ctypes
from ctypes import wintypes
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str((ROOT.parent if (ROOT.parent / 'temp-recomp').is_dir() else ROOT.parent.parent) / 'temp-recomp/tools'))
import windows_memory


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--seconds', type=int, default=45)
    parser.add_argument('--pad-script', type=Path)
    parser.add_argument('--live-input', action='store_true')
    parser.add_argument('--capture-on-request', action='store_true',
                        help='Read owned control.json capture counter; at most eight captures')
    parser.add_argument('--capture-at', type=float, action='append')
    parser.add_argument('--trace-assets', action='store_true')
    parser.add_argument('--present-layout', type=Path,
                        help='Exact PDB-derived read-only renderer counter layout')
    parser.add_argument('--verbose', action='store_true')
    args = parser.parse_args()
    if args.live_input and not args.pad_script:
        parser.error('Live input requires an explicit owned pad replay')
    if args.capture_on_request and not args.live_input:
        parser.error('Requested captures require explicit owned live input')
    if not 5 <= args.seconds <= 600:
        parser.error('Use 5..600 seconds')
    captures = args.capture_at if args.capture_at is not None else ([] if args.capture_on_request else [5, 15, 30])
    if len(captures) > 8 or any(not 0 < t < args.seconds for t in captures):
        parser.error('Capture times must fall inside the interval (at most eight)')
    work = ROOT / 'build/retail/runtime-probe'
    if work.is_symlink() or work.is_junction():
        raise ValueError('Unexpected diagnostic output link')
    work.mkdir(parents=True, exist_ok=True)
    control = work / 'control.json'
    for name in ('additional-observations.json','tutorial-current.bmp'):
        prior = work / name
        if prior.exists():
            if prior.is_symlink() or prior.resolve().parent != work.resolve():
                raise ValueError('Unexpected additional observation path')
            prior.unlink()
    if args.capture_on_request:
        if control.is_symlink() or control.resolve().parent != work.resolve():
            raise ValueError('Unexpected capture control path')
        control.write_text('{"capture":0,"close":false}\n')
    for index in range(8):
        prior=work / f'window-{index}.bmp'
        if prior.exists():
            if prior.is_symlink() or prior.resolve().parent != work.resolve():
                raise ValueError('Unexpected capture slot link')
            prior.unlink()
    exe = ROOT / 'build/retail/Release/warriors_retail.exe'
    image = ROOT / 'ISO' / 'Warriors, The (USA).iso'
    legacy_image = ROOT / image.name
    if not image.is_file() and legacy_image.is_file():
        image = legacy_image
    original = (image.stat().st_size, image.stat().st_mtime_ns)
    binary_hash = digest(exe)
    helper_paths = [Path(__file__), (ROOT.parent if (ROOT.parent / 'temp-recomp').is_dir() else ROOT.parent.parent) / 'temp-recomp/tools/windows_memory.py']
    if args.present_layout:
        helper_paths.append((ROOT.parent if (ROOT.parent / 'temp-recomp').is_dir() else ROOT.parent.parent) / 'temp-recomp/tools/windows_present_counter.py')
    helper_pins = {str(path.resolve()): digest(path) for path in helper_paths}
    # Only this project/instance receives input and close messages.
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(('TEMP_RECOMP_', 'XBE_', 'URBZ_', 'TRACY_'))}
    env.update(TEMP_RECOMP_ASSETS=str(image),
               TEMP_RECOMP_SHADER_CACHE_DIR=str(ROOT / 'build/retail/shader-cache'))
    if args.pad_script:
        script = args.pad_script.resolve(strict=True)
        env['TEMP_RECOMP_PAD_SCRIPT'] = str(script)
        if args.live_input:
            env['TEMP_RECOMP_PAD_LIVE'] = '1'
    if args.trace_assets:
        env.update(TEMP_RECOMP_VERBOSE_LOG='1', TEMP_RECOMP_TRACE_ASSET_IO='1')
    if args.verbose:
        env['TEMP_RECOMP_VERBOSE_LOG']='1'
    ctypes.windll.kernel32.SetErrorMode(0x0001 | 0x0002 | 0x8000)
    user = ctypes.WinDLL('user32', use_last_error=True)
    user.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
    startup = subprocess.STARTUPINFO()
    startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    startup.wShowWindow = 4  # Show without activating another game's window.
    shots = []
    memory_samples = []
    present_samples = []
    counter = None
    counter_layout = None
    if args.present_layout:
        import windows_present_counter
        counter_layout = json.loads(args.present_layout.resolve(strict=True).read_text())
        if counter_layout['exe_sha256'] != binary_hash:
            raise ValueError('Present layout belongs to another executable')
    forced = False
    probe_error = None
    present_counter_error = None
    requested_close_at = None
    start = time.perf_counter()
    started_wall = time.time()
    with (work / 'console.log').open('w') as output:
        process = subprocess.Popen([str(exe), '--instance', '7'], cwd=exe.parent,
                                   env=env, stdout=output, stderr=subprocess.STDOUT,
                                   startupinfo=startup)
        (work / 'live.json').write_text(json.dumps(dict(pid=process.pid,
            started_wall=started_wall,exe_sha256=binary_hash,live_input=args.live_input))+'\n')
        print(f'Owned Warriors diagnostic PID {process.pid}',flush=True)
        try:
            pending = sorted(set(captures))
            last_request = 0
            while process.poll() is None and time.perf_counter() - start < args.seconds:
                elapsed = time.perf_counter() - start
                if counter_layout is not None:
                    try:
                        if counter is None:
                            counter = windows_present_counter.PresentCounter(process.pid,
                                counter_layout,int(process._handle),windows_memory.read_bytes)
                        present_samples.append(dict(at_seconds=elapsed,**counter.sample()))
                    except windows_present_counter.CounterNotReady:
                        pass
                    except Exception as error:
                        present_counter_error = f'{type(error).__name__}: {error}'
                        counter_layout = None
                requested = False
                if args.capture_on_request:
                    try:
                        control_values = json.loads(control.read_text())
                        if control_values.get('close') is True:
                            requested_close_at = elapsed
                            break
                        request_counter = control_values.get('capture')
                        if type(request_counter) is int and 0 <= request_counter <= 64 and request_counter != last_request:
                            last_request = request_counter
                            requested = True
                    except (OSError, ValueError):
                        pass
                if len(shots) < 8 and ((pending and elapsed >= pending[0]) or requested):
                    scheduled = pending.pop(0) if pending and elapsed >= pending[0] else None
                    try:
                        memory_samples.append(dict(at_seconds=elapsed,
                            counters=windows_memory.process_counters(int(process._handle))))
                    except (OSError, RuntimeError, ValueError) as error:
                        memory_samples.append(dict(at_seconds=elapsed,error=str(error)))
                    path = work / f'window-{len(shots)}.bmp'
                    try:
                        observation = windows_memory.capture_owned_window(process.pid, path)
                        shots.append(dict(at_seconds=elapsed, scheduled=scheduled,requested=requested,
                                          path=str(path), observation=observation))
                    except (OSError, RuntimeError, ValueError) as error:
                        shots.append(dict(at_seconds=elapsed, error=str(error)))
                time.sleep(0.2)
        except Exception as error:
            probe_error = f'{type(error).__name__}: {error}'
        finally:
            alive = process.poll() is None
            interval_completed = alive and time.perf_counter()-start >= args.seconds and probe_error is None
            if alive:
                for window in windows_memory.owned_windows(process.pid):
                    user.PostMessageW(window, 0x10, 0, 0)
                try:
                    process.wait(timeout=12)
                except subprocess.TimeoutExpired:
                    forced = True
                    process.terminate()
                    process.wait(timeout=10)
    runtime = exe.parent / 'logs/warriors-retail-7.log'
    log = runtime.read_text(errors='replace') if runtime.exists() else ''
    if runtime.exists():
        shutil.copyfile(runtime, work / 'runtime.log')
    replay_hash = None
    if args.pad_script:
        replay_bytes = args.pad_script.resolve(strict=True).read_bytes()
        (work / 'pad.txt').write_bytes(replay_bytes)
        replay_hash = hashlib.sha256(replay_bytes).hexdigest()
    report = dict(pid=process.pid, exe_sha256=binary_hash, exit_code=process.returncode,
                  helper_source_sha256=helper_pins,
                  helpers_unchanged=all(digest(Path(path)) == pin for path,pin in helper_pins.items()),
                  elapsed_seconds=time.perf_counter() - start,
                  survived_requested_interval=interval_completed, requested_seconds=args.seconds,
                  requested_close_at_seconds=requested_close_at,
                  probe_error=probe_error,
                  forced_close=forced, captures=shots,
                  memory_samples=memory_samples,
                  present_samples=present_samples,
                  present_counter_error=present_counter_error,
                  input_mode='script' if args.pad_script else 'ordinary keyboard/controller',
                  input_script_sha256=replay_hash,
                  original_image_unchanged=original == (image.stat().st_size, image.stat().st_mtime_ns),
                  original_image_check='Size and last-write timestamp; runtime opens the supplied ISO read-only. Not a full-disc byte hash comparison.',
                  binary_unchanged=binary_hash == digest(exe),
                  errors=[line for line in log.splitlines()
                          if any(s in line.lower() for s in ('error:', 'guest trap', 'exception '))][-30:],
                  faults=[line for line in log.splitlines()
                          if any(s in line.lower() for s in ('exception ', 'guest trap', 'error:   read ', 'error:   write '))][:12],
                  scope='Bounded runtime observation; screenshots require visual review. Counter observations need an explicitly identified scene/window before making a renderer-throughput claim.')
    (work / 'result.json').write_text(json.dumps(report, indent=2) + '\n')
    display={k:v for k,v in report.items() if k not in ('errors','present_samples')}
    display['present_sample_count']=len(present_samples)
    display['error_lines_retained']=len(report['errors'])
    print(json.dumps(display, indent=2), flush=True)
    if not report['original_image_unchanged'] or not report['binary_unchanged']:
        raise RuntimeError('Original image/binary preservation failed')
    return 0 if report['exit_code'] == 0 and not forced and not probe_error else 1


if __name__ == '__main__':
    raise SystemExit(main())
