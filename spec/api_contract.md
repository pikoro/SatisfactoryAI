# SatisfactoryAI Mod HTTP API Contract (v1)

Both the in-game SML C++ mod (`mod/SatisfactoryAI`) and the local simulator (`mock_server/server.py`) implement this exact HTTP JSON interface on `http://127.0.0.1:8090` by default.

## Conventions
- All requests and responses use `application/json`.
- Coordinates are in Unreal Engine centimeters `(x, y, z)` and yaw in degrees (`0..360`).
- Every mutating endpoint enforces real game constraints (unlocked recipes, inventory material costs, power requirements) and returns:
  ```json
  {
    "ok": true,
    "message": "Placed Smelter at (1000, 0, 0)",
    "data": {}
  }
  ```
  On failure, HTTP `400` or `409` with `{"ok": false, "error": "..."}`.

---

## Read Endpoints

### `GET /health`
Returns server liveness and mode (`"mock"` or `"live_mod"`).

### `GET /state`
Returns the current world snapshot:
```json
{
  "mode": "mock",
  "game_time_seconds": 124.5,
  "pioneer": {
    "position": {"x": 0.0, "y": 0.0, "z": 0.0},
    "inventory": {"IronOre": 24, "IronPlate": 20, "IronRod": 20, "Wire": 40}
  },
  "progression": {
    "current_tier": 0,
    "active_milestone": "HUB Upgrade 1",
    "active_milestone_costs": {"IronRod": 10},
    "active_milestone_paid": {"IronRod": 0},
    "completed_milestones": [],
    "available_milestones": [
      {"name": "HUB Upgrade 1", "tier": 0, "costs": {"IronRod": 10}}
    ],
    "unlocked_recipes": ["IronIngot", "IronPlate", "IronRod"],
    "unlocked_buildables": ["HUB", "Smelter", "Constructor", "BiomassBurner", "PowerPoleMk1", "ConveyorBeltMk1"]
  },
  "power": {
    "capacity_mw": 20.0,
    "consumption_mw": 8.0,
    "fuse_tripped": false
  },
  "resource_nodes": [
    {"id": "node_iron_1", "resource": "IronOre", "purity": "normal", "position": {"x": 800, "y": 0, "z": 0}, "occupied": false}
  ],
  "buildings": [
    {
      "id": "b_1",
      "type": "Smelter",
      "position": {"x": 1200, "y": 0, "z": 0},
      "yaw": 0.0,
      "recipe": "IronIngot",
      "clock_speed": 1.0,
      "powered": true,
      "input_buffer": {"IronOre": 12},
      "output_buffer": {"IronIngot": 8}
    }
  ],
  "belts": [
    {"id": "belt_1", "from_building": "b_1", "to_building": "b_2", "mark": 1}
  ],
  "wires": [
    {"id": "wire_1", "from_building": "b_0", "to_building": "b_1"}
  ]
}
```

---

## Action Endpoints

### `POST /mine`
Hand-mine a resource node (adds ore to pioneer inventory and advances game time).
```json
{"node_id": "node_iron_1", "amount": 15}
```

### `POST /craft`
Hand-craft an unlocked recipe at the Craft Bench.
```json
{"recipe": "IronRod", "count": 10}
```

### `POST /build`
Place a buildable structure (deducts build cost from inventory).
```json
{
  "type": "Smelter",
  "position": {"x": 1200, "y": 0, "z": 0},
  "yaw": 0.0,
  "node_id": null
}
```
(`node_id` is required when `type` is `"MinerMk1"`.)

### `POST /configure`
Set a machine's recipe, clock speed, or fuel/item transfer.
```json
{
  "building_id": "b_1",
  "recipe": "IronIngot",
  "clock_speed": 1.0,
  "insert_items": {"Biomass": 20},
  "collect_output": false
}
```

### `POST /connect/belt`
Connect output of `from_building` to input of `to_building` (deducts belt cost).
```json
{"from_building": "b_1", "to_building": "b_2", "mark": 1}
```

### `POST /connect/wire`
Connect power between two buildings/poles (deducts cable cost).
```json
{"from_building": "b_0", "to_building": "b_1"}
```

### `POST /milestone/select`
Select an available milestone as active.
```json
{"name": "HUB Upgrade 1"}
```

### `POST /milestone/pay`
Deposit items from pioneer inventory into the active milestone.
```json
{"items": {"IronRod": 10}}
```

### `POST /milestone/launch`
Complete the active milestone once all costs are paid.
```json
{}
```

### `POST /wait`
Advance / wait for `seconds` of factory production so belts and machines produce items.
```json
{"seconds": 30.0}
```

### `POST /camera`
Move the spectator/pioneer camera to frame a target coordinate or building for video recording.
```json
{"target": {"x": 1200, "y": 0, "z": 200}, "yaw": 45.0, "pitch": -25.0}
```

### `POST /reset`
*(Mock server only)* Reset the world back to a fresh Tier 0 start for repeatable benchmarking.
