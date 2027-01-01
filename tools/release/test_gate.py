"""Offline release checks. Do not contact GitHub or use a signing key."""
import os
import unittest
from unittest.mock import patch
from copy import deepcopy

import gate
from verify import TAG, FIRST_BASE, FILES, SUMS, BASE_APK_SHA, V, newer

SHA = "a" * 40
NAME = "example/example"


class Gate(unittest.TestCase):
    def setUp(self):
        env = patch.dict(os.environ, GITHUB_SHA=SHA, GITHUB_REF="refs/heads/main", GITHUB_REPOSITORY=NAME)
        env.start()
        self.addCleanup(env.stop)
        draft = dict(id=14, tag_name=TAG, name=TAG, body="<!-- build-run:52 -->", draft=True,
                     target_commitish=SHA, prerelease=False, assets=[])
        for i, name in enumerate([*FILES, SUMS, "previous.apk"]):
            draft["assets"].append(dict(id=100+i, name=name, state="uploaded", size=343,
                                        digest="sha256:" + (BASE_APK_SHA if i == 4 else "1"*64)))
        self.draft = draft
        self.run = dict(path=".github/workflows/build.yml", head_sha=SHA, head_branch="main",
                        head_repository={"full_name": NAME}, event="push", conclusion="success")
        self.refs = []
        self.writes = []
        host = patch.object(gate, "api", side_effect=self.query)
        host.start()
        self.addCleanup(host.stop)

    def query(self, path, method="GET", payload=None):
        if method != "GET":
            self.writes.append((method, path))
        if method == "DELETE" and path == "releases/assets/104":
            self.draft["assets"].pop()
            return
        if path == "releases/14":
            if method == "PATCH":
                self.draft.update(payload)
                self.draft["html_url"] = "offline"
            return deepcopy(self.draft)
        return deepcopy({"releases?per_page=100": [self.draft], "actions/runs/52": self.run,
                         "branches/main": {"commit": {"sha": SHA}}, f"git/matching-refs/tags/{TAG}": self.refs,
                         f"commits/{TAG}": {"sha": SHA}}[path])

    def test_publish(self):
        os.environ["APPROVED_SEAL"] = gate.plan()[-1]
        gate.publish()
        self.assertEqual(self.writes, [("DELETE", "releases/assets/104"), ("PATCH", "releases/14")])
        self.assertFalse(self.draft["draft"])
        self.assertEqual(set(gate.assets(self.draft)), set(FILES + [SUMS]))

    def test_change_after_smoke(self):
        os.environ["APPROVED_SEAL"] = gate.plan()[-1]
        self.draft["assets"][0]["digest"] = "sha256:" + "9"*64
        self.assertRaises(ValueError, gate.publish)
        self.assertFalse(self.writes)

    def test_fail_closed(self):
        for field, value in [("head_sha", "0"*40), ("head_branch", "test"), ("conclusion", "failure"),
                             ("event", "pull_request"), ("head_repository", {"full_name": "fork/fork"})]:
            with patch.dict(self.run, {field: value}):
                self.assertRaises(ValueError, gate.plan)
        for item in [self.draft["assets"][:-1], self.draft["assets"]*2]:
            with patch.dict(self.draft, {"assets": item}):
                self.assertRaises(ValueError, gate.plan)
        with patch.dict(self.draft["assets"][-1], digest="sha256:" + "2"*64):
            self.assertRaises(ValueError, gate.plan)
        self.refs.append({"ref": "refs/tags/" + TAG, "object": {"sha": "f"*40}})
        self.assertRaises(ValueError, gate.plan)
        self.assertFalse(self.writes)

    def test_versions(self):
        newer(FIRST_BASE)
        for key in V:
            self.assertRaises(ValueError, newer, dict(FIRST_BASE, **{key: V[key]}))


if __name__ == "__main__":
    unittest.main()
