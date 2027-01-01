import unittest

from scripts.ci.prune_compiler_caches import candidates


MAIN = "refs/heads/master"
LINUX = "ccache-linux-x86_64-"
MAC = "macos-build-arm64-" + "a" * 64 + "-"


def entry(cache_id, key, ref=MAIN, version="v1"):
    return dict(id=cache_id, key=key, ref=ref, version=version, created_at=f"2027-01-{cache_id:02d}")


class RetentionTest(unittest.TestCase):
    def test_latest_per_target_toolchain_and_cache_version(self):
        newest = entry(4, MAC + "trim-2027-01-04")
        entries = [
            newest,
            entry(1, LINUX + "123456"),
            entry(2, LINUX + "2027-01-02"),
            entry(3, MAC + "a" * 40),
            newest,
            entry(5, MAC + "2027-01-05", version="v2"),
            entry(6, MAC.replace("a" * 64, "b" * 64) + "2027-01-06"),
            entry(7, MAC.replace("arm64", "x86_64") + "2027-01-07"),
            entry(8, "ccache-linux-aarch64-2027-01-08"),
        ]
        self.assertEqual([e["id"] for e in candidates(entries, MAIN, self.fail)], [3, 1])

    def test_only_known_compiler_keys_on_closed_pr_merge_refs(self):
        closed = "refs/pull/7/merge"
        key = LINUX + "trim-2027-01-01"
        entries = [
            entry(1, key, closed),
            entry(2, key, "refs/pull/8/merge"),
            entry(3, key, "refs/heads/topic"),
            entry(4, key, "refs/tags/v1"),
            entry(5, "install-qt-action-mac", closed),
            entry(6, "macos-arm64-dependencies", closed),
            entry(7, "ffmpeg-ubuntu-22.04", closed),
            entry(8, LINUX + "other", closed),
            entry(9, key, "refs/pull/7/head"),
        ]
        plan = candidates(entries, MAIN, lambda number: number == "7")
        self.assertEqual([e["id"] for e in plan], [1])
