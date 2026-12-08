"""Pluggable LLM providers (Gemini REST API, OpenAI-compatible, and deterministic Scripted baseline)."""

from __future__ import annotations

import json
import os
import urllib.error
import urllib.request
from abc import ABC, abstractmethod
from typing import Any

from agent.models import AgentDecision

SYSTEM_PROMPT = """You are an autonomous AI playing Satisfactory to unlock milestones as efficiently as possible.
You MUST reply with a single valid JSON object (no markdown fences) matching:
{
  "thought": "brief reasoning about the most efficient next move",
  "action": "<one of: mine, craft, build, configure, connect_belt, connect_wire, milestone_select, milestone_pay, milestone_launch, wait, camera>",
  "params": { ... }
}

Action parameter reference:
- mine: {"node_id": "node_iron_1", "amount": 20}
- craft: {"recipe": "IronIngot"|"CopperIngot"|"IronPlate"|"IronRod"|"Screw"|"Wire"|"Cable"|"Concrete", "count": 10}
- build: {"type": "Smelter"|"Constructor"|"MinerMk1"|"BiomassBurner"|"PowerPoleMk1"|"StorageContainer", "position": {"x": 800, "y": 200, "z": 0}, "yaw": 0, "node_id": null}
- configure: {"building_id": "b_1", "recipe": "IronIngot", "clock_speed": 1.0, "insert_items": {}, "collect_output": false}
- connect_belt: {"from_building": "b_1", "to_building": "b_2", "mark": 1}
- connect_wire: {"from_building": "b_0", "to_building": "b_1"}
- milestone_select: {"name": "HUB Upgrade 1"}
- milestone_pay: {"items": {"IronRod": 10}}
- milestone_launch: {}
- wait: {"seconds": 20}
- camera: {"target": {"x": 800, "y": 0, "z": 200}, "yaw": 45, "pitch": -25}
"""


def _extract_json(text: str) -> dict[str, Any]:
    cleaned = text.strip()
    if cleaned.startswith("```"):
        lines = cleaned.splitlines()
        cleaned = "\n".join(line for line in lines if not line.strip().startswith("```")).strip()
    start = cleaned.find("{")
    end = cleaned.rfind("}")
    if start != -1 and end != -1 and end > start:
        cleaned = cleaned[start : end + 1]
    return json.loads(cleaned)


class LLMProvider(ABC):
    name: str = "base"

    @abstractmethod
    def decide(self, state: dict[str, Any], history: list[dict[str, Any]]) -> AgentDecision:
        raise NotImplementedError


class GeminiProvider(LLMProvider):
    """Calls the Gemini REST API directly using GEMINI_API_KEY (zero third-party deps)."""

    name = "gemini"

    def __init__(self, model: str = "gemini-2.5-flash", api_key: str | None = None) -> None:
        self.model = model
        self.api_key = api_key or os.environ.get("GEMINI_API_KEY", "")
        if not self.api_key:
            raise ValueError("GEMINI_API_KEY environment variable is required for GeminiProvider")

    def decide(self, state: dict[str, Any], history: list[dict[str, Any]]) -> AgentDecision:
        url = (
            f"https://generativelanguage.googleapis.com/v1beta/models/"
            f"{self.model}:generateContent?key={self.api_key}"
        )
        recent = history[-6:]
        user_prompt = (
            "Current world state:\n"
            f"{json.dumps(state)}\n\n"
            "Recent actions:\n"
            f"{json.dumps(recent)}\n\n"
            "Choose the single best next action as JSON."
        )
        body = {
            "system_instruction": {"parts": [{"text": SYSTEM_PROMPT}]},
            "contents": [{"role": "user", "parts": [{"text": user_prompt}]}],
            "generationConfig": {
                "temperature": 0.2,
                "responseMimeType": "application/json",
            },
        }
        req = urllib.request.Request(
            url,
            data=json.dumps(body).encode("utf-8"),
            headers={"Content-Type": "application/json"},
            method="POST",
        )
        try:
            with urllib.request.urlopen(req, timeout=30.0) as resp:
                payload = json.loads(resp.read().decode("utf-8"))
        except urllib.error.HTTPError as exc:
            err = exc.read().decode("utf-8", errors="replace")
            raise RuntimeError(f"Gemini API HTTP {exc.code}: {err}") from exc

        text = payload["candidates"][0]["content"]["parts"][0]["text"]
        return AgentDecision.from_dict(_extract_json(text))


class ScriptedBaselineProvider(LLMProvider):
    """Deterministic heuristic agent for offline testing and benchmarking baseline."""

    name = "scripted"

    # Crafting dependency chain for Tier 0-1 items
    RECIPE_TREE: dict[str, tuple[str, dict[str, int], int]] = {
        "IronIngot": ("IronIngot", {"IronOre": 1}, 1),
        "CopperIngot": ("CopperIngot", {"CopperOre": 1}, 1),
        "IronPlate": ("IronPlate", {"IronIngot": 3}, 2),
        "IronRod": ("IronRod", {"IronIngot": 1}, 1),
        "Screw": ("Screw", {"IronRod": 1}, 4),
        "Wire": ("Wire", {"CopperIngot": 1}, 2),
        "Cable": ("Cable", {"Wire": 2}, 1),
        "Concrete": ("Concrete", {"Limestone": 3}, 1),
    }

    ORE_TO_NODE_RESOURCE = {
        "IronOre": "IronOre",
        "CopperOre": "CopperOre",
        "Limestone": "Limestone",
    }

    def _find_node(self, state: dict[str, Any], resource: str) -> str | None:
        for n in state.get("resource_nodes", []):
            if n["resource"] == resource:
                return n["id"]
        return None

    def _produce_step(self, state: dict[str, Any], item: str, need: int) -> AgentDecision:
        inv = state["pioneer"]["inventory"]
        have = inv.get(item, 0)
        deficit = max(1, need - have)

        if item in self.ORE_TO_NODE_RESOURCE:
            node_id = self._find_node(state, item)
            amount = min(50, max(10, deficit))
            return AgentDecision(
                thought=f"Need {deficit} more {item}; mining from {node_id}.",
                action="mine",
                params={"node_id": node_id, "amount": amount},
            )

        recipe_name, inputs, out_qty = self.RECIPE_TREE[item]
        batches = (deficit + out_qty - 1) // out_qty
        batches = min(batches, 30)
        for in_item, per_batch in inputs.items():
            req_in = per_batch * batches
            if inv.get(in_item, 0) < req_in:
                return self._produce_step(state, in_item, req_in)

        return AgentDecision(
            thought=f"Crafting {batches}x {recipe_name} to cover {deficit} {item}.",
            action="craft",
            params={"recipe": recipe_name, "count": batches},
        )

    def decide(self, state: dict[str, Any], history: list[dict[str, Any]]) -> AgentDecision:
        prog = state["progression"]
        inv = state["pioneer"]["inventory"]

        # 1. Select next available milestone if none is active
        if not prog.get("active_milestone"):
            avail = prog.get("available_milestones", [])
            if not avail:
                return AgentDecision(
                    thought="All available milestones completed; waiting briefly.",
                    action="wait",
                    params={"seconds": 5.0},
                )
            target = avail[0]["name"]
            return AgentDecision(
                thought=f"Selecting next milestone: {target}.",
                action="milestone_select",
                params={"name": target},
            )

        # 2. Check remaining milestone costs
        costs = prog.get("active_milestone_costs", {})
        paid = prog.get("active_milestone_paid", {})
        remaining = {k: v - paid.get(k, 0) for k, v in costs.items() if v - paid.get(k, 0) > 0}

        if not remaining:
            return AgentDecision(
                thought=f"All costs paid for {prog['active_milestone']}; launching milestone!",
                action="milestone_launch",
                params={},
            )

        # 3. Deposit any milestone items we already have in inventory
        payable = {k: min(inv.get(k, 0), need) for k, need in remaining.items() if inv.get(k, 0) > 0}
        if payable:
            return AgentDecision(
                thought=f"Depositing {payable} toward {prog['active_milestone']}.",
                action="milestone_pay",
                params={"items": payable},
            )

        # 4. Otherwise mine/craft the first missing item
        first_item, first_need = next(iter(remaining.items()))
        return self._produce_step(state, first_item, first_need)


def build_provider(provider_name: str, model: str) -> LLMProvider:
    if provider_name == "scripted":
        return ScriptedBaselineProvider()
    if provider_name == "gemini":
        return GeminiProvider(model=model)
    raise ValueError(f"Unsupported provider '{provider_name}'. Use 'scripted' or 'gemini'.")
