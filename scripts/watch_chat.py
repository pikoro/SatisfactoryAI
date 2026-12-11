#!/usr/bin/env python3
"""Wait for the next human player message in Satisfactory's in-game chat.

Polls GET /state on the SatisfactoryAI mod (default http://127.0.0.1:8090) and
exits immediately with the new player message(s) printed as JSON, allowing
Antigravity to wake up automatically and respond in-game without Alt-Tabbing.
"""

from __future__ import annotations

import argparse
import json
import sys
import time
import urllib.error
import urllib.request


def fetch_chat(server_url: str) -> list[dict] | None:
    try:
        with urllib.request.urlopen(f"{server_url.rstrip('/')}/state", timeout=3.0) as resp:
            data = json.loads(resp.read().decode("utf-8"))
        return data.get("chat_messages", [])
    except (urllib.error.URLError, TimeoutError, json.JSONDecodeError, OSError):
        return None


def is_human_message(msg: dict) -> bool:
    sender = (msg.get("sender") or "").strip()
    text = (msg.get("text") or "").strip()
    if not text or sender.lower() == "ai":
        return False
    if "<PlayerName/> has joined the game!" in text or "<PlayerName/> has left the game!" in text:
        return False
    return True


def main() -> int:
    parser = argparse.ArgumentParser(description="Wait for next human chat message in Satisfactory.")
    parser.add_argument("--server-url", default="http://127.0.0.1:8090")
    parser.add_argument("--since", type=float, default=None, help="Only return messages with timestamp > since")
    parser.add_argument("--interval", type=float, default=1.5, help="Poll interval in seconds")
    args = parser.parse_args()

    last_ts = args.since
    if last_ts is None:
        # Baseline against current latest timestamp so we only trigger on NEW messages
        while True:
            msgs = fetch_chat(args.server_url)
            if msgs is not None:
                last_ts = max((float(m.get("timestamp", 0.0)) for m in msgs), default=0.0)
                break
            time.sleep(args.interval)

    while True:
        msgs = fetch_chat(args.server_url)
        if msgs is not None:
            # Handle server restart where game_time_seconds / timestamps reset to 0
            max_ts = max((float(m.get("timestamp", 0.0)) for m in msgs), default=0.0)
            if max_ts + 5.0 < last_ts:
                last_ts = 0.0

            new_human = [
                m for m in msgs
                if float(m.get("timestamp", 0.0)) > last_ts and is_human_message(m)
            ]
            if new_human:
                print(json.dumps({"new_messages": new_human}, indent=2), flush=True)
                return 0
        time.sleep(args.interval)


if __name__ == "__main__":
    sys.exit(main())
