"""Stdio Model Context Protocol (MCP) server for SatisfactoryAI.

Allows Antigravity (or any MCP-compatible client) to play Satisfactory directly
against the live SML mod (or mock_server) on http://127.0.0.1:8090 while updating
the OBS overlay on http://127.0.0.1:8091.
"""

from __future__ import annotations

import json
import os
import sys
import urllib.request
from typing import Any

from agent.client import SatisfactoryClient
from agent.llm import _compact_world_state

SERVER_INFO = {"name": "satisfactory-ai", "version": "0.2.0"}
PROTOCOL_VERSION = "2024-11-05"

TOOLS: list[dict[str, Any]] = [
    {
        "name": "get_world_state",
        "description": (
            "Read the live Satisfactory world snapshot: observers, AI inventory, active & available "
            "milestones, unlocked recipes/buildables, power grid, nearest resource nodes, placed buildings, "
            "and recent in-game chat_messages."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {
                "full": {
                    "type": "boolean",
                    "description": "If true, return all resource nodes instead of the compact nearest-15 summary.",
                    "default": False,
                }
            },
        },
    },
    {
        "name": "mine",
        "description": "Hand-mine ore from a resource node (e.g. BP_ResourceNode* or BP_ResourceDeposit*).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "node_id": {"type": "string", "description": "Exact node ID from resource_nodes"},
                "amount": {"type": "integer", "description": "Amount to mine (1-100)", "default": 50},
            },
            "required": ["node_id"],
        },
    },
    {
        "name": "craft",
        "description": "Craft an unlocked recipe (e.g. IngotIron, IngotCopper, IronPlate, IronRod, Wire, Cable, Concrete, PortableMiner).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "recipe": {"type": "string", "description": "Exact recipe name from unlocked_recipes"},
                "count": {"type": "integer", "description": "Number of craft batches (1-200)", "default": 10},
            },
            "required": ["recipe"],
        },
    },
    {
        "name": "build",
        "description": (
            "Place a physical building in the 3D world (e.g. SmelterBasicMk1, ConstructorMk1, MinerMk1, "
            "PowerPoleMk1, StorageContainerMk1, TradingPost). Automatically snaps ground buildings to terrain "
            "and MinerMk1 to a BP_ResourceNode*."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {
                "type": {"type": "string", "description": "Exact buildable name from unlocked_buildables"},
                "position": {
                    "type": "object",
                    "properties": {
                        "x": {"type": "number"},
                        "y": {"type": "number"},
                        "z": {"type": "number"},
                    },
                },
                "yaw": {"type": "number", "default": 0.0},
                "node_id": {"type": "string", "description": "Required BP_ResourceNode* ID when building MinerMk1"},
            },
            "required": ["type"],
        },
    },
    {
        "name": "configure",
        "description": "Configure a placed building's recipe, clock speed, or collect its output buffer into AI inventory.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "building_id": {"type": "string"},
                "recipe": {"type": "string"},
                "clock_speed": {"type": "number"},
                "collect_output": {"type": "boolean", "default": False},
            },
            "required": ["building_id"],
        },
    },
    {
        "name": "connect_belt",
        "description": "Connect a conveyor belt from one building's free output port to another building's free input port.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "from_building": {"type": "string"},
                "to_building": {"type": "string"},
                "mark": {"type": "integer", "default": 1},
            },
            "required": ["from_building", "to_building"],
        },
    },
    {
        "name": "connect_wire",
        "description": "Connect a power line between two buildings or power poles.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "from_building": {"type": "string"},
                "to_building": {"type": "string"},
            },
            "required": ["from_building", "to_building"],
        },
    },
    {
        "name": "milestone_select",
        "description": "Select an available HUB milestone (e.g. 'Base Building', 'Logistics', 'Field Research').",
        "inputSchema": {
            "type": "object",
            "properties": {"name": {"type": "string"}},
            "required": ["name"],
        },
    },
    {
        "name": "milestone_pay",
        "description": "Deposit items from AI inventory into the active milestone.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "items": {
                    "type": "object",
                    "description": "Map of exact item name -> quantity (e.g. {'IronPlate': 50})",
                }
            },
            "required": ["items"],
        },
    },
    {
        "name": "milestone_launch",
        "description": "Launch the HUB pod to complete the active milestone once all costs are paid.",
        "inputSchema": {"type": "object", "properties": {}},
    },
    {
        "name": "chat",
        "description": "Broadcast a message into Satisfactory's in-game multiplayer chat box.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "message": {"type": "string"},
                "sender": {"type": "string", "default": "AI"},
            },
            "required": ["message"],
        },
    },
    {
        "name": "camera",
        "description": "Move the AI anchor position (or an opted-in director cam if observer_name is provided).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "target": {
                    "type": "object",
                    "properties": {
                        "x": {"type": "number"},
                        "y": {"type": "number"},
                        "z": {"type": "number"},
                    },
                    "required": ["x", "y", "z"],
                },
                "yaw": {"type": "number", "default": 0.0},
                "pitch": {"type": "number", "default": -20.0},
                "observer_name": {"type": "string"},
            },
            "required": ["target"],
        },
    },
]


class SatisfactoryMCPServer:
    def __init__(self, server_url: str, overlay_url: str | None = None) -> None:
        self.client = SatisfactoryClient(server_url)
        self.overlay_url = overlay_url
        self.step = 0

    def _push_overlay(self, action: str, args: dict[str, Any], result: dict[str, Any]) -> None:
        if not self.overlay_url:
            return
        try:
            state = self.client.get_state()
            if not isinstance(state, dict) or "progression" not in state:
                return
            payload = {
                "step": self.step,
                "provider": "antigravity/mcp",
                "tier": state["progression"].get("current_tier", 0),
                "active_milestone": state["progression"].get("active_milestone") or "None",
                "completed_count": len(state["progression"].get("completed_milestones", [])),
                "completed_milestones": state["progression"].get("completed_milestones", []),
                "game_time_seconds": state.get("game_time_seconds", 0.0),
                "power": state.get("power", {}),
                "building_count": len(state.get("buildings", [])),
                "thought": f"MCP tool call: {action}",
                "last_action": f"{action}({args})",
                "last_ok": result.get("ok", True),
            }
            req = urllib.request.Request(
                f"{self.overlay_url.rstrip('/')}/update",
                data=json.dumps(payload).encode("utf-8"),
                headers={"Content-Type": "application/json"},
                method="POST",
            )
            urllib.request.urlopen(req, timeout=1.0).close()
        except Exception:
            pass

    def handle_request(self, req: dict[str, Any]) -> dict[str, Any] | None:
        method = req.get("method")
        req_id = req.get("id")
        params = req.get("params") or {}

        if method == "notifications/initialized":
            return None

        if method == "initialize":
            return {
                "jsonrpc": "2.0",
                "id": req_id,
                "result": {
                    "protocolVersion": PROTOCOL_VERSION,
                    "capabilities": {"tools": {}},
                    "serverInfo": SERVER_INFO,
                },
            }

        if method == "ping":
            return {"jsonrpc": "2.0", "id": req_id, "result": {}}

        if method == "tools/list":
            return {"jsonrpc": "2.0", "id": req_id, "result": {"tools": TOOLS}}

        if method == "tools/call":
            name = params.get("name", "")
            args = params.get("arguments") or {}
            if name == "get_world_state":
                raw = self.client.get_state()
                out = raw if args.get("full") else (_compact_world_state(raw) if "progression" in raw else raw)
                is_err = not raw.get("ok", True) if "ok" in raw else False
            else:
                self.step += 1
                out = self.client.execute(name, args)
                is_err = not out.get("ok", False)
                self._push_overlay(name, args, out)

            return {
                "jsonrpc": "2.0",
                "id": req_id,
                "result": {
                    "content": [{"type": "text", "text": json.dumps(out, indent=2)}],
                    "isError": is_err,
                },
            }

        return {
            "jsonrpc": "2.0",
            "id": req_id,
            "error": {"code": -32601, "message": f"Method not found: {method}"},
        }


def main() -> None:
    server_url = os.environ.get("SATISFACTORY_SERVER_URL", "http://127.0.0.1:8090")
    overlay_url = os.environ.get("SATISFACTORY_OVERLAY_URL", "http://127.0.0.1:8091")
    mcp = SatisfactoryMCPServer(server_url=server_url, overlay_url=overlay_url)

    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            req = json.loads(line)
        except json.JSONDecodeError:
            continue
        resp = mcp.handle_request(req)
        if resp is not None:
            sys.stdout.write(json.dumps(resp) + "\n")
            sys.stdout.flush()


if __name__ == "__main__":
    main()
