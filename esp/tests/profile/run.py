"""Compile the production profile parser in a temporary directory, then run its tests."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

here = Path(__file__).resolve().parent
main = here.parent.parent / "main"
env = os.environ.copy()
with tempfile.TemporaryDirectory() as build:
    sources = [str(main / "net_profile.c"), str(here / "test_profile.c")]
    if os.name == "nt":
        if not shutil.which("cl"):
            finder = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
            vs = subprocess.check_output([finder, "-latest", "-products", "*", "-requires",
                "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath",
                "-utf8"]).decode("utf-8").strip()
            setup = Path(vs) / "VC/Auxiliary/Build/vcvars64.bat"
            if not setup.is_file():
                raise SystemExit("Install the Visual Studio C++ build tools or use a Developer Prompt.")
            # Only read the compiler environment; do not change the user's PATH.
            result = subprocess.check_output(f'call "{setup}" >nul && set', shell=True,
                                             cwd=build, encoding="mbcs", errors="replace")
            env = dict(s.split("=", 1) for s in result.splitlines() if "=" in s and not s.startswith("="))
        exe = Path(build) / "profile.exe"
        compiler = shutil.which("cl", path=next(v for k,v in env.items() if k.upper()=="PATH"))
        cmd = [compiler, "/nologo", "/std:c11", "/W4", "/WX", "/utf-8", "/I"+str(here),
               "/I"+str(main), *sources, "ws2_32.lib", "/Fe:"+str(exe)]
    else:
        exe = Path(build) / "profile"
        cmd = [env.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
               "-I"+str(here), "-I"+str(main), *sources, "-o", str(exe)]
    subprocess.run(cmd, cwd=build, env=env, check=True)
    subprocess.run([exe], cwd=build, check=True)

    # Exercise the real login and WSS gate with deterministic transport stubs.
    source=(main/'main.c').read_text(encoding='utf8')
    def cut(start,end):
        a=source.index(start)
        return source[a:source.index(end,a)]
    handlers=cut('static bool active(void)','static bool local_origin(')+cut('static esp_err_t post(','static esp_err_t ws_text(')
    (Path(build)/'handlers.inc').write_text(handlers,encoding='utf8')
    test=here/'test_session.c'
    if os.name=='nt':
        cmd=[compiler,'/nologo','/std:c11','/utf-8','/D_CRT_SECURE_NO_WARNINGS','/I'+build,'/I'+str(main),str(test),'/Fe:'+str(exe)]
    else:
        cmd=[env.get('CC','cc'),'-std=gnu11','-I'+build,'-I'+str(main),str(test),'-o',str(exe)]
    subprocess.run(cmd,cwd=build,env=env,check=True)
    subprocess.run([exe],cwd=build,check=True)
