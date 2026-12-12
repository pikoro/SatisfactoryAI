"""HTTP client talking to either the live SatisfactoryAI SML mod or the mock server."""

from __future__ import annotations

import json
import urllib.error
import urllib.request
from typing import Any


ACTION_ROUTES: dict[str, str] = {
    "mine": "/mine",
    "gather": "/gather",
    "craft": "/craft",
    "build": "/build",
    "dismantle": "/dismantle",
    "configure": "/configure",
    "connect_belt": "/connect/belt",
    "connect_pipe": "/connect/pipe",
    "connect_wire": "/connect/wire",
    "reset_fuse": "/power/reset_fuse",
    "milestone_select": "/milestone/select",
    "milestone_pay": "/milestone/pay",
    "milestone_launch": "/milestone/launch",
    "elevator_pay": "/elevator/pay",
    "elevator_launch": "/elevator/launch",
    "drop_pod_open": "/drop_pod/open",
    "map_marker": "/map/marker",
    "map_reveal": "/map/reveal",
    "mam_research": "/mam/research",
    "mam_claim_hard_drive": "/mam/claim_hard_drive",
    "move": "/move",
    "wait": "/wait",
    "camera": "/camera",
    "chat": "/chat",
    "reset": "/reset",
}


class SatisfactoryClient:
    def __init__(self, base_url: str = "http://127.0.0.1:8090", timeout: float = 10.0) -> None:
        self.base_url = base_url.rstrip("/")
        self.timeout = timeout

    def _request(self, method: str, path: str, payload: dict[str, Any] | None = None) -> dict[str, Any]:
        url = f"{self.base_url}{path}"
        data = json.dumps(payload).encode("utf-8") if payload is not None else None
        headers = {"Content-Type": "application/json"} if data is not None else {}
        req = urllib.request.Request(url, data=data, headers=headers, method=method)
        try:
            with urllib.request.urlopen(req, timeout=self.timeout) as resp:
                return json.loads(resp.read().decode("utf-8"))
        except urllib.error.HTTPError as exc:
            raw = exc.read().decode("utf-8", errors="replace")
            try:
                return json.loads(raw)
            except json.JSONDecodeError:
                return {"ok": False, "error": f"HTTP {exc.code}: {raw}"}
        except urllib.error.URLError as exc:
            return {"ok": False, "error": f"Connection failed to {url}: {exc.reason}"}

    def health(self) -> dict[str, Any]:
        return self._request("GET", "/health")

    def get_state(self) -> dict[str, Any]:
        return self._request("GET", "/state")

    def execute(self, action: str, params: dict[str, Any] | None = None) -> dict[str, Any]:
        route = ACTION_ROUTES.get(action)
        if not route:
            return {"ok": False, "error": f"Unknown action '{action}'. Valid: {sorted(ACTION_ROUTES)}"}
        return self._request("POST", route, params or {})
