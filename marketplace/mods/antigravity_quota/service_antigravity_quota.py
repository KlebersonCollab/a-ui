#!/usr/bin/env python3
"""Background service that polls `agy usage --json` and writes workspace/antigravity_quota.json."""

import json
import os
import shutil
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path

WORKSPACE_DIR = Path(__file__).resolve().parent.parent
OUT_PATH = WORKSPACE_DIR / "antigravity_quota.json"


def find_agy() -> str:
    found = shutil.which("agy")
    if found:
        return found
    for candidate in (
        Path.home() / ".local" / "bin" / "agy",
        Path("/usr/local/bin/agy"),
        Path("/usr/bin/agy"),
    ):
        if candidate.exists():
            return str(candidate)
    return "agy"


def write_atomic(path: Path, payload: dict) -> None:
    tmp = path.with_suffix(".json.tmp")
    tmp.write_text(json.dumps(payload, ensure_ascii=False, indent=2), encoding="utf-8")
    os.replace(tmp, path)


def main() -> int:
    now = time.time()
    fetched_local = datetime.now().strftime("%H:%M:%S")
    agy_bin = find_agy()

    try:
        proc = subprocess.run(
            [agy_bin, "usage", "--json"],
            capture_output=True,
            text=True,
            timeout=25,
            check=False,
        )
        raw = proc.stdout.strip()
        if proc.returncode != 0 or not raw:
            err = (proc.stderr or raw or f"exit code {proc.returncode}").strip()
            write_atomic(
                OUT_PATH,
                {
                    "status": "error",
                    "error": err,
                    "fetched_at": now,
                    "fetched_at_local": fetched_local,
                    "groups": [],
                },
            )
            print(f"[antigravity-quota] error: {err}", flush=True)
            return 1

        # Extract JSON object cleanly in case any extra text precedes it.
        start = raw.find("{")
        if start > 0:
            raw = raw[start:]
        parsed = json.loads(raw)

        cmd_data = parsed.get("command", {}).get("data", {})
        groups = cmd_data.get("groups", [])
        payload = {
            "status": "ok" if parsed.get("status") == "SUCCESS" else "error",
            "error": "" if parsed.get("status") == "SUCCESS" else str(parsed.get("response", "Unknown error")),
            "fetched_at": now,
            "fetched_at_local": fetched_local,
            "description": cmd_data.get("description", ""),
            "groups": groups,
        }
        write_atomic(OUT_PATH, payload)

        summary_parts = []
        for g in groups:
            b_parts = []
            for b in g.get("buckets", []):
                win = b.get("window", b.get("id", "?"))
                if b.get("disabled"):
                    b_parts.append(f"{win}=disabled")
                else:
                    pct = round(float(b.get("remaining_fraction", 0.0)) * 100)
                    b_parts.append(f"{win}={pct}%")
            summary_parts.append(f"{g.get('name', '?')}: {', '.join(b_parts)}")
        print(f"[antigravity-quota] ok ({fetched_local}) | " + " | ".join(summary_parts), flush=True)
        return 0
    except Exception as exc:
        write_atomic(
            OUT_PATH,
            {
                "status": "error",
                "error": str(exc),
                "fetched_at": now,
                "fetched_at_local": fetched_local,
                "groups": [],
            },
        )
        print(f"[antigravity-quota] exception: {exc}", flush=True)
        return 1


if __name__ == "__main__":
    sys.exit(main())
