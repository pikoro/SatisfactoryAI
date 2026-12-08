"""Local OBS Browser Source overlay server (http://127.0.0.1:8091/overlay)."""

from __future__ import annotations

import argparse
import json
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from typing import Any

OVERLAY_HTML = """<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8" />
<title>SatisfactoryAI Overlay</title>
<style>
  :root {
    --bg: rgba(15, 20, 28, 0.84);
    --border: rgba(250, 149, 73, 0.75);
    --accent: #fa9549;
    --ok: #5be38c;
    --err: #ff6b6b;
    --text: #eef3f8;
    --muted: #9eb0c2;
  }
  * { box-sizing: border-box; }
  body {
    margin: 0;
    padding: 20px;
    background: transparent;
    font-family: Inter, system-ui, -apple-system, sans-serif;
    color: var(--text);
  }
  .hud {
    width: 460px;
    background: var(--bg);
    border: 1.5px solid var(--border);
    border-radius: 12px;
    padding: 14px 16px;
    box-shadow: 0 10px 30px rgba(0,0,0,0.45);
  }
  .header {
    display: flex;
    justify-content: space-between;
    align-items: center;
    margin-bottom: 10px;
  }
  .badge {
    background: var(--accent);
    color: #111;
    font-weight: 700;
    font-size: 12px;
    padding: 3px 8px;
    border-radius: 6px;
    letter-spacing: 0.04em;
    text-transform: uppercase;
  }
  .provider { font-size: 12px; color: var(--muted); }
  .stats {
    display: grid;
    grid-template-columns: repeat(3, 1fr);
    gap: 8px;
    margin-bottom: 10px;
  }
  .stat {
    background: rgba(255,255,255,0.05);
    border-radius: 8px;
    padding: 8px;
  }
  .stat-label { font-size: 10px; color: var(--muted); text-transform: uppercase; }
  .stat-val { font-size: 15px; font-weight: 700; margin-top: 2px; }
  .section-label { font-size: 10px; color: var(--muted); text-transform: uppercase; margin-top: 8px; }
  .thought {
    font-size: 13px;
    line-height: 1.4;
    margin-top: 3px;
    color: #fff;
  }
  .action {
    margin-top: 4px;
    font-family: ui-monospace, SFMono-Regular, Menlo, monospace;
    font-size: 12px;
    padding: 6px 8px;
    border-radius: 6px;
    background: rgba(0,0,0,0.35);
    word-break: break-all;
  }
  .ok { color: var(--ok); }
  .err { color: var(--err); }
</style>
</head>
<body>
  <div class="hud">
    <div class="header">
      <span class="badge" id="tier">TIER 0</span>
      <span class="provider" id="provider">waiting for agent...</span>
    </div>
    <div class="stats">
      <div class="stat">
        <div class="stat-label">Milestone</div>
        <div class="stat-val" id="milestone">—</div>
      </div>
      <div class="stat">
        <div class="stat-label">Power</div>
        <div class="stat-val" id="power">0 / 0 MW</div>
      </div>
      <div class="stat">
        <div class="stat-label">Game Time</div>
        <div class="stat-val" id="time">0s</div>
      </div>
    </div>
    <div class="section-label">AI Reasoning</div>
    <div class="thought" id="thought">Idle</div>
    <div class="section-label">Last Action</div>
    <div class="action" id="action">—</div>
  </div>
<script>
  async function poll() {
    try {
      const res = await fetch('/state');
      const d = await res.json();
      document.getElementById('tier').textContent = `TIER ${d.tier ?? 0} • STEP ${d.step ?? 0}`;
      document.getElementById('provider').textContent = d.provider || 'idle';
      document.getElementById('milestone').textContent = d.active_milestone || 'None';
      const p = d.power || {consumption_mw: 0, capacity_mw: 0};
      document.getElementById('power').textContent = `${p.consumption_mw} / ${p.capacity_mw} MW`;
      document.getElementById('time').textContent = `${Math.round(d.game_time_seconds || 0)}s`;
      document.getElementById('thought').textContent = d.thought || 'Waiting...';
      const act = document.getElementById('action');
      act.textContent = d.last_action || '—';
      act.className = 'action ' + (d.last_ok === false ? 'err' : 'ok');
    } catch (_) {}
  }
  setInterval(poll, 500);
  poll();
</script>
</body>
</html>
"""


def create_overlay_server(host: str = "127.0.0.1", port: int = 8091) -> tuple[ThreadingHTTPServer, dict[str, Any]]:
    lock = threading.Lock()
    state: dict[str, Any] = {
        "step": 0,
        "provider": "idle",
        "tier": 0,
        "active_milestone": "None",
        "game_time_seconds": 0.0,
        "power": {"consumption_mw": 0.0, "capacity_mw": 0.0},
        "thought": "Waiting for agent to connect...",
        "last_action": "—",
        "last_ok": True,
    }

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, format: str, *args: Any) -> None:
            return

        def do_GET(self) -> None:
            if self.path in ("/", "/overlay"):
                raw = OVERLAY_HTML.encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Content-Length", str(len(raw)))
                self.end_headers()
                self.wfile.write(raw)
            elif self.path == "/state":
                with lock:
                    raw = json.dumps(state).encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(raw)))
                self.end_headers()
                self.wfile.write(raw)
            else:
                self.send_response(404)
                self.end_headers()

        def do_POST(self) -> None:
            if self.path != "/update":
                self.send_response(404)
                self.end_headers()
                return
            length = int(self.headers.get("Content-Length", "0"))
            payload = json.loads(self.rfile.read(length).decode("utf-8")) if length else {}
            with lock:
                state.update(payload)
            raw = b'{"ok": true}'
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

    return ThreadingHTTPServer((host, port), Handler), state


def main() -> None:
    parser = argparse.ArgumentParser(description="Run SatisfactoryAI OBS overlay server")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8091)
    args = parser.parse_args()
    server, _ = create_overlay_server(args.host, args.port)
    print(f"[overlay] OBS Browser Source URL: http://{args.host}:{args.port}/overlay")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()


if __name__ == "__main__":
    main()
