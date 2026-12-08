"""Optional OBS Studio WebSocket controller for automated recording & milestone clips."""

from __future__ import annotations

from typing import Any


class OBSRecorder:
    """Thin wrapper around obsws-python (optional dependency)."""

    def __init__(self, host: str = "127.0.0.1", port: int = 4455, password: str = "") -> None:
        self.host = host
        self.port = port
        self.password = password
        self._client: Any = None

    def connect(self) -> bool:
        try:
            import obsws_python as obs  # type: ignore[import-not-found]
        except ImportError:
            return False
        self._client = obs.ReqClient(host=self.host, port=self.port, password=self.password, timeout=3)
        return True

    def start_recording(self) -> bool:
        if not self._client:
            return False
        self._client.start_record()
        return True

    def stop_recording(self) -> str | None:
        if not self._client:
            return None
        resp = self._client.stop_record()
        return getattr(resp, "output_path", None)

    def split_chapter(self) -> bool:
        if not self._client:
            return False
        try:
            self._client.create_record_chapter()
            return True
        except Exception:
            return False
