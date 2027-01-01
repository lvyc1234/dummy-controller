"""Fetch one approved run, then stage its locally signed files with GitHub CLI."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from gate import api, download, get_previous
from verify import (FILES, SUMS, ROOT, INPUTS, CODE, TAG, V, check_build,
                    require, signed_files, newer)

REPO = "lvyc1234/dummy-controller"


def gh(*args):
    subprocess.run(["gh", *args, "--repo", REPO], check=True)


def source(run_id):
    os.environ["GITHUB_REPOSITORY"] = REPO
    sha = subprocess.check_output(["git", "-C", ROOT, "rev-parse", "HEAD"], text=True).strip()
    require(not subprocess.check_output(["git", "-C", ROOT, "status", "--porcelain"]),
            "Check out the reviewed release commit in a clean working tree")
    run = api(f"actions/runs/{run_id}")
    require(api("branches/main")["commit"]["sha"] == sha == run["head_sha"] and
            run["path"] == ".github/workflows/build.yml" and run["head_branch"] == "main" and
            run["head_repository"]["full_name"] == REPO and run["conclusion"] == "success" and
            run["event"] in ("push", "workflow_dispatch"), "Not a successful main build of this commit")
    return sha


def fetch(run_id, folder):
    folder.mkdir(parents=True, exist_ok=False)
    for component in INPUTS:
        gh("run", "download", str(run_id), "--name", "unsigned-" + component, "--dir", folder)
        check_build(component, folder)
    require({p.name for p in folder.iterdir()} == {f for names in INPUTS.values() for f in names},
            "Unexpected build inputs")


def stage(args, sha):
    prev, old = get_previous()
    newer(prev)
    require(not any(r["tag_name"] == TAG for r in api("releases?per_page=100")), "Release exists")
    require(not any(r["ref"] == "refs/tags/" + TAG for r in api(f"git/matching-refs/tags/{TAG}")),
            "Tag already exists")
    with tempfile.TemporaryDirectory() as t:
        previous = Path(t) / "previous.apk"
        files = [args.signed / name for name in FILES + [SUMS]]
        if old:
            download(old, previous)
        else:
            require(args.baseline, "Pass the original 10039 release using --baseline")
            shutil.copyfile(args.baseline, previous)
            files.append(previous)
        signed_files(args.signed, args.inputs, prev, previous)
        notes = Path(t) / "notes.md"
        notes.write_text(
            "支持 Android App 控制和固件无线升级。\n\n"
            f"| 文件 | 用途 |\n| --- | --- |\n"
            f"| {FILES[0]} | Android 9 及以上，沿用原签名，可直接覆盖安装 |\n"
            f"| {FILES[1]} | STM32 REF1 主控双槽升级包 |\n"
            f"| {FILES[2]} | ESP32 无线桥 OTA 升级包 |\n"
            f"| {SUMS} | 三个文件的 SHA-256 校验值 |\n\n"
            "固件适用于已完成首次安装的配套设备。升级前停稳、空载、可靠支撑、失能并隔离电机动力，"
            "保持逻辑供电稳定。两个固件包请分别在 App 的对应入口选择。\n\n"
            f"[构建记录](https://github.com/{REPO}/actions/runs/{args.run}) · "
            f"[发布源码](https://github.com/{REPO}/tree/{sha})\n\n"
            f"<!-- build-run:{args.run} -->\n", encoding="utf-8")
        gh("release", "create", TAG, "--target", sha, "--draft", "--title",
           f"Dummy Control 1.0.{CODE} · STM32 {V['stm32']} · ESP32 {V['esp32']}",
           "--notes-file", notes, *files)
    if args.dispatch:
        gh("workflow", "run", "release.yml", "--ref", "main")


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("action", choices=("fetch", "stage"))
    cli.add_argument("--run", type=int, required=True)
    cli.add_argument("--inputs", type=Path, required=True)
    cli.add_argument("--signed", type=Path)
    cli.add_argument("--baseline", type=Path)
    cli.add_argument("--dispatch", action="store_true")
    args = cli.parse_args()
    sha = source(args.run)
    if args.action == "fetch":
        fetch(args.run, args.inputs)
    else:
        require(args.signed, "Expected --signed")
        stage(args, sha)


if __name__ == "__main__":
    main()
