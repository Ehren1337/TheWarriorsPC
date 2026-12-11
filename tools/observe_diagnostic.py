"""One bounded, read-only screenshot of the exact currently owned diagnostic."""
from pathlib import Path
import ctypes,hashlib,json,sys,time,zipfile
ROOT=Path(__file__).resolve().parents[1];work=ROOT/'build/retail/runtime-probe'
live=json.loads((work/'live.json').read_text());exe=ROOT/'build/retail/Release/warriors_retail.exe'
assert live['live_input'] and hashlib.sha256(exe.read_bytes()).hexdigest()==live['exe_sha256']
sys.path.insert(0,str((ROOT.parent if (ROOT.parent/'temp-recomp').is_dir() else ROOT.parent.parent)/'temp-recomp/tools'));import windows_memory as windows
kernel=ctypes.WinDLL('kernel32',use_last_error=True)
kernel.OpenProcess.argtypes=[ctypes.c_uint32,ctypes.c_int,ctypes.c_uint32];kernel.OpenProcess.restype=ctypes.c_void_p
kernel.QueryFullProcessImageNameW.argtypes=[ctypes.c_void_p,ctypes.c_uint32,ctypes.c_wchar_p,ctypes.POINTER(ctypes.c_uint32)]
kernel.GetProcessTimes.argtypes=[ctypes.c_void_p,ctypes.c_void_p,ctypes.c_void_p,ctypes.c_void_p,ctypes.c_void_p]
kernel.CloseHandle.argtypes=[ctypes.c_void_p]
handle=kernel.OpenProcess(0x1000,False,live['pid'])
if not handle:raise OSError(ctypes.get_last_error(),'Owned diagnostic query unavailable')
try:
 name=ctypes.create_unicode_buffer(32768);size=ctypes.c_uint32(len(name))
 if not kernel.QueryFullProcessImageNameW(handle,0,name,ctypes.byref(size)):raise OSError(ctypes.get_last_error())
 assert Path(name.value).resolve()==exe.resolve()
 times=[ctypes.c_uint64() for _ in range(4)]
 assert kernel.GetProcessTimes(handle,*[ctypes.byref(value) for value in times])
 created=times[0].value/1e7-11644473600
 assert abs(created-live['started_wall'])<2,'PID creation time does not match owned launch'
 manifest=work/'additional-observations.json';prior=json.loads(manifest.read_text()) if manifest.exists() else []
 assert not prior or all(row['pid']==live['pid'] and row['started_wall']==live['started_wall'] for row in prior)
 assert len(prior)<8,'Additional observation limit reached'
 path=work/'tutorial-current.bmp';observation=windows.capture_owned_window(live['pid'],path)
 report=dict(pid=live['pid'],started_wall=live['started_wall'],at_seconds=time.time()-live['started_wall'],exe_sha256=live['exe_sha256'],observation=observation,
  scope='One additional read-only screenshot of the exact owned PID/image/creation-time match. No activation, input, suspension, termination or memory write.')
 prefix=f'additional-tutorial/{live["pid"]}/{len(prior)}/'
 with zipfile.ZipFile(ROOT/'research/checkpoints.zip','a',compression=zipfile.ZIP_DEFLATED) as archive:
  assert prefix+'frame.bmp' not in archive.namelist()
  archive.writestr(prefix+'frame.bmp',path.read_bytes());archive.writestr(prefix+'observation.json',json.dumps(report))
 with zipfile.ZipFile(ROOT/'research/checkpoints.zip') as archive:
  assert hashlib.sha256(archive.read(prefix+'frame.bmp')).hexdigest()==observation['sha256']
 prior.append(report);manifest.write_text(json.dumps(prior,indent=2)+'\n');print(json.dumps(report))
finally:kernel.CloseHandle(handle)
