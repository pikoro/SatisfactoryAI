"""Run telemetry logger, milestone benchmark tracker, and video chapter writer."""

from __future__ import annotations

import json
import time
from dataclasses import asdict
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

from agent.models import AgentDecision, MilestoneRecord


def _fmt_chapter_ts(seconds: float) -> str:
    total = max(0, int(seconds))
    hrs, rem = divmod(total, 3600)
    mins, secs = divmod(rem, 60)
    if hrs > 0:
        return f"{hrs:02d}:{mins:02d}:{secs:02d}"
    return f"{mins:02d}:{secs:02d}"


class TelemetryLogger:
    def __init__(self, run_dir: Path, provider: str, model: str) -> None:
        self.run_dir = run_dir
        self.run_dir.mkdir(parents=True, exist_ok=True)
        self.events_path = self.run_dir / "events.jsonl"
        self.summary_path = self.run_dir / "summary.json"
        self.chapters_path = self.run_dir / "chapters.txt"
        self.provider = provider
        self.model = model
        self.started_at = time.monotonic()
        self.started_iso = datetime.now(timezone.utc).isoformat()
        self.milestones: list[MilestoneRecord] = []
        self._seen_milestones: set[str] = set()
        self.total_steps = 0
        self.failed_actions = 0

        self.chapters_path.write_text("00:00 Run Start\n", encoding="utf-8")

    def wall_elapsed(self) -> float:
        return round(time.monotonic() - self.started_at, 2)

    def record_step(
        self,
        step: int,
        state: dict[str, Any],
        decision: AgentDecision,
        result: dict[str, Any],
    ) -> list[MilestoneRecord]:
        self.total_steps = step
        if not result.get("ok", False):
            self.failed_actions += 1

        event = {
            "step": step,
            "wall_time_seconds": self.wall_elapsed(),
            "game_time_seconds": state.get("game_time_seconds", 0.0),
            "tier": state.get("progression", {}).get("current_tier", 0),
            "active_milestone": state.get("progression", {}).get("active_milestone"),
            "thought": decision.thought,
            "action": decision.action,
            "params": decision.params,
            "result": result,
        }
        with self.events_path.open("a", encoding="utf-8") as fh:
            fh.write(json.dumps(event) + "\n")

        newly_completed: list[MilestoneRecord] = []
        completed_list = state.get("progression", {}).get("completed_milestones", [])
        for name in completed_list:
            if name not in self._seen_milestones:
                self._seen_milestones.add(name)
                rec = MilestoneRecord(
                    name=name,
                    tier=state.get("progression", {}).get("current_tier", 0),
                    step_index=step,
                    game_time_seconds=float(state.get("game_time_seconds", 0.0)),
                    wall_time_seconds=self.wall_elapsed(),
                    building_count=len(state.get("buildings", [])),
                    power_capacity_mw=float(state.get("power", {}).get("capacity_mw", 0.0)),
                    power_consumption_mw=float(state.get("power", {}).get("consumption_mw", 0.0)),
                )
                self.milestones.append(rec)
                newly_completed.append(rec)
                with self.chapters_path.open("a", encoding="utf-8") as cfh:
                    cfh.write(
                        f"{_fmt_chapter_ts(rec.wall_time_seconds)} Unlocked: {rec.name} "
                        f"(In-game {rec.game_time_seconds:.0f}s)\n"
                    )
        return newly_completed

    def write_summary(self, final_state: dict[str, Any]) -> dict[str, Any]:
        summary = {
            "started_at": self.started_iso,
            "provider": self.provider,
            "model": self.model,
            "total_steps": self.total_steps,
            "failed_actions": self.failed_actions,
            "wall_time_seconds": self.wall_elapsed(),
            "final_game_time_seconds": final_state.get("game_time_seconds", 0.0),
            "final_tier": final_state.get("progression", {}).get("current_tier", 0),
            "completed_milestones": [asdict(m) for m in self.milestones],
            "final_building_count": len(final_state.get("buildings", [])),
            "final_power": final_state.get("power", {}),
        }
        self.summary_path.write_text(json.dumps(summary, indent=2), encoding="utf-8")
        return summary
