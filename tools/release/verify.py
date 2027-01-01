"""Checks shared by the build, the owner's offline signer and release verification."""
from pathlib import Path
import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import zipfile

ROOT = Path(__file__).resolve().parents[2]
V = json.loads((ROOT / "release.json").read_text("utf-8"))
FIRST_BASE = {"android": 10039, "stm32": "1.0.38", "esp32": "4.2.24"}
BASE_APK_SHA = "ea10405e25629b05dbea4a3550b0872f4486b0d32164bd2db5d3631a86d7aadd"
PIN = (ROOT / "app/signing.sha256").read_text("ascii").strip()
PACKAGE = "io.github.lvyc1234.dummy"
INPUTS = {"android": ["unsigned.apk"], "stm32": ["A.bin", "B.bin", "boot.bin"],
          "esp32": ["esp32.bin"]}
CODE = V["android"]
TAG = f"v1.0.{CODE}"
APK = f"DummyControl-{CODE}.apk"
REF = f"REF-Dual-{V['stm32']}.bin"
ESP = f"ESP32-OTA-{V['esp32']}.bin"
SUMS = "SHA256SUMS.txt"
FILES = [APK, REF, ESP]
sys.path[:0] = [str(ROOT / "stm/tools"), str(ROOT / "esp")]


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def validate_versions(values):
    require(set(values) == set(FIRST_BASE), "Expected android, stm32 and esp32")
    require(type(values["android"]) is int and 0 < values["android"] <= 2100000000, "versionCode")
    for part in ("stm32", "esp32"):
        require(re.fullmatch(r"(?:0|[1-9]\d{0,2})(?:\.(?:0|[1-9]\d{0,2})){2}",
                             values[part], re.ASCII), part + " version")


def newer(old):
    validate_versions(V)
    validate_versions(old)
    require(CODE > old["android"], "APK versionCode must increase")
    for board in ("stm32", "esp32"):
        require(tuple(map(int, V[board].split("."))) > tuple(map(int, old[board].split("."))),
                board + " version must increase")


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def checksums(folder):
    return "".join(f"{digest(folder / name)}  {name}\n" for name in FILES).encode("ascii")


def apk(path, code, signed):
    tools = Path(os.environ["ANDROID_HOME"]) / "build-tools/35.0.0"
    aapt = tools / ("aapt.exe" if os.name == "nt" else "aapt")
    text = subprocess.check_output([aapt, "dump", "badging", path]).decode("utf8")
    require(text.startswith(f"package: name='{PACKAGE}' versionCode='{code}' versionName='1.0.{code}' "),
            "Unexpected package name or version")
    require("sdkVersion:'28'" in text and "application-debuggable" not in text, "Release API level")
    if signed:
        result = subprocess.check_output(["java", "-jar", tools / "lib/apksigner.jar", "verify",
                                          "--verbose", "--print-certs", path]).decode("utf8")
        require(re.findall(r"Signer #\d+ certificate SHA-256 digest: ([0-9a-f]+)", result) == [PIN],
                "Unexpected signing certificate")
        require("Number of signers: 1" in result and
                "Verified using v3 scheme (APK Signature Scheme v3): true" in result, "APK signature")
    with zipfile.ZipFile(path) as z:
        require(len(z.namelist()) == len(set(z.namelist())) and z.testzip() is None, "APK entries")
        require(not any(n.lower().endswith((".p12", ".jks", ".dpapi", ".crt", ".key"))
                        for n in z.namelist()), "Unexpected private or device-specific asset")
        entries = {n: hashlib.sha256(z.read(n)).digest() for n in z.namelist()}
    print(path.name, PACKAGE, code, PIN if signed else "unsigned")
    return entries


def check_build(component, folder):
    for name in INPUTS[component]:
        p = folder / name
        require(p.is_file() and not p.is_symlink() and 0 < p.stat().st_size <= 48 * 1024**2, name)
        print(name, digest(p))
    if component == "android":
        return apk(folder / "unsigned.apk", CODE, False)
    if component == "stm32":
        import ref_package as ref
        from ref_keys import public, raw_public
        boot = (folder / "boot.bin").read_bytes()
        require(len(boot) <= ref.BOOT_MAX and raw_public(public()) in boot, "Loader trust root")
        ref._check_vectors(boot, ref.FLASH_BASE)
        for slot in "AB":
            ref._manifest((folder / f"{slot}.bin").read_bytes(), slot, V["stm32"])
    if component == "esp32":
        import release as bridge
        from ref_keys import public, raw_public
        img = (folder / "esp32.bin").read_bytes()
        require(bridge.desc(img)[24:56].rstrip(b"\0").decode() == V["esp32"], "Bridge version")
        require(bridge.pub() in img and raw_public(public()) in img, "Bridge trust roots")
        html = (ROOT / "esp/main/index.html").read_bytes().replace(b"\r\n", b"\n")
        require(img.count(html) == 1, "Different built-in web UI")


def signed_files(folder, inputs, baseline, previous):
    import ref_package as ref
    import release as bridge
    newer(baseline)
    require(check_build("android", inputs) == apk(folder / APK, CODE, True),
            "Signed APK differs from the Actions build")
    if baseline == FIRST_BASE:
        require(digest(previous) == BASE_APK_SHA, "First update must start with the original 10039 APK")
    apk(previous, baseline["android"], True)
    check_build("stm32", inputs)
    for slot, image in ref.verify(ref.read_small(folder / REF)).items():
        require(image.version == V["stm32"] and image.body == (inputs / f"{slot}.bin").read_bytes(),
                f"Signed {slot} differs from the Actions build")
    check_build("esp32", inputs)
    data = (folder / ESP).read_bytes()
    require(bridge.check(data) == V["esp32"] and data[160:] == (inputs / "esp32.bin").read_bytes(),
            "Signed bridge differs from the Actions build")
    require((folder / SUMS).read_bytes() == checksums(folder), "SHA-256 list mismatch")
    print("Verified", TAG, V, "upgrade from", baseline)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("component", choices=[*INPUTS, "signed"])
    cli.add_argument("folder", type=Path)
    args = cli.parse_args()
    newer(FIRST_BASE)
    if args.component == "signed":
        signed_files(args.folder, Path("inputs"), json.loads(Path("baseline.json").read_text()),
                     Path("previous.apk"))
    else:
        check_build(args.component, args.folder)
