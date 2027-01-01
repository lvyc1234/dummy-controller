"""Offline checks, with optional build/verification of the actual release inputs."""
from pathlib import Path
import argparse, os, shutil, sys, subprocess, tempfile, re
root=Path(__file__).resolve().parent
sys.path.insert(0,str(root/"tools"))
from ref_package import verify, read_small
def run(*args):
    print("+",*args,flush=True)
    subprocess.run(args,cwd=root,check=True)
def py(*args):run(sys.executable,"-B",*args)
def build(ver):
    if not re.fullmatch(r"[0-9]{1,3}\.[0-9]{1,3}\.[0-9]{1,3}",ver):raise ValueError("version")
    for slot in "AB":
        d=root/"build"/ver/slot
        run("cmake","-S","firmware","-B",d,"-G","Ninja","-DCMAKE_BUILD_TYPE=MinSizeRel","-DREF_SLOT="+slot,"-DREF_VERSION="+ver)
        run("cmake","--build",d,"-j","6")
def main():
    if not __debug__:raise ValueError("Do not disable Python assertions")
    p=argparse.ArgumentParser()
    p.add_argument("--release",type=Path,help="Directory containing the signed 1.0.38 REF and 4.2.24 ESP packages")
    p.add_argument("--rebuild",action="store_true",help="Rebuild the loader and A/B targets for 1.0.38")
    p.add_argument("--build-only",metavar="VERSION",help="Build loader and A/B only. Does not sign files.")
    a=p.parse_args()
    if a.rebuild or a.build_only:
        py("boot/build.py")
        if a.build_only:return build(a.build_only)
        for v in ("1.0.38",):build(v)
    if os.environ.get("HOST_CC"):os.environ["PATH"]=str(Path(os.environ["HOST_CC"]).parent)+os.pathsep+os.environ["PATH"]
    cxx=os.environ.get("HOST_CXX","g++")
    opt=["-std=c++17","-O2","-fno-fast-math"]
    with tempfile.TemporaryDirectory() as tmp:
        ctl=Path(tmp)/"control.exe"
        if (root/"firmware/Robot/instances/gear_wire.h").read_bytes().replace(b"\r\n",b"\n") != (root.parent/"esp/main/gear_wire.h").read_bytes().replace(b"\r\n",b"\n"):
            raise ValueError("gear protocol headers differ")
        store=Path(tmp)/"store.exe"
        run(cxx,*opt,"-fno-exceptions","-fno-rtti","-Wall","-Wextra","-Werror","tests/gear/store_test.cpp","-o",store)
        run(store)
        def control(source,output,*flags):
            run(cxx,*opt,*flags,"-Itests/speed","-Ifirmware/Robot","-Ifirmware/Bsp/communication",
            source,"firmware/Robot/instances/dummy_robot.cpp",
            "firmware/Robot/actuators/ctrl_step/ctrl_step.cpp","firmware/Bsp/communication/ascii_processor.cpp",
            "firmware/UserApp/protocols/ascii_protocol.cpp","firmware/UserApp/protocols/can_protocol.cpp","-o",output)
        cfg=Path(tmp)/"gear-config.exe"
        control("tests/gear/config_test.cpp",cfg,"-DREF_GEAR_TEST=1",'-DREF_VERSION="1.0.38"')
        run(cfg)
        conversion=Path(tmp)/"gear-motion.exe"
        control("tests/gear_motion/gear_motion.cpp",conversion)
        run(conversion)
        fold=Path(tmp)/"fold.exe"
        control("tests/speed/fold_sim.cpp",fold,'-DREF_VERSION="1.0.38"')
        for encoder in (8193,8194): run(fold,str(encoder))
        control("tests/speed/control_test.cpp",ctl)
        run(ctl)
        run(ctl,"telemetry")
        run(ctl,"wrist")
        run(ctl,"dce")
        for why in ("DISABLE","STOP","FULL","MODE","GAP"):run(ctl,"jog",why)
        for case in ("normal","zero","positive","min","lost","timeout","dropped","dlc","dup","conflict","native","enabled","wrap"):
            run(ctl,"offset",case)
        run(ctl,"studio")
        for case in ("interrupt","overload","complete"):run(ctl,case)
    py("tests/boot/test_boot.py")
    py("tests/boot/test_usb.py")
    if a.release:
        folder=a.release.resolve()
        for v in ("1.0.38",):
            f=folder/("REF-Dual-"+v+".bin")
            for slot,img in verify(read_small(f)).items():
                assert img.version==v
                if a.rebuild:
                    b=root/"build"/v/slot/"Core-STM32F4-fw.bin"
                    assert img.body==b.read_bytes(),str(b)+" differs from the signed application"
                    print("Byte-identical",v,slot,img.digest)
        py("../esp/release.py","verify",folder/"ESP32-OTA-4.2.24.bin")
        os.environ["DUMMY_REF_PACKAGE"]=str(folder/"REF-Dual-1.0.38.bin")
    if shutil.which("node"):
        run("node","--test",*sorted((root.parent/"esp/tests").glob("*.test.cjs")))
    else:print("Node missing, skipped browser tests")
    print("Offline checks completed. No device opened.")
if __name__=="__main__":main()
