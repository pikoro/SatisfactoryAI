"""End-to-end verification of mock server, agent runner, telemetry, and OBS overlay."""

from __future__ import annotations

import json
import threading
import urllib.request
from pathlib import Path

from agent.client import SatisfactoryClient
from agent.llm import ScriptedBaselineProvider
from agent.runner import run_agent
from mock_server.server import create_server
from recorder.overlay_server import create_overlay_server


def _start_bg(server) -> threading.Thread:
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    return thread


def test_agent_completes_tier0_and_updates_overlay(tmp_path: Path) -> None:
    game_srv, _ = create_server("127.0.0.1", 0)
    overlay_srv, overlay_state = create_overlay_server("127.0.0.1", 0)
    _start_bg(game_srv)
    _start_bg(overlay_srv)

    try:
        game_port = game_srv.server_address[1]
        overlay_port = overlay_srv.server_address[1]
        client = SatisfactoryClient(f"http://127.0.0.1:{game_port}")
        provider = ScriptedBaselineProvider()

        run_dir = tmp_path / "run_001"
        summary = run_agent(
            client=client,
            provider=provider,
            run_dir=run_dir,
            max_steps=80,
            target_milestones=3,
            overlay_url=f"http://127.0.0.1:{overlay_port}",
            model_label="heuristic-test",
        )

        # Agent should complete all 3 HUB Upgrades and reach Tier 1
        assert summary["final_tier"] == 1
        assert len(summary["completed_milestones"]) == 3
        names = [m["name"] for m in summary["completed_milestones"]]
        assert names == ["HUB Upgrade 1", "HUB Upgrade 2", "HUB Upgrade 3"]
        assert summary["failed_actions"] == 0

        # Telemetry artifacts exist and are well-formed
        assert (run_dir / "events.jsonl").exists()
        assert (run_dir / "summary.json").exists()
        chapters = (run_dir / "chapters.txt").read_text(encoding="utf-8")
        assert "Unlocked: HUB Upgrade 1" in chapters
        assert "Unlocked: HUB Upgrade 3" in chapters

        # Overlay received live updates and serves HTML
        assert overlay_state["tier"] == 1
        with urllib.request.urlopen(f"http://127.0.0.1:{overlay_port}/overlay") as resp:
            html = resp.read().decode("utf-8")
            assert "SatisfactoryAI Overlay" in html
    finally:
        game_srv.shutdown()
        game_srv.server_close()
        overlay_srv.shutdown()
        overlay_srv.server_close()


def test_automated_factory_chain_in_mock_server() -> None:
    game_srv, sim = create_server("127.0.0.1", 0)
    _start_bg(game_srv)
    try:
        client = SatisfactoryClient(f"http://127.0.0.1:{game_srv.server_address[1]}")

        # Unlock up to MinerMk1 & Smelter & Constructor quickly via simulator state
        sim.unlocked_buildables.extend(["Smelter", "Constructor", "MinerMk1", "StorageContainer"])
        sim.inventory.update({"IronPlate": 50, "IronRod": 50, "Wire": 50, "Cable": 50, "Concrete": 50})

        miner = client.execute("build", {"type": "MinerMk1", "node_id": "node_iron_1"})
        assert miner["ok"]
        miner_id = miner["data"]["building"]["id"]

        smelter = client.execute("build", {"type": "Smelter", "position": {"x": 1200, "y": 0, "z": 0}})
        assert smelter["ok"]
        smelter_id = smelter["data"]["building"]["id"]

        assert client.execute("configure", {"building_id": smelter_id, "recipe": "IronIngot"})["ok"]
        assert client.execute("connect_belt", {"from_building": miner_id, "to_building": smelter_id})["ok"]
        assert client.execute("connect_wire", {"from_building": "b_0", "to_building": miner_id})["ok"]
        assert client.execute("connect_wire", {"from_building": "b_0", "to_building": smelter_id})["ok"]

        assert client.execute("wait", {"seconds": 30.0})["ok"]
        collected = client.execute("configure", {"building_id": smelter_id, "collect_output": True})
        assert collected["ok"]
        assert collected["data"]["collected"].get("IronIngot", 0) >= 10

        state = client.get_state()
        assert state["creature_hostility"] == "passive"
        assert not state["power"]["fuse_tripped"]
        assert state["power"]["consumption_mw"] == 9.0

        # Verify two-way chat endpoint
        chat_resp = client.execute("chat", {"sender": "AI", "message": "Hello pioneers!"})
        assert chat_resp["ok"]
        chat_state = client.get_state()
        assert chat_state["chat_messages"][-1]["sender"] == "AI"
        assert chat_state["chat_messages"][-1]["text"] == "Hello pioneers!"
    finally:
        game_srv.shutdown()
        game_srv.server_close()


def test_cpp_mod_registers_all_agent_routes() -> None:
    from agent.client import ACTION_ROUTES

    cpp_path = Path(__file__).resolve().parents[1] / "mod/SatisfactoryAI/Source/SatisfactoryAI/Private/AIHttpServer.cpp"
    cpp_src = cpp_path.read_text(encoding="utf-8")

    assert 'TEXT("/health")' in cpp_src
    assert 'TEXT("/state")' in cpp_src
    for action, route in ACTION_ROUTES.items():
        if action == "reset":
            continue  # mock-only endpoint
        assert f'TEXT("{route}")' in cpp_src, f"Route {route} for action '{action}' missing in AIHttpServer.cpp"

    bridge_path = Path(__file__).resolve().parents[1] / "mod/SatisfactoryAI/Source/SatisfactoryAI/Private/AIWorldBridge.cpp"
    bridge_src = bridge_path.read_text(encoding="utf-8")
    assert "EPlayerHostilityMode::PHM_Passive" in bridge_src


def test_local_lmstudio_provider_auto_model_and_think_tags() -> None:
    from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
    from agent.llm import build_provider

    class FakeLMStudio(BaseHTTPRequestHandler):
        def log_message(self, format, *args):
            return

        def do_GET(self):
            if self.path == "/v1/models":
                body = json.dumps({"data": [{"id": "qwen3-14b-instruct"}]}).encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

        def do_POST(self):
            length = int(self.headers.get("Content-Length", "0"))
            req_body = json.loads(self.rfile.read(length).decode("utf-8"))
            assert req_body["model"] == "qwen3-14b-instruct"
            content = (
                "<think>Let's select Base Building first.</think>\n"
                '```json\n{"thought": "Select Base Building", "action": "milestone_select", "params": {"name": "Base Building"}}\n```'
            )
            resp = json.dumps({"choices": [{"message": {"content": content}}]}).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(resp)))
            self.end_headers()
            self.wfile.write(resp)

    srv = ThreadingHTTPServer(("127.0.0.1", 0), FakeLMStudio)
    _start_bg(srv)
    try:
        port = srv.server_address[1]
        provider = build_provider("lmstudio", "auto", base_url=f"http://127.0.0.1:{port}/v1")
        assert getattr(provider, "model") == "qwen3-14b-instruct"
        decision = provider.decide({"progression": {}, "resource_nodes": []}, [])
        assert decision.action == "milestone_select"
        assert decision.params == {"name": "Base Building"}
    finally:
        srv.shutdown()
        srv.server_close()


def test_mcp_server_protocol_and_chat_tool() -> None:
    from mcp_server.server import SatisfactoryMCPServer

    game_srv, _ = create_server("127.0.0.1", 0)
    _start_bg(game_srv)
    try:
        port = game_srv.server_address[1]
        mcp = SatisfactoryMCPServer(server_url=f"http://127.0.0.1:{port}", overlay_url=None)

        init_resp = mcp.handle_request({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}})
        assert init_resp is not None
        assert init_resp["result"]["serverInfo"]["name"] == "satisfactory-ai"

        tools_resp = mcp.handle_request({"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}})
        tool_names = {t["name"] for t in tools_resp["result"]["tools"]}
        assert {"get_world_state", "build", "mine", "craft", "chat", "milestone_select"}.issubset(tool_names)

        chat_resp = mcp.handle_request(
            {
                "jsonrpc": "2.0",
                "id": 3,
                "method": "tools/call",
                "params": {"name": "chat", "arguments": {"sender": "AI", "message": "Hello via MCP!"}},
            }
        )
        assert not chat_resp["result"]["isError"]

        state_resp = mcp.handle_request(
            {
                "jsonrpc": "2.0",
                "id": 4,
                "method": "tools/call",
                "params": {"name": "get_world_state", "arguments": {}},
            }
        )
        parsed = json.loads(state_resp["result"]["content"][0]["text"])
        assert parsed["chat_messages"][-1]["text"] == "Hello via MCP!"
    finally:
        game_srv.shutdown()
        game_srv.server_close()

