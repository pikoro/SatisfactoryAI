"""Shared dataclasses for agent actions, observations, and benchmark metrics."""

from __future__ import annotations

from dataclasses import dataclass, field
from typing import Any


@dataclass
class AgentDecision:
    thought: str
    action: str
    params: dict[str, Any] = field(default_factory=dict)

    @classmethod
    def from_dict(cls, data: dict[str, Any]) -> "AgentDecision":
        return cls(
            thought=str(data.get("thought", "")),
            action=str(data.get("action", "")),
            params=dict(data.get("params") or {}),
        )


@dataclass
class MilestoneRecord:
    name: str
    tier: int
    step_index: int
    game_time_seconds: float
    wall_time_seconds: float
    building_count: int
    power_capacity_mw: float
    power_consumption_mw: float
