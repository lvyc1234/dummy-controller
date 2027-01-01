#!/usr/bin/env bash
set -euo pipefail
mkdir -p smoke
export PATH="$ANDROID_HOME/emulator:$ANDROID_HOME/platform-tools:$ANDROID_HOME/cmdline-tools/latest/bin:$PATH"
image="system-images;android-28;google_apis;x86_64"
sudo chown "$USER" /dev/kvm
if ! dpkg-query -W libpulse0 >/dev/null 2>&1; then
  sudo apt-get update -qq
  sudo apt-get install -y libpulse0
fi
timeout 210 sdkmanager --install "emulator" "$image" >smoke/setup.log 2>&1
export ANDROID_USER_HOME="$HOME/.android"
export ANDROID_EMULATOR_HOME="$ANDROID_USER_HOME"
export ANDROID_AVD_HOME="$ANDROID_USER_HOME/avd"
mkdir -p "$ANDROID_AVD_HOME"
avd="$ANDROID_AVD_HOME/dummy9.avd"
echo no | timeout 45 avdmanager create avd --force -p "$avd" -n dummy9 -k "$image" --device pixel_2
test -s "$avd/config.ini"
printf 'avd.ini.encoding=UTF-8\npath=%s\ntarget=android-28\n' "$avd" > "$ANDROID_AVD_HOME/dummy9.ini"
emulator -list-avds
export ANDROID_SERIAL=emulator-5554
adb(){ timeout 45s "$ANDROID_HOME/platform-tools/adb" "$@"; }
adb start-server
emulator -version
emulator -accel-check
trap 'timeout 8 adb logcat -b crash -d > smoke/crash.txt || true; timeout 5 adb emu kill || true' EXIT
booted=0
for gpu in swiftshader swiftshader_indirect; do
  emulator -avd dummy9 -port 5554 -no-window -no-boot-anim -no-snapshot -no-audio -gpu "$gpu" -cores 2 -memory 3072 >"smoke/$gpu.log" 2>&1 &
  pid=$!
  for n in {1..60}; do
    if ! kill -0 "$pid" 2>/dev/null; then break; fi
    if timeout 2 adb shell getprop sys.boot_completed 2>/dev/null | grep -q 1; then
      booted=1
      break
    fi
    sleep 2
  done
  if (( booted )); then break; fi
  tail -50 "smoke/$gpu.log"
  kill "$pid" || true
  sleep 2
done
test "$booted" = 1
sleep 4
adb shell input keyevent 82
test -s previous.apk
before=$(jq -er '.android' baseline.json)
after=$(jq -er '.android' release.json)
test "$after" -gt "$before"
adb install previous.apk
app=io.github.lvyc1234.dummy
adb shell dumpsys package "$app" | grep versionCode > smoke/version-before.txt
grep -F "versionCode=$before " smoke/version-before.txt
adb shell am start -W -n "$app/.MainActivity"
sleep 6
shot(){
  local attempt remote
  # uiautomator can return status 0 and leave the last file untouched when
  # switching surfaces. A fresh filename prevents taps against stale bounds.
  for attempt in 1 2 3 4; do
    remote="/sdcard/ui-$1-$RANDOM-$attempt.xml"
    adb exec-out screencap -p > "smoke/$1.png"
    adb shell pidof "$app"
    if adb shell uiautomator dump "$remote" &&
       adb pull "$remote" "smoke/$1.xml" &&
       grep -q "$app" "smoke/$1.xml" &&
       grep -Fq "${2:-$app}" "smoke/$1.xml"; then
      return 0
    fi
    echo "Waiting for a fresh $1 view hierarchy ($attempt)" >&2
    sleep 2
  done
  return 1
}
tap(){
  python3 - "$1" "$2" <<'PY'
import xml.etree.ElementTree as ET,subprocess,re,sys
tree=ET.parse("smoke/"+sys.argv[1]+".xml")
node=next((i for i in tree.iter() if i.get("text")==sys.argv[2]),None)
assert node is not None, (sys.argv[1],sys.argv[2],[n.get("text") for n in tree.iter() if n.get("text")])
a,b,c,d=map(int,re.findall(r'\d+',node.get("bounds")))
subprocess.run(['adb','shell','input','tap',str((a+c)//2),str((b+d)//2)],check=True)
PY
  sleep 2
}
shot before "连接机械臂"
tap before 示教
shot oldteach "记点"
tap oldteach 记点
shot point "1 个点位"
adb install -r "dist/DummyControl-$after.apk"
adb shell dumpsys package "$app" | grep versionCode > smoke/version-after.txt
grep -F "versionCode=$after " smoke/version-after.txt
adb shell am start -W -n "$app/.MainActivity"
sleep 4
shot upgraded "连接机械臂"
grep -q '连接机械臂' smoke/upgraded.xml
tap upgraded 示教
shot restored "到这个点"
grep -q '1 个点位' smoke/restored.xml
grep -q '逐点等待到位反馈' smoke/restored.xml
grep -q '零停留点连续执行' smoke/restored.xml
grep -q '到这个点' smoke/restored.xml
tap restored 到这个点
shot direct "逐点等待到位反馈"
tap direct 逐点等待到位反馈
shot waitmode "每一点确认到位后再发下一点"
grep -q '每一点确认到位后再发下一点' smoke/waitmode.xml
tap waitmode 逐点等待到位反馈
tap restored 终端
shot terminal "写入六轴零位"
grep -q '写入六轴零位' smoke/terminal.xml
grep -q 'apply_home_offset' smoke/terminal.xml
tap terminal 写入六轴零位
shot offline "写入六轴零位"
if grep -q '确认写入零位' smoke/offline.xml; then exit 1; fi
if grep -q '柔顺' smoke/offline.xml; then exit 1; fi
tap offline 设备
shot returned "连接机械臂"
tap returned 控制
shot portrait "FPS"
grep -q 'FPS' smoke/portrait.xml
tap portrait 关节
shot joints "关节控制"
grep -Eq 'J6[[:space:]]+0\.00°' smoke/joints.xml
tap joints 关闭
# Project the offline Home joints using Camera.scale and the measured
# AndroidView rectangle. The controls beneath the preview can change its height.
home_joints(){
  python3 - "$1" <<'PY'
import math, re, sys, xml.etree.ElementTree as ET
nodes=list(ET.parse('smoke/'+sys.argv[1]+'.xml').iter())
views=[n for n in nodes if n.get('class')=='androidx.compose.ui.viewinterop.ViewFactoryHolder']
assert len(views)==1 and any('本地预览' in n.get('text','') for n in nodes)
left,top,right,bottom=map(int,re.findall(r'\d+',views[0].get('bounds')))
w,h=right-left,bottom-top
assert w>0 and h>0
scale=min(w/486,h/(445 if w>1.3*h else 504))
yaw,pitch=map(math.radians,(-66,20))
def project(x,z):
    u=left+w/2-scale*math.sin(yaw)*(x-65)
    v=top+h/2-scale*(math.cos(pitch)*(z-172)-math.sin(pitch)*math.cos(yaw)*(x-65))
    assert left<u<right and top<v<bottom
    return round(u),round(v)
print(*project(150,307),*project(35,109))
PY
}
coords=$(home_joints portrait)
read -r wrist_x wrist_y _ _ <<<"$coords"
# Drag left/up from J5. J5 itself must stay at zero as upstream axes move.
adb shell input swipe "$wrist_x" "$wrist_y" "$((wrist_x-89))" "$((wrist_y-77))" 1300
shot linked
sleep 1
shot still
adb shell input tap 160 620
shot deselected
tap deselected 清除轨迹
shot cleared
tap cleared 横屏
shot landscape "竖屏"
grep -q '竖屏' smoke/landscape.xml
tap landscape 面板
shot expanded "收起"
for title in 实时反馈 使能 失能 关节联动 末端旋转 同步 Home; do
  grep -q "$title" smoke/expanded.xml
done
tap expanded 收起
tap landscape 竖屏
adb shell am force-stop "$app"
adb shell am start -W -n "$app/.MainActivity"
sleep 3
shot device "连接机械臂"
tap device 控制
# Select J2 and use its ring. Pixel 2, 420 dpi. Start at the top of the ring.
shot shoulder "关节目标"
coords=$(home_joints shoulder)
read -r _ _ j2_x j2_y <<<"$coords"
adb shell input tap "$j2_x" "$j2_y"
sleep 1
adb shell input swipe "$j2_x" "$((j2_y-101))" "$((j2_x+127))" "$((j2_y-41))" 1050
shot drag
sleep 1
shot released
python3 - <<'PY'
import xml.etree.ElementTree as ET,re
def values(name):
    return [n.get('text','') for n in ET.parse('smoke/'+name+'.xml').iter()]
def tip(name):
    return next(v for v in values(name) if v.startswith("X ") and "Z " in v)
assert 'J5   0.00°' in values('linked'), values('linked')
assert tip('linked')!=tip('portrait') and tip('linked')==tip('still')
assert not any(s.startswith('J5 ') for s in values('deselected'))
assert tip('cleared')==tip('linked')
print("Wrist linked",tip("portrait"),tip("linked"))
def read(name):
    for node in ET.parse('smoke/'+name+'.xml').iter():
        v=re.fullmatch(r'J2\s+([-0-9.]+)°',node.get('text',''))
        if v:
            return float(v[1])
    raise RuntimeError('J2 angle was not reported')
angle=read('drag')
assert 0 < abs(angle) < 15, angle
assert angle==read('released'), 'target continued after release'
print('Measured preview after 1050 ms swipe and after release:',angle)
PY


# Offline preset: observe a moving model, settled Rest and subsequent Home.
tap released 关节目标
shot fixed "命令模式"
grep -q '命令模式' smoke/fixed.xml
tap fixed 休息
adb exec-out screencap -p > smoke/mid-rest.png
# Software rendering on a loaded runner may take longer than the ideal ETA.
settled(){
  for i in {1..6}; do
    sleep 3
    shot "$1"
    if grep -Eq '预计剩余|等待到位' "smoke/$1.xml"; then continue; fi
    # The timer, J2 and XYZ are separate Compose nodes. A hierarchy dump
    # can straddle the final frame, so require all three from the same dump.
    if python3 - "$1" <<'PY'
import sys, xml.etree.ElementTree as ET
def texts(name):
    return [n.get('text','') for n in ET.parse('smoke/'+name+'.xml').iter()]
name=sys.argv[1]
view=texts(name)
home=next(s for s in texts('portrait') if s.startswith('X ') and 'Z ' in s)
expected, angle={'resting': ('X 89.4\nY 0.0\nZ 146.7','-73.00'), 'home': (home,'0.00')}[name]
if expected not in view or 'J2   '+angle+'°' not in view:
    print('Waiting for',name,[s for s in view if s.startswith(('X ','J2 '))])
    sys.exit(1)
PY
    then return 0; fi
  done
  return 1
}
sleep 4
settled resting
tap resting Home
sleep 6
settled home
python3 - <<'PY'
import xml.etree.ElementTree as ET
def tip(name):
    return next(v for v in (n.get('text','') for n in ET.parse('smoke/'+name+'.xml').iter()) if v.startswith('X ') and 'Z ' in v)
print('Rest / Home',tip('resting'),tip('home'))
assert tip('resting')!=tip('released')
assert tip('home')==tip('portrait')
PY
