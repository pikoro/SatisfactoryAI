"""Main autonomous agent runner for SatisfactoryAI."""

from __future__ import annotations

import argparse
import json
import time
import urllib.request
from datetime import datetime
from pathlib import Path
from typing import Any

from agent.client import SatisfactoryClient
from agent.llm import LLMProvider, build_provider
from agent.telemetry import TelemetryLogger


def _push_overlay_state(overlay_url: str | None, payload: dict[str, Any]) -> None:
    if not overlay_url:
        return
    try:
        req = urllib.request.Request(
            f"{overlay_url.rstrip('/')}/update",
            data=json.dumps(payload).encode("utf-8"),
            headers={"Content-Type": "application/json"},
            method="POST",
        )
        urllib.request.urlopen(req, timeout=1.0).close()
    except Exception:
        pass


def run_agent(
    client: SatisfactoryClient,
    provider: LLMProvider,
    run_dir: Path,
    max_steps: int = 60,
    target_milestones: int | None = None,
    step_delay: float = 0.0,
    overlay_url: str | None = None,
    model_label: str = "baseline",
) -> dict[str, Any]:
    health = client.health()
    if not health.get("ok"):
        raise RuntimeError(f"Game server not healthy: {health}")

    logger = TelemetryLogger(run_dir=run_dir, provider=provider.name, model=model_label)
    history: list[dict[str, Any]] = []

    # If starting a fresh world with human observers connected, center the AI anchor near the first observer
    init_state = client.get_state()
    if not init_state.get("buildings") and init_state.get("observers"):
        obs_pos = init_state["observers"][0].get("position")
        if obs_pos:
            client.execute("camera", {"target": obs_pos})

    client.execute(
        "chat",
        {"sender": "AI", "message": f"Online ({provider.name}/{model_label})! Type in chat anytime to talk to me."},
    )

    for step in range(1, max_steps + 1):
        state = client.get_state()
        decision = provider.decide(state, history)
        result = client.execute(decision.action, decision.params)
        status = "OK" if result.get("ok") else "ERR"
        msg = result.get("message") or result.get("error") or ""
        print(
            f"[step {step}/{max_steps}] {decision.action}({decision.params}) -> {status}: {msg}\n"
            f"  thought: {decision.thought}",
            flush=True,
        )
        # In live_mod mode, POST /wait returns recommended_sleep_seconds so real-time production advances
        sleep_secs = (result.get("data") or {}).get("recommended_sleep_seconds")
        if sleep_secs and float(sleep_secs) > 0:
            time.sleep(min(float(sleep_secs), 120.0))
        after_state = client.get_state()

        unlocked = logger.record_step(step, after_state, decision, result)
        history.append(
            {
                "step": step,
                "action": decision.action,
                "params": decision.params,
                "ok": result.get("ok", False),
                "message": result.get("message") or result.get("error"),
            }
        )

        _push_overlay_state(
            overlay_url,
            {
                "step": step,
                "provider": f"{provider.name}/{model_label}",
                "tier": after_state["progression"]["current_tier"],
                "active_milestone": after_state["progression"]["active_milestone"] or "None",
                "completed_count": len(after_state["progression"]["completed_milestones"]),
                "completed_milestones": after_state["progression"]["completed_milestones"],
                "game_time_seconds": after_state["game_time_seconds"],
                "power": after_state["power"],
                "building_count": len(after_state["buildings"]),
                "thought": decision.thought,
                "last_action": f"{decision.action}({decision.params})",
                "last_ok": result.get("ok", False),
            },
        )

        for ms in unlocked:
            print(
                f"[milestone] Unlocked '{ms.name}' at step {ms.step_index} "
                f"(in-game {ms.game_time_seconds:.1f}s, wall {ms.wall_time_seconds:.1f}s)"
            )
            client.execute(
                "chat",
                {"sender": "AI", "message": f"Unlocked milestone: {ms.name} (in-game {ms.game_time_seconds:.0f}s)!"},
            )

        completed_count = len(after_state["progression"]["completed_milestones"])
        avail = after_state["progression"]["available_milestones"]
        active = after_state["progression"]["active_milestone"]
        if target_milestones is not None and completed_count >= target_milestones:
            break
        if not avail and not active:
            break

        if step_delay > 0:
            time.sleep(step_delay)

    final_state = client.get_state()
    summary = logger.write_summary(final_state)
    return summary


def main() -> None:
    parser = argparse.ArgumentParser(description="Run the SatisfactoryAI autonomous agent")
    parser.add_argument("--server-url", default="http://127.0.0.1:8090", help="Mod/mock server URL")
    parser.add_argument("--overlay-url", default="http://127.0.0.1:8091", help="OBS overlay server URL")
    parser.add_argument("--provider", default="scripted", choices=["scripted", "gemini", "local", "lmstudio", "ollama"])
    parser.add_argument("--model", default=None, help="Model name (defaults to 'auto' for local/lmstudio, 'gemini-3.5-flash' for gemini)")
    parser.add_argument("--llm-url", default=None, help="OpenAI-compatible base URL (default: http://127.0.0.1:1234/v1 for LM Studio)")
    parser.add_argument("--max-steps", type=int, default=80)
    parser.add_argument("--target-milestones", type=int, default=None)
    parser.add_argument("--step-delay", type=float, default=0.0, help="Delay between steps (seconds)")
    parser.add_argument("--reset", action="store_true", help="Reset mock server before starting")
    parser.add_argument("--runs-dir", default="runs")
    args = parser.parse_args()

    client = SatisfactoryClient(args.server_url)
    if args.reset:
        client.execute("reset")

    default_model = "gemini-3.5-flash" if args.provider == "gemini" else "auto"
    chosen_model = args.model or default_model
    provider = build_provider(args.provider, chosen_model, base_url=args.llm_url)
    resolved_model = getattr(provider, "model", chosen_model) if args.provider != "scripted" else "heuristic-v1"
    run_id = datetime.now().strftime("%Y%m%d_%H%M%S") + f"_{args.provider}"
    run_dir = Path(args.runs_dir) / run_id

    summary = run_agent(
        client=client,
        provider=provider,
        run_dir=run_dir,
        max_steps=args.max_steps,
        target_milestones=args.target_milestones,
        step_delay=args.step_delay,
        overlay_url=args.overlay_url,
        model_label=resolved_model,
    )
    print(f"[runner] Done! Summary written to {run_dir / 'summary.json'}")
    print(json.dumps(summary, indent=2))


if __name__ == "__main__":
    main()
