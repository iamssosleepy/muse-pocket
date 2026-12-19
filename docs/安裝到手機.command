#!/bin/zsh
set -eu
cd "${0:A:h}"
export PATH="/opt/homebrew/bin:$HOME/Library/Android/sdk/platform-tools:$PATH"
exec /usr/bin/python3 - <<'PY'
import subprocess,shutil,hashlib,re
from pathlib import Path
adb=shutil.which('adb')
if not adb:raise SystemExit('找不到 Android SDK platform-tools，亦可把 APK 傳到手機安裝。')
def run(*args):return subprocess.check_output([adb,*args],text=True).strip()
eligible=[]
for row in run('devices','-l').splitlines()[1:]:
 if not re.search(r'\sdevice\s+usb:',row) or re.search('Moaan|inkpalm|pantone|emulator|sdk_gphone',row,re.I):continue
 m=re.search(r'transport_id:(\d+)',row)
 if not m:continue
 t=m[1]
 def prop(k):return run('-t',t,'shell','getprop',k)
 if prop('ro.kernel.qemu')=='1' or int(prop('ro.build.version.sdk') or '0')<31:continue
 eligible.append((t,prop('ro.product.manufacturer'),prop('ro.product.model')))
if len(eligible)!=1:raise SystemExit('請用 USB 連接一台已授權的 Android 12 以上手機。程式會排除閱讀器與模擬器。')
t,m,n=eligible[0]
path=Path("Muse-Pocket.apk")
if hashlib.sha256(path.read_bytes()).hexdigest()!=Path('SHA256SUMS').read_text().split()[0]:raise SystemExit("APK 校驗不符")
print('目標手機',m,n,flush=True)
with open('/dev/tty') as term:
 print('輸入 YES 安裝 Muse Pocket，其他輸入會取消',flush=True)
 if term.readline().strip()!='YES':raise SystemExit('已取消')
print(run('-t',t,'install','--user','0','-r','--no-incremental',str(path)))
print(run('-t',t,'shell','am','start','--user','0','-n','tw.eric.musepocket/.Main'))
PY
