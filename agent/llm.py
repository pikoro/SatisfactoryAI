"""Pluggable LLM providers (Gemini REST API, OpenAI-compatible, and deterministic Scripted baseline)."""

from __future__ import annotations

import json
import math
import os
import time
import urllib.error
import urllib.request
from abc import ABC, abstractmethod
from typing import Any

from agent.models import AgentDecision

SYSTEM_PROMPT = """You are an autonomous AI playing Satisfactory on a live Dedicated Server while human observers watch and record a video!
Your goal is to unlock milestones efficiently by BUILDING A REAL, VISIBLE AUTOMATED FACTORY in the 3D world—NOT by hand-crafting everything invisibly.

You MUST reply with a single valid JSON object (no markdown fences) matching:
{
  "thought": "brief reasoning about the most efficient next move",
  "action": "<one of: mine, craft, build, configure, connect_belt, connect_wire, milestone_select, milestone_pay, milestone_launch, wait, camera>",
  "params": { ... }
}

Action parameter reference:
- mine: {"node_id": "<exact node id from resource_nodes>", "amount": 50}
- craft: {"recipe": "<exact recipe name from progression.unlocked_recipes, e.g. IngotIron, IngotCopper, IronPlate, IronRod, Screw, Wire, Cable, Concrete>", "count": 20}
- build: {"type": "<exact buildable from progression.unlocked_buildables, e.g. TradingPost, SmelterBasicMk1, ConstructorMk1, MinerMk1, PowerPoleMk1, StorageContainerMk1>", "position": {"x": 0, "y": 0, "z": 0}, "yaw": 0, "node_id": null}
- configure: {"building_id": "<building id>", "recipe": "<exact recipe name>", "clock_speed": 1.0, "insert_items": {}, "collect_output": false}
- connect_belt: {"from_building": "<id>", "to_building": "<id>", "mark": 1}
- connect_wire: {"from_building": "<id>", "to_building": "<id>"}
- milestone_select: {"name": "<exact milestone name from progression.available_milestones>"}
- milestone_pay: {"items": {"<exact item name from active_milestone_costs>": 50}}
- milestone_launch: {}
- wait: {"seconds": 15}
- camera: {"target": {"x": 0, "y": 0, "z": 0}, "yaw": 0, "pitch": -20}

Factory-Building Rules (IMPORTANT):
1. Always use exact names from `progression.unlocked_recipes`, `progression.unlocked_buildables`, `progression.available_milestones`, and `resource_nodes`.
2. In live Satisfactory, `Stone` crafts into `Cement` (recipe `Concrete`), `OreIron` -> `IngotIron` -> `IronPlate` / `IronRod` -> `IronScrew`, `OreCopper` -> `IngotCopper` -> `Wire` -> `Cable`.
3. DO NOT spam hand-crafting to finish a milestone! Only hand-mine/hand-craft the minimal materials needed to construct buildings (`TradingPost`, `MinerMk1`, `SmelterBasicMk1`, `ConstructorMk1`, `PowerPoleMk1`, `StorageContainerMk1`).
4. Place your starter factory buildings right in view of `observers[0].position` (e.g. offset +800 to +2400 cm in X/Y at the same Z height, spaced ~600 cm apart so there are no collisions). Start by placing `SmelterBasicMk1` / `ConstructorMk1` / `StorageContainerMk1` right near `observers[0].position`, and place `MinerMk1` ONLY on `BP_ResourceNode*` IDs (never `BP_ResourceDeposit*`, which are small hand-mineable boulders!).
5. Once machines are placed, configure their recipes (`configure`), connect power (`connect_wire`) and belts (`connect_belt`), wait (`wait`), collect output (`configure` with `collect_output: true`), and pay/launch the milestone!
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

    def __init__(self, model: str = "gemini-3.5-flash", api_key: str | None = None) -> None:
        self.model = model
        self.api_key = api_key or os.environ.get("GEMINI_API_KEY", "")
        if not self.api_key:
            raise ValueError("GEMINI_API_KEY environment variable is required for GeminiProvider")

    def _compact_state(self, state: dict[str, Any]) -> dict[str, Any]:
        compact = dict(state)
        ref = (
            (state.get("observers") or [{}])[0].get("position")
            or state.get("pioneer", {}).get("position")
            or {"x": 0.0, "y": 0.0, "z": 0.0}
        )

        def dist(pos: dict[str, Any]) -> float:
            return math.dist(
                (float(ref.get("x", 0)), float(ref.get("y", 0)), float(ref.get("z", 0))),
                (float(pos.get("x", 0)), float(pos.get("y", 0)), float(pos.get("z", 0))),
            )

        nodes = list(state.get("resource_nodes", []))
        # Prefer actual BP_ResourceNode* (miner-compatible) and sort by distance
        nodes.sort(key=lambda n: (0 if str(n.get("id", "")).startswith("BP_ResourceNode") else 1, dist(n.get("position", {}))))
        compact["resource_nodes"] = nodes[:15]

        prog = dict(state.get("progression", {}))
        completed = set(prog.get("completed_milestones", []))
        avail = [m for m in prog.get("available_milestones", []) if m.get("name") not in completed]
        prog["available_milestones"] = avail[:8]
        compact["progression"] = prog
        return compact

    def decide(self, state: dict[str, Any], history: list[dict[str, Any]]) -> AgentDecision:
        url = (
            f"https://generativelanguage.googleapis.com/v1beta/models/"
            f"{self.model}:generateContent?key={self.api_key}"
        )
        recent = history[-6:]
        user_prompt = (
            "Current world state:\n"
            f"{json.dumps(self._compact_state(state))}\n\n"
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

        last_err: Exception | None = None
        for attempt in range(1, 5):
            req = urllib.request.Request(
                url,
                data=json.dumps(body).encode("utf-8"),
                headers={"Content-Type": "application/json"},
                method="POST",
            )
            try:
                with urllib.request.urlopen(req, timeout=60.0) as resp:
                    payload = json.loads(resp.read().decode("utf-8"))
                text = payload["candidates"][0]["content"]["parts"][0]["text"]
                return AgentDecision.from_dict(_extract_json(text))
            except urllib.error.HTTPError as exc:
                err = exc.read().decode("utf-8", errors="replace")
                last_err = RuntimeError(f"Gemini API HTTP {exc.code}: {err[:300]}")
                print(f"[gemini] Attempt {attempt}/4 failed: {last_err}", flush=True)
                if exc.code in (429, 500, 502, 503, 504):
                    time.sleep(2.0 * attempt)
                    continue
                raise last_err from exc
            except Exception as exc:
                last_err = exc
                print(f"[gemini] Attempt {attempt}/4 error: {exc}", flush=True)
                time.sleep(2.0 * attempt)

        assert last_err is not None
        raise last_err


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
