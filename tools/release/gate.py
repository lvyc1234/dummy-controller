"""GitHub-hosted release gate. Only the final job may publish a verified draft."""
import argparse
import json
import hashlib
import os
from pathlib import Path
import re
import subprocess

from verify import BASE_APK_SHA, FILES, FIRST_BASE, SUMS, TAG, newer, require


def api(path, *, binary=False, method="GET", payload=None):
    args = ["gh", "api", f"repos/{os.environ['GITHUB_REPOSITORY']}/{path}", "--method", method]
    if binary:
        args.extend(["-H", "Accept: application/octet-stream"])
    if payload is not None:
        args.extend(["--input", "-"])
    result = subprocess.run(args, input=json.dumps(payload).encode() if payload else None,
                            stdout=subprocess.PIPE, check=True, timeout=180).stdout
    return result if binary or not result else json.loads(result)


def assets(release):
    items = {a["name"]: a for a in release["assets"]}
    require(len(items) == len(release["assets"]), "Duplicate asset")
    return items


def same_assets(actual, expected):
    return set(actual) == set(expected) and all(
        all(actual[name][key] == item[key] for key in ("id", "digest", "size", "state"))
        for name, item in expected.items())


def get_previous():
    releases = api("releases?per_page=100")
    if not any(not r["draft"] and not r["prerelease"] for r in releases):
        require(len(releases) < 100, "Cannot determine the previous release")
        return FIRST_BASE, None
    latest = api("releases/latest")
    tag = latest["tag_name"]
    require(re.fullmatch(r"v1\.0\.[0-9]+", tag), "Unrecognized latest tag")
    prev = json.loads(get_manifest(tag))
    require(tag == f"v1.0.{prev['android']}", "Previous manifest does not match the release")
    return prev, assets(latest)[f"DummyControl-{prev['android']}.apk"]


def get_manifest(tag):
    import base64
    return base64.b64decode(api(f"contents/release.json?ref={tag}")["content"])


def plan():
    sha = os.environ["GITHUB_SHA"]
    require(os.environ["GITHUB_REF"] in ("refs/heads/main", "refs/tags/" + TAG), "Unexpected ref")
    require(api("branches/main")["commit"]["sha"] == sha, "main has advanced")
    for ref in api(f"git/matching-refs/tags/{TAG}"):
        if ref["ref"] == "refs/tags/" + TAG:
            require(ref["object"]["sha"] == sha, "Tag already in use")
    drafts = [r for r in api("releases?per_page=100") if r["tag_name"] == TAG]
    require(len(drafts) == 1 and drafts[0]["draft"], "Expected exactly one unpublished draft")
    draft = drafts[0]
    require(not draft["prerelease"] and draft["target_commitish"] == sha, "Wrong draft target")
    m = re.search(r"<!-- build-run:([0-9]+) -->", draft["body"] or "")
    require(m, "Missing build ID")
    run_id = int(m[1])
    run = api(f"actions/runs/{run_id}")
    require(run["path"] == ".github/workflows/build.yml" and run["head_sha"] == sha and
            run["head_branch"] == "main" and run["conclusion"] == "success" and
            run["event"] in ("workflow_dispatch", "push") and
            run["head_repository"]["full_name"] == os.environ["GITHUB_REPOSITORY"], "Build identity")
    prev, old = get_previous()
    newer(prev)
    files = assets(draft)
    expected = set(FILES + [SUMS])
    if not old and "previous.apk" in files:
        old = files["previous.apk"]
        require(old["digest"] == "sha256:" + BASE_APK_SHA, "Unexpected bootstrap APK")
        expected.add("previous.apk")
    require(set(files) == expected and old, "Missing or extra assets")
    signed = {name: files[name] for name in FILES + [SUMS]}
    for item in [*signed.values(), old]:
        require(item["state"] == "uploaded" and 0 < item["size"] < 50 * 1024**2 and
                re.fullmatch(r"sha256:[0-9a-f]{64}", item["digest"]), "Incomplete asset")
    seal = hashlib.sha256(json.dumps([
        draft["id"], draft["tag_name"], draft["name"], draft["body"], sha, run_id,
        [(f["id"], f["name"], f["digest"]) for f in [*signed.values(), old]]
    ], sort_keys=True).encode()).hexdigest()
    return draft, signed, prev, old, run_id, seal


def download(item, dest):
    data = api(f"releases/assets/{item['id']}", binary=True)
    require(len(data) == item["size"] and "sha256:" + hashlib.sha256(data).hexdigest() == item["digest"],
            "Release download mismatch")
    with dest.open("xb") as f:
        f.write(data)


def collect():
    draft, signed, prev, old, build, seal = plan()
    folder = Path("dist")
    folder.mkdir()
    for name, item in signed.items():
        download(item, folder / name)
    download(old, Path("previous.apk"))
    Path("baseline.json").write_text(json.dumps(prev), encoding="utf-8")
    with open(os.environ["GITHUB_OUTPUT"], "a", encoding="utf-8") as out:
        print(f"build={build}\nseal={seal}", file=out)
    print("Verified source", build, "for", TAG, "draft", draft["id"])


def publish():
    draft, signed, _, old, _, seal = plan()
    require(seal == os.environ["APPROVED_SEAL"], "Release changed after verification")
    # The first update uses the previous signed build as a temporary draft-only test fixture.
    if "previous.apk" in assets(draft):
        require(old["digest"] == "sha256:" + BASE_APK_SHA, "Refuse unrelated asset deletion")
        api(f"releases/assets/{old['id']}", method="DELETE")
    path = f"releases/{draft['id']}"
    check = api(path)
    require(check["draft"] and all(check[k] == draft[k] for k in
            ("tag_name", "target_commitish", "name", "body", "prerelease")) and
            same_assets(assets(check), signed), "Unverified release contents")
    result = api(path, method="PATCH", payload={"draft": False, "make_latest": "true"})
    require(not result["draft"] and result["tag_name"] == TAG and same_assets(assets(result), signed),
            "Release publication")
    require(api(f"commits/{TAG}")["sha"] == os.environ["GITHUB_SHA"], "Tag mismatch")
    print(result["html_url"])


if __name__ == "__main__":
    cli = argparse.ArgumentParser()
    cli.add_argument("step", choices=["collect", "publish"])
    (collect if cli.parse_args().step == "collect" else publish)()
