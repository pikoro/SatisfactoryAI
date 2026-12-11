# Satisfactory AI

An autonomous AI player and benchmarking harness for *Satisfactory*, designed to compare how an AI vs. a human progresses through tiers and milestones—complete with automated telemetry and an OBS video overlay.

## Architecture

```
┌─────────────────────────────────┐      HTTP JSON      ┌──────────────────────────────┐
│  Satisfactory (Linux / Proton)  │◄───────────────────►│  Python Agent & Benchmark    │
│  ┌───────────────────────────┐  │  127.0.0.1:8090     │  - Pluggable LLM (Gemini /   │
│  │ SatisfactoryAI SML Mod    │  │                     │    OpenAI-compat / Scripted) │
│  │ (or mock_server for dev)  │  │                     │  - Per-tier telemetry logger │
│  └───────────────────────────┘  │                     └──────────────┬───────────────┘
└─────────────────────────────────┘                                    │ live state
                                                                       ▼
                                                        ┌──────────────────────────────┐
                                                        │  Recorder & OBS Overlay      │
                                                        │  - http://127.0.0.1:8091     │
                                                        │  - Milestone chapter markers │
                                                        └──────────────────────────────┘
```

## Quickstart (Offline Mock Run)

No game install or API key is required to test the full loop using the built-in Tier 0–1 mock simulator:

1. **Start the mock Satisfactory server** (simulates the mod API on `127.0.0.1:8090`):
   ```bash
   python3 -m mock_server.server
   ```

2. **Start the OBS Browser Source overlay** (optional, serves `http://127.0.0.1:8091/overlay`):
   ```bash
   python3 -m recorder.overlay_server
   ```

3. **Run the agent** (scripted baseline or live Gemini):
   ```bash
   # Deterministic offline baseline (verifies the full pipeline)
   python3 -m agent.runner --provider scripted --max-steps 60

   # Live Gemini API run
   export GEMINI_API_KEY="your-key-here"
   python3 -m agent.runner --provider gemini --model gemini-3.5-flash --max-steps 100

   # Local LLM via LM Studio (auto-detects loaded model on http://127.0.0.1:1234/v1)
   python3 -m agent.runner --provider lmstudio --max-steps 150 --step-delay 1.0

   # Local LLM via Ollama (defaults to http://127.0.0.1:11434/v1)
   python3 -m agent.runner --provider ollama --model qwen3:14b --max-steps 150
   ```

4. **Inspect run results:**
   Each run writes to `runs/<run_id>/`:
   - `events.jsonl` — every observation, thought, and action
   - `summary.json` — per-milestone timings, power usage, and building counts
   - `chapters.txt` — YouTube-style video chapter timestamps per milestone

## Project Layout

- [`spec/api_contract.md`](spec/api_contract.md) — Shared HTTP JSON contract implemented by both the mock server and the SML C++ mod
- `mock_server/` — Local Satisfactory Tier 0–1 simulator for fast iteration
- `agent/` — Pluggable LLM agent loop, HTTP client, and benchmark telemetry
- `recorder/` — OBS WebSocket controller, chapter marker writer, and live HTML overlay
- `mod/` — Satisfactory Mod Loader (SML) C++ plugin skeleton + GitHub Actions Windows build workflow
- `tests/` — End-to-end test suite (`pytest`)
