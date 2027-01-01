"""Run once per component on the original Windows signing account, outside Actions."""
import argparse
import base64
import json
import os
from pathlib import Path
import struct
import subprocess

from verify import (APK, ESP, FILES, FIRST_BASE, INPUTS, PIN, REF, ROOT, SUMS, V, apk,
                    check_build, checksums, digest, newer, require)


def android(key, folder, output):
    import win32crypt
    home = Path(os.environ.get("GRADLE_USER_HOME", Path.home() / ".gradle"))
    cache = home / "caches/modules-2/files-2.1/com.android.tools.build/apksig/8.7.3"
    expected = "c070ed1394629d74641aa0906f60b2ffa1ee77e6366a1f93437f59717b1aeb89"
    jar = next((p for p in cache.glob("*/apksig-8.7.3.jar") if digest(p) == expected), None)
    require(jar, "Build the app locally once to cache the pinned Android signer")
    identity = json.loads(win32crypt.CryptUnprotectData(key.read_bytes(), None, None, None, 1)[1])
    password = identity["password"].encode("ascii")
    packet = struct.pack(">H", len(password)) + password + base64.b64decode(identity["key"], validate=True)
    subprocess.run(["java", "-cp", jar, Path(__file__).with_name("SignApk.java"),
                    folder / "unsigned.apk", output, PIN], input=packet, check=True)


def sign(component, folder, dest, key):
    require(key.suffix.lower() == ".dpapi" and key.is_file() and
            all(not key.resolve().is_relative_to(d.resolve()) for d in (ROOT, folder, dest)),
            "Use an existing external signing identity")
    output = dest / {"android": APK, "stm32": REF, "esp32": ESP}[component]
    require(not output.exists(), "Refuse to overwrite signed files")
    payload = check_build(component, folder)
    if component == "android":
        android(key, folder, output)
        require(apk(output, V["android"], True) == payload, "APK payload mismatch")
    elif component == "stm32":
        from ref_package import create, verify, load_signer
        data = create((folder / "A.bin").read_bytes(), (folder / "B.bin").read_bytes(),
                      V["stm32"], load_signer(key))
        verify(data)
        with output.open("xb") as f:
            f.write(data)
    else:
        import release as bridge
        bridge.sign(key, folder / "esp32.bin", output)
    print("Signed", output.name)


def main():
    require(not os.environ.get("GITHUB_ACTIONS"), "Signing is a local operation")
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--inputs", type=Path, required=True)
    cli.add_argument("--out", type=Path, required=True)
    for key in INPUTS:
        cli.add_argument("--" + key, type=Path)
    args = cli.parse_args()
    newer(FIRST_BASE)
    require(any(getattr(args, k) for k in INPUTS), "Expected at least one identity")
    args.out.mkdir(parents=True, exist_ok=True)
    for component in INPUTS:
        key = getattr(args, component)
        if key:
            sign(component, args.inputs, args.out, key)
    if all((args.out / name).is_file() for name in FILES):
        with (args.out / SUMS).open("xb") as f:
            f.write(checksums(args.out))


if __name__ == "__main__":
    main()
