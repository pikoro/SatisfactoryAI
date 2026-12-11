"""Local Satisfactory Tier 0-1 mock simulator implementing the SatisfactoryAI Mod HTTP API."""

from __future__ import annotations

import argparse
import json
import math
import threading
from dataclasses import dataclass, field
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from typing import Any


RECIPES: dict[str, dict[str, Any]] = {
    "IronIngot": {
        "machine": "Smelter",
        "inputs": {"IronOre": 1},
        "outputs": {"IronIngot": 1},
        "duration": 2.0,  # 30/min
    },
    "CopperIngot": {
        "machine": "Smelter",
        "inputs": {"CopperOre": 1},
        "outputs": {"CopperIngot": 1},
        "duration": 2.0,  # 30/min
    },
    "IronPlate": {
        "machine": "Constructor",
        "inputs": {"IronIngot": 3},
        "outputs": {"IronPlate": 2},
        "duration": 6.0,  # 20/min
    },
    "IronRod": {
        "machine": "Constructor",
        "inputs": {"IronIngot": 1},
        "outputs": {"IronRod": 1},
        "duration": 4.0,  # 15/min
    },
    "Screw": {
        "machine": "Constructor",
        "inputs": {"IronRod": 1},
        "outputs": {"Screw": 4},
        "duration": 6.0,  # 40/min
    },
    "Wire": {
        "machine": "Constructor",
        "inputs": {"CopperIngot": 1},
        "outputs": {"Wire": 2},
        "duration": 4.0,  # 30/min
    },
    "Cable": {
        "machine": "Constructor",
        "inputs": {"Wire": 2},
        "outputs": {"Cable": 1},
        "duration": 2.0,  # 30/min
    },
    "Concrete": {
        "machine": "Constructor",
        "inputs": {"Limestone": 3},
        "outputs": {"Concrete": 1},
        "duration": 4.0,  # 15/min
    },
}

BUILDABLES: dict[str, dict[str, Any]] = {
    "HUB": {"cost": {}, "power_mw": -20.0},  # negative = generates power (HUB Biomass Burner)
    "BiomassBurner": {"cost": {"IronPlate": 15, "IronRod": 15, "Wire": 25}, "power_mw": -30.0},
    "MinerMk1": {"cost": {"IronPlate": 10, "Concrete": 10}, "power_mw": 5.0},
    "Smelter": {"cost": {"IronRod": 5, "Wire": 8}, "power_mw": 4.0},
    "Constructor": {"cost": {"IronPlate": 8, "Cable": 8}, "power_mw": 4.0},
    "StorageContainer": {"cost": {"IronPlate": 10, "IronRod": 10}, "power_mw": 0.0},
    "PowerPoleMk1": {"cost": {"Wire": 3, "IronRod": 1, "Concrete": 1}, "power_mw": 0.0},
    "Splitter": {"cost": {"IronPlate": 2, "Cable": 2}, "power_mw": 0.0},
    "Merger": {"cost": {"IronPlate": 2, "IronRod": 2}, "power_mw": 0.0},
    "Foundation": {"cost": {"Concrete": 5}, "power_mw": 0.0},
}

MILESTONES: list[dict[str, Any]] = [
    {
        "name": "HUB Upgrade 1",
        "tier": 0,
        "costs": {"IronRod": 10},
        "unlock_recipes": ["Wire", "Cable"],
        "unlock_buildables": ["Smelter", "PowerPoleMk1", "ConveyorBeltMk1"],
    },
    {
        "name": "HUB Upgrade 2",
        "tier": 0,
        "costs": {"IronRod": 20, "IronPlate": 10},
        "unlock_recipes": ["Concrete", "Screw"],
        "unlock_buildables": ["Constructor"],
    },
    {
        "name": "HUB Upgrade 3",
        "tier": 0,
        "costs": {"IronPlate": 20, "IronRod": 20, "Wire": 20},
        "unlock_recipes": [],
        "unlock_buildables": ["BiomassBurner", "MinerMk1", "StorageContainer"],
    },
    {
        "name": "Tier 1 - Base Building",
        "tier": 1,
        "costs": {"Concrete": 50, "IronPlate": 50, "IronRod": 50},
        "unlock_recipes": [],
        "unlock_buildables": ["Foundation"],
    },
    {
        "name": "Tier 1 - Logistics",
        "tier": 1,
        "costs": {"IronPlate": 60, "IronRod": 60, "Wire": 80},
        "unlock_recipes": [],
        "unlock_buildables": ["Splitter", "Merger"],
    },
]

PURITY_RATE_PER_MIN = {"impure": 30.0, "normal": 60.0, "pure": 120.0}


@dataclass
class Building:
    id: str
    type: str
    position: dict[str, float]
    yaw: float = 0.0
    recipe: str | None = None
    clock_speed: float = 1.0
    node_id: str | None = None
    input_buffer: dict[str, int] = field(default_factory=dict)
    output_buffer: dict[str, int] = field(default_factory=dict)
    progress: float = 0.0
    powered: bool = False

    def to_dict(self) -> dict[str, Any]:
        return {
            "id": self.id,
            "type": self.type,
            "position": self.position,
            "yaw": self.yaw,
            "recipe": self.recipe,
            "clock_speed": self.clock_speed,
            "node_id": self.node_id,
            "powered": self.powered,
            "input_buffer": dict(self.input_buffer),
            "output_buffer": dict(self.output_buffer),
        }


class SatisfactorySimulator:
    """In-memory deterministic Satisfactory simulator for Tier 0-1."""

    def __init__(self) -> None:
        self._lock = threading.Lock()
        self.reset()

    def reset(self) -> None:
        with self._lock:
            self.game_time_seconds: float = 0.0
            self.pioneer_position: dict[str, float] = {"x": 0.0, "y": 0.0, "z": 0.0}
            self.camera_state: dict[str, Any] = {
                "target": {"x": 0.0, "y": 0.0, "z": 200.0},
                "yaw": 0.0,
                "pitch": -20.0,
            }
            self.inventory: dict[str, int] = {
                "IronOre": 10,
                "IronPlate": 20,
                "IronRod": 10,
                "Wire": 30,
                "Cable": 15,
                "Concrete": 15,
                "Biomass": 100,
            }
            self.current_tier: int = 0
            self.completed_milestones: list[str] = []
            self.active_milestone: str | None = None
            self.active_milestone_paid: dict[str, int] = {}
            self.unlocked_recipes: list[str] = ["IronIngot", "CopperIngot", "IronPlate", "IronRod"]
            self.unlocked_buildables: list[str] = ["HUB", "PowerPoleMk1", "ConveyorBeltMk1"]

            self.resource_nodes: dict[str, dict[str, Any]] = {
                "node_iron_1": {
                    "id": "node_iron_1",
                    "resource": "IronOre",
                    "purity": "normal",
                    "position": {"x": 800.0, "y": 0.0, "z": 0.0},
                    "occupied": False,
                },
                "node_iron_2": {
                    "id": "node_iron_2",
                    "resource": "IronOre",
                    "purity": "pure",
                    "position": {"x": 800.0, "y": 600.0, "z": 0.0},
                    "occupied": False,
                },
                "node_copper_1": {
                    "id": "node_copper_1",
                    "resource": "CopperOre",
                    "purity": "normal",
                    "position": {"x": -900.0, "y": 400.0, "z": 0.0},
                    "occupied": False,
                },
                "node_limestone_1": {
                    "id": "node_limestone_1",
                    "resource": "Limestone",
                    "purity": "normal",
                    "position": {"x": 200.0, "y": -1000.0, "z": 0.0},
                    "occupied": False,
                },
            }

            self._next_building_id = 1
            self._next_belt_id = 1
            self._next_wire_id = 1

            hub = Building(
                id="b_0",
                type="HUB",
                position={"x": 0.0, "y": 0.0, "z": 0.0},
                input_buffer={"Biomass": 50},
                powered=True,
            )
            self.buildings: dict[str, Building] = {"b_0": hub}
            self.belts: list[dict[str, Any]] = []
            self.wires: list[dict[str, Any]] = []
            self.chat_messages: list[dict[str, Any]] = []
            self.capacity_mw: float = 20.0
            self.consumption_mw: float = 0.0
            self.fuse_tripped: bool = False
            self._recompute_power()

    def _milestone_by_name(self, name: str) -> dict[str, Any] | None:
        for m in MILESTONES:
            if m["name"] == name:
                return m
        return None

    def _available_milestones(self) -> list[dict[str, Any]]:
        tier0_done = all(
            m["name"] in self.completed_milestones for m in MILESTONES if m["tier"] == 0
        )
        out = []
        for m in MILESTONES:
            if m["name"] in self.completed_milestones:
                continue
            if m["tier"] == 0:
                out.append({"name": m["name"], "tier": m["tier"], "costs": m["costs"]})
                break  # HUB upgrades unlock sequentially
            if m["tier"] == 1 and tier0_done:
                out.append({"name": m["name"], "tier": m["tier"], "costs": m["costs"]})
        return out

    def _has_items(self, req: dict[str, int]) -> tuple[bool, str]:
        for item, qty in req.items():
            if self.inventory.get(item, 0) < qty:
                return False, f"Missing {item}: need {qty}, have {self.inventory.get(item, 0)}"
        return True, ""

    def _deduct_items(self, req: dict[str, int]) -> None:
        for item, qty in req.items():
            self.inventory[item] = self.inventory.get(item, 0) - qty
            if self.inventory[item] <= 0:
                self.inventory.pop(item, None)

    def _add_items(self, target: dict[str, int], items: dict[str, int]) -> None:
        for item, qty in items.items():
            if qty > 0:
                target[item] = target.get(item, 0) + qty

    def _recompute_power(self) -> None:
        adj: dict[str, set[str]] = {bid: set() for bid in self.buildings}
        for w in self.wires:
            a, b = w["from_building"], w["to_building"]
            if a in adj and b in adj:
                adj[a].add(b)
                adj[b].add(a)

        visited: set[str] = set()
        total_cap = 0.0
        total_cons = 0.0
        any_tripped = False

        for bid in self.buildings:
            if bid in visited:
                continue
            comp: list[str] = []
            stack = [bid]
            while stack:
                cur = stack.pop()
                if cur in visited:
                    continue
                visited.add(cur)
                comp.append(cur)
                stack.extend(adj[cur] - visited)

            cap = 0.0
            cons = 0.0
            for cid in comp:
                b = self.buildings[cid]
                mw = BUILDABLES[b.type]["power_mw"]
                if mw < 0:
                    has_fuel = b.input_buffer.get("Biomass", 0) > 0
                    if has_fuel:
                        cap += -mw
                elif mw > 0:
                    cons += mw * (b.clock_speed ** 1.321928)

            tripped = cons > cap + 1e-6
            if tripped:
                any_tripped = True
            for cid in comp:
                b = self.buildings[cid]
                mw = BUILDABLES[b.type]["power_mw"]
                b.powered = (not tripped) and (cap > 0 or mw == 0)

            total_cap += cap
            total_cons += cons

        self.capacity_mw = round(total_cap, 2)
        self.consumption_mw = round(total_cons, 2)
        self.fuse_tripped = any_tripped

    def _simulate_seconds(self, seconds: float) -> None:
        if seconds <= 0:
            return
        self._recompute_power()
        steps = max(1, int(math.ceil(seconds / 2.0)))
        dt = seconds / steps

        for _ in range(steps):
            self.game_time_seconds = round(self.game_time_seconds + dt, 2)
            # 1. Miners extract ore
            for b in self.buildings.values():
                if b.type == "MinerMk1" and b.powered and b.node_id:
                    node = self.resource_nodes[b.node_id]
                    rate_per_sec = (PURITY_RATE_PER_MIN[node["purity"]] / 60.0) * b.clock_speed
                    b.progress += rate_per_sec * dt
                    produced = int(b.progress)
                    if produced > 0:
                        b.progress -= produced
                        self._add_items(b.output_buffer, {node["resource"]: produced})

            # 2. Belts transfer items (Mk1 = 60/min = 1/sec)
            for belt in self.belts:
                src = self.buildings.get(belt["from_building"])
                dst = self.buildings.get(belt["to_building"])
                if not src or not dst:
                    continue
                cap = max(1, int(dt * belt.get("mark", 1)))
                for item, qty in list(src.output_buffer.items()):
                    if qty <= 0 or cap <= 0:
                        continue
                    moved = min(qty, cap)
                    src.output_buffer[item] -= moved
                    if src.output_buffer[item] <= 0:
                        src.output_buffer.pop(item, None)
                    # Storage containers pass items straight through to output_buffer too
                    target_buf = dst.output_buffer if dst.type == "StorageContainer" else dst.input_buffer
                    self._add_items(target_buf, {item: moved})
                    cap -= moved

            # 3. Production machines craft
            for b in self.buildings.values():
                if b.type not in ("Smelter", "Constructor") or not b.powered or not b.recipe:
                    continue
                rec = RECIPES.get(b.recipe)
                if not rec or rec["machine"] != b.type:
                    continue
                cycle_time = rec["duration"] / b.clock_speed
                b.progress += dt
                while b.progress >= cycle_time:
                    can_craft = all(
                        b.input_buffer.get(k, 0) >= v for k, v in rec["inputs"].items()
                    )
                    if not can_craft:
                        b.progress = min(b.progress, cycle_time)
                        break
                    for k, v in rec["inputs"].items():
                        b.input_buffer[k] -= v
                        if b.input_buffer[k] <= 0:
                            b.input_buffer.pop(k, None)
                    self._add_items(b.output_buffer, rec["outputs"])
                    b.progress -= cycle_time

    def get_state(self) -> dict[str, Any]:
        with self._lock:
            self._recompute_power()
            active_costs: dict[str, int] = {}
            if self.active_milestone:
                m = self._milestone_by_name(self.active_milestone)
                if m:
                    active_costs = dict(m["costs"])
            return {
                "mode": "mock",
                "net_mode": "standalone",
                "creature_hostility": "passive",
                "game_time_seconds": self.game_time_seconds,
                "pioneer": {
                    "position": dict(self.pioneer_position),
                    "inventory": dict(self.inventory),
                },
                "progression": {
                    "current_tier": self.current_tier,
                    "active_milestone": self.active_milestone,
                    "active_milestone_costs": active_costs,
                    "active_milestone_paid": dict(self.active_milestone_paid),
                    "completed_milestones": list(self.completed_milestones),
                    "available_milestones": self._available_milestones(),
                    "unlocked_recipes": list(self.unlocked_recipes),
                    "unlocked_buildables": list(self.unlocked_buildables),
                },
                "power": {
                    "capacity_mw": self.capacity_mw,
                    "consumption_mw": self.consumption_mw,
                    "fuse_tripped": self.fuse_tripped,
                },
                "resource_nodes": list(self.resource_nodes.values()),
                "buildings": [b.to_dict() for b in self.buildings.values()],
                "belts": list(self.belts),
                "wires": list(self.wires),
                "chat_messages": list(self.chat_messages[-15:]),
            }

    def mine(self, payload: dict[str, Any]) -> tuple[int, dict[str, Any]]:
        with self._lock:
            node_id = payload.get("node_id")
            amount = int(payload.get("amount", 10))
            if node_id not in self.resource_nodes:
                return 400, {"ok": False, "error": f"Unknown resource node: {node_id}"}
            if amount <= 0 or amount > 100:
                return 400, {"ok": False, "error": "amount must be between 1 and 100"}
            node = self.resource_nodes[node_id]
            self.pioneer_position = dict(node["position"])
            self._simulate_seconds(amount * 0.6)
            self._add_items(self.inventory, {node["resource"]: amount})
            return 200, {
                "ok": True,
                "message": f"Mined {amount} {node['resource']} from {node_id}",
                "data": {"item": node["resource"], "amount": amount},
            }

    def craft(self, payload: dict[str, Any]) -> tuple[int, dict[str, Any]]:
        with self._lock:
            recipe_name = payload.get("recipe")
            count = int(payload.get("count", 1))
            if recipe_name not in self.unlocked_recipes or recipe_name not in RECIPES:
                return 400, {"ok": False, "error": f"Recipe not unlocked or unknown: {recipe_name}"}
            if count <= 0 or count > 200:
                return 400, {"ok": False, "error": "count must be between 1 and 200"}
            rec = RECIPES[recipe_name]
            total_in = {k: v * count for k, v in rec["inputs"].items()}
            ok, err = self._has_items(total_in)
            if not ok:
                return 409, {"ok": False, "error": err}
            self._deduct_items(total_in)
            total_out = {k: v * count for k, v in rec["outputs"].items()}
            self._simulate_seconds(count * 0.75)
            self._add_items(self.inventory, total_out)
            return 200, {
                "ok": True,
                "message": f"Hand-crafted {count}x {recipe_name}",
                "data": {"produced": total_out},
            }

    def build(self, payload: dict[str, Any]) -> tuple[int, dict[str, Any]]:
        with self._lock:
            btype = payload.get("type")
            if btype not in BUILDABLES:
                return 400, {"ok": False, "error": f"Unknown buildable: {btype}"}
            if btype not in self.unlocked_buildables:
                return 409, {"ok": False, "error": f"Buildable not unlocked yet: {btype}"}
            node_id = payload.get("node_id")
            if btype == "MinerMk1":
                if node_id not in self.resource_nodes:
                    return 400, {"ok": False, "error": "MinerMk1 requires a valid node_id"}
                if self.resource_nodes[node_id]["occupied"]:
                    return 409, {"ok": False, "error": f"Node {node_id} already has a miner"}

            cost = BUILDABLES[btype]["cost"]
            ok, err = self._has_items(cost)
            if not ok:
                return 409, {"ok": False, "error": err}
            self._deduct_items(cost)

            pos = payload.get("position") or {"x": 0.0, "y": 0.0, "z": 0.0}
            if btype == "MinerMk1" and node_id:
                pos = dict(self.resource_nodes[node_id]["position"])
                self.resource_nodes[node_id]["occupied"] = True

            bid = f"b_{self._next_building_id}"
            self._next_building_id += 1
            building = Building(
                id=bid,
                type=btype,
                position={"x": float(pos["x"]), "y": float(pos["y"]), "z": float(pos["z"])},
                yaw=float(payload.get("yaw", 0.0)),
                node_id=node_id,
            )
            self.buildings[bid] = building
            self.pioneer_position = dict(building.position)
            self._simulate_seconds(2.0)
            self._recompute_power()
            return 200, {
                "ok": True,
                "message": f"Built {btype} ({bid})",
                "data": {"building": building.to_dict()},
            }

    def configure(self, payload: dict[str, Any]) -> tuple[int, dict[str, Any]]:
        with self._lock:
            bid = payload.get("building_id")
            b = self.buildings.get(bid)
            if not b:
                return 400, {"ok": False, "error": f"Unknown building_id: {bid}"}

            if "recipe" in payload and payload["recipe"] is not None:
                rec_name = payload["recipe"]
                if rec_name not in self.unlocked_recipes or rec_name not in RECIPES:
                    return 400, {"ok": False, "error": f"Recipe not unlocked: {rec_name}"}
                if RECIPES[rec_name]["machine"] != b.type:
                    return 400, {
                        "ok": False,
                        "error": f"{rec_name} requires {RECIPES[rec_name]['machine']}, not {b.type}",
                    }
                b.recipe = rec_name

            if "clock_speed" in payload and payload["clock_speed"] is not None:
                cs = float(payload["clock_speed"])
                if cs < 0.01 or cs > 2.5:
                    return 400, {"ok": False, "error": "clock_speed must be between 0.01 and 2.5"}
                b.clock_speed = cs

            if "insert_items" in payload and payload["insert_items"]:
                req = {k: int(v) for k, v in payload["insert_items"].items()}
                ok, err = self._has_items(req)
                if not ok:
                    return 409, {"ok": False, "error": err}
                self._deduct_items(req)
                self._add_items(b.input_buffer, req)

            collected: dict[str, int] = {}
            if payload.get("collect_output"):
                collected = dict(b.output_buffer)
                self._add_items(self.inventory, collected)
                b.output_buffer.clear()

            self._recompute_power()
            return 200, {
                "ok": True,
                "message": f"Configured {bid}",
                "data": {"building": b.to_dict(), "collected": collected},
            }

    def connect_belt(self, payload: dict[str, Any]) -> tuple[int, dict[str, Any]]:
        with self._lock:
            src = payload.get("from_building")
            dst = payload.get("to_building")
            if src not in self.buildings or dst not in self.buildings or src == dst:
                return 400, {"ok": False, "error": "Invalid from_building or to_building"}
            ok, err = self._has_items({"IronPlate": 2})
            if not ok:
                return 409, {"ok": False, "error": err}
            self._deduct_items({"IronPlate": 2})
            belt_id = f"belt_{self._next_belt_id}"
            self._next_belt_id += 1
            belt = {"id": belt_id, "from_building": src, "to_building": dst, "mark": int(payload.get("mark", 1))}
            self.belts.append(belt)
            self._simulate_seconds(1.5)
            return 200, {"ok": True, "message": f"Connected belt {src} -> {dst}", "data": belt}

    def connect_wire(self, payload: dict[str, Any]) -> tuple[int, dict[str, Any]]:
        with self._lock:
            src = payload.get("from_building")
            dst = payload.get("to_building")
            if src not in self.buildings or dst not in self.buildings or src == dst:
                return 400, {"ok": False, "error": "Invalid from_building or to_building"}
            ok, err = self._has_items({"Cable": 1})
            if not ok:
                return 409, {"ok": False, "error": err}
            self._deduct_items({"Cable": 1})
            wire_id = f"wire_{self._next_wire_id}"
            self._next_wire_id += 1
            wire = {"id": wire_id, "from_building": src, "to_building": dst}
            self.wires.append(wire)
            self._recompute_power()
            self._simulate_seconds(1.0)
            return 200, {"ok": True, "message": f"Connected wire {src} <-> {dst}", "data": wire}

    def milestone_select(self, payload: dict[str, Any]) -> tuple[int, dict[str, Any]]:
        with self._lock:
            name = payload.get("name")
            avail = {m["name"] for m in self._available_milestones()}
            if name not in avail:
                return 400, {"ok": False, "error": f"Milestone not available: {name}"}
            self.active_milestone = name
            self.active_milestone_paid = {}
            return 200, {"ok": True, "message": f"Selected milestone {name}", "data": {"name": name}}

    def milestone_pay(self, payload: dict[str, Any]) -> tuple[int, dict[str, Any]]:
        with self._lock:
            if not self.active_milestone:
                return 409, {"ok": False, "error": "No active milestone selected"}
            m = self._milestone_by_name(self.active_milestone)
            assert m is not None
            items = payload.get("items") or {}
            to_pay: dict[str, int] = {}
            for item, qty in items.items():
                qty = int(qty)
                if item not in m["costs"] or qty <= 0:
                    continue
                remaining = m["costs"][item] - self.active_milestone_paid.get(item, 0)
                actual = min(qty, remaining)
                if actual > 0:
                    to_pay[item] = actual
            if not to_pay:
                return 400, {"ok": False, "error": "No valid remaining milestone items in payload"}
            ok, err = self._has_items(to_pay)
            if not ok:
                return 409, {"ok": False, "error": err}
            self._deduct_items(to_pay)
            self._add_items(self.active_milestone_paid, to_pay)
            return 200, {
                "ok": True,
                "message": f"Deposited {to_pay} into {self.active_milestone}",
                "data": {"paid": dict(self.active_milestone_paid), "costs": dict(m["costs"])},
            }

    def milestone_launch(self) -> tuple[int, dict[str, Any]]:
        with self._lock:
            if not self.active_milestone:
                return 409, {"ok": False, "error": "No active milestone selected"}
            m = self._milestone_by_name(self.active_milestone)
            assert m is not None
            for item, need in m["costs"].items():
                if self.active_milestone_paid.get(item, 0) < need:
                    return 409, {
                        "ok": False,
                        "error": f"Milestone incomplete: {item} {self.active_milestone_paid.get(item, 0)}/{need}",
                    }
            completed = self.active_milestone
            self.completed_milestones.append(completed)
            for r in m["unlock_recipes"]:
                if r not in self.unlocked_recipes:
                    self.unlocked_recipes.append(r)
            for b in m["unlock_buildables"]:
                if b not in self.unlocked_buildables:
                    self.unlocked_buildables.append(b)
            if all(ms["name"] in self.completed_milestones for ms in MILESTONES if ms["tier"] == 0):
                self.current_tier = max(self.current_tier, 1)
            self.active_milestone = None
            self.active_milestone_paid = {}
            self._simulate_seconds(3.0)
            return 200, {
                "ok": True,
                "message": f"Completed milestone: {completed}",
                "data": {"completed_milestone": completed, "current_tier": self.current_tier},
            }

    def wait(self, payload: dict[str, Any]) -> tuple[int, dict[str, Any]]:
        with self._lock:
            secs = float(payload.get("seconds", 10.0))
            if secs <= 0 or secs > 600:
                return 400, {"ok": False, "error": "seconds must be between 0 and 600"}
            self._simulate_seconds(secs)
            return 200, {
                "ok": True,
                "message": f"Advanced simulation by {secs}s",
                "data": {"game_time_seconds": self.game_time_seconds},
            }

    def camera(self, payload: dict[str, Any]) -> tuple[int, dict[str, Any]]:
        with self._lock:
            self.camera_state.update(payload)
            return 200, {"ok": True, "message": "Camera updated", "data": dict(self.camera_state)}

    def chat(self, payload: dict[str, Any]) -> tuple[int, dict[str, Any]]:
        with self._lock:
            message = str(payload.get("message", "")).strip()
            if not message:
                return 400, {"ok": False, "error": "Missing non-empty 'message' field"}
            sender = str(payload.get("sender") or "AI")
            entry = {
                "sender": sender,
                "text": message,
                "timestamp": self.game_time_seconds,
            }
            self.chat_messages.append(entry)
            return 200, {"ok": True, "message": f"Sent chat message as {sender}", "data": entry}


def create_server(host: str = "127.0.0.1", port: int = 8090) -> tuple[ThreadingHTTPServer, SatisfactorySimulator]:
    sim = SatisfactorySimulator()

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, format: str, *args: Any) -> None:
            return

        def _send_json(self, code: int, body: dict[str, Any]) -> None:
            raw = json.dumps(body).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def _read_json(self) -> dict[str, Any]:
            length = int(self.headers.get("Content-Length", "0"))
            if length == 0:
                return {}
            return json.loads(self.rfile.read(length).decode("utf-8"))

        def do_GET(self) -> None:
            if self.path == "/health":
                self._send_json(200, {"ok": True, "mode": "mock"})
            elif self.path == "/state":
                self._send_json(200, sim.get_state())
            else:
                self._send_json(404, {"ok": False, "error": f"Unknown route: {self.path}"})

        def do_POST(self) -> None:
            try:
                payload = self._read_json()
            except json.JSONDecodeError as exc:
                self._send_json(400, {"ok": False, "error": f"Invalid JSON: {exc}"})
                return

            routes = {
                "/mine": lambda: sim.mine(payload),
                "/craft": lambda: sim.craft(payload),
                "/build": lambda: sim.build(payload),
                "/configure": lambda: sim.configure(payload),
                "/connect/belt": lambda: sim.connect_belt(payload),
                "/connect/wire": lambda: sim.connect_wire(payload),
                "/milestone/select": lambda: sim.milestone_select(payload),
                "/milestone/pay": lambda: sim.milestone_pay(payload),
                "/milestone/launch": lambda: sim.milestone_launch(),
                "/wait": lambda: sim.wait(payload),
                "/camera": lambda: sim.camera(payload),
                "/chat": lambda: sim.chat(payload),
                "/reset": lambda: (sim.reset(), (200, {"ok": True, "message": "World reset"}))[1],
            }
            fn = routes.get(self.path)
            if not fn:
                self._send_json(404, {"ok": False, "error": f"Unknown route: {self.path}"})
                return
            code, resp = fn()
            self._send_json(code, resp)

    server = ThreadingHTTPServer((host, port), Handler)
    return server, sim


def main() -> None:
    parser = argparse.ArgumentParser(description="Run SatisfactoryAI mock server")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8090)
    args = parser.parse_args()
    server, _ = create_server(args.host, args.port)
    print(f"[mock_server] Listening on http://{args.host}:{args.port}")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()


if __name__ == "__main__":
    main()
