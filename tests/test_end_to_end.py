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

