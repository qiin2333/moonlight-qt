"""Plan compiler cache cleanup. No deletion unless explicitly invoked with --apply."""

import argparse
import functools
import json
import os
import re
import subprocess


# Accept only known snapshot formats (including the old run ID and SHA keys).
SNAPSHOT = re.compile(
    r"(?P<group>ccache-linux-(?:aarch64|x86_64)|macos-build-(?:arm64|x86_64)-[0-9a-f]{64})"
    r"-(?:[0-9]+|[0-9a-f]{40}|(?:trim-)?[0-9]{4}-[0-9]{2}-[0-9]{2})"
)


def candidates(entries, default_ref, is_closed):
    # Pagination can repeat an ID when another build uploads a cache.
    unique = {entry["id"]: entry for entry in entries}
    kept = set()
    for entry in sorted(unique.values(), key=lambda e: (e["created_at"], e["id"]), reverse=True):
        match = SNAPSHOT.fullmatch(entry["key"])
        if not match:
            continue
        if entry["ref"] == default_ref:
            group = (match["group"], entry["version"])
            if group in kept:
                yield entry
            kept.add(group)
        else:
            pr = re.fullmatch(r"refs/pull/([0-9]+)/merge", entry["ref"])
            if pr and is_closed(pr[1]):
                yield entry


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--apply", action="store_true")
    args = parser.parse_args()
    repo = "repos/" + os.environ["GITHUB_REPOSITORY"]
    endpoint = repo + "/actions/caches"

    @functools.cache
    def is_closed(number):
        state = subprocess.check_output(
            ["gh", "api", f"{repo}/pulls/{number}", "--jq", ".state"], text=True
        )
        return state.strip() == "closed"

    pages = json.loads(subprocess.check_output([
        "gh", "api", "--paginate", "--slurp", endpoint + "?per_page=100"
    ]))
    entries = (entry for page in pages for entry in page["actions_caches"])
    # Finish every read, including PR status checks, before deleting by immutable ID.
    plan = list(candidates(entries, os.environ["GITHUB_REF"], is_closed))
    print(f"{'Deleting' if args.apply else 'Would delete'} {len(plan)} snapshots, "
          f"{sum(e['size_in_bytes'] for e in plan) / 2**20:.1f} MiB")
    for entry in plan:
        cache_id = int(entry["id"])
        print(cache_id, entry["ref"], entry["key"])
        if args.apply:
            subprocess.run(["gh", "api", "--method", "DELETE", f"{endpoint}/{cache_id}"], check=True)


if __name__ == "__main__":
    main()
