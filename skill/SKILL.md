---
name: vcvrack
description: "Read, modify, and generate VCV Rack 2 patches. Use when the user wants to work with VCV Rack patches, modules, cables, or patch JSON files."
user-invocable: true
argument-hint: "[describe|add-module|connect|set-param|generate|...] [args...]"
---

# VCV Rack 2 — Live Patch Control via RackBridge

You control a running VCV Rack instance via WebSocket. Changes are live with full undo (Ctrl+Z).

**Client:** `uv run skill/rackbridge.py <command>`

## Workflow: Discover → Plan → Execute → Verify

**Every patch task MUST follow this sequence.**

### 1. Discover
```bash
uv run skill/rackbridge.py discover
uv run skill/rackbridge.py call plugin.search '{"query": "vco"}'
```

### 2. Plan
Write out the full plan before any commands: modules, signal flow, connections, param settings. Check the Gotchas section.

**Never guess port names or param ranges.** For unfamiliar modules, add them first and describe:
```bash
uv run skill/rackbridge.py call module.describe '{"moduleId": N, "summary": true}'
```

### 2.5 Setting params to real-unit values

Whenever a param target is in real units (Hz, ms, dB, semitones, BPM…), pass `displayValue` directly to `param.set` — no conversion step needed:
```bash
uv run skill/rackbridge.py call param.set '{"moduleId": N, "paramId": "Freq", "displayValue": 1000}'
# → sets the param to 1000 Hz using the same path as the Rack UI
# → returns {"value": <normalized>, "displayValue": "1000", ...}
```
Never guess, iterate, or run external math. Do not use `param.toNormalized` + `param.set` — `displayValue` in `param.set` is more accurate and fewer calls.

### 3. Execute
Use `batch` for atomic operations (single undo step). Use `$name.field` to reference earlier results:
```bash
uv run skill/rackbridge.py call batch '{"ops": [
  {"method": "module.add", "params": {"plugin": "Fundamental", "model": "VCO"}, "as": "vco"},
  {"method": "module.add", "params": {"plugin": "Fundamental", "model": "VCF"}, "as": "vcf"},
  {"method": "cable.add", "params": {
    "outputModuleId": "$vco.id", "outputPortId": "Saw",
    "inputModuleId": "$vcf.id", "inputPortId": "In"
  }},
  {"method": "param.set", "params": {"moduleId": "$vcf.id", "param": "Freq", "value": 0.5}}
]}'
```
Batch rolls back entirely on any failure. If you don't know port names yet, add modules in one batch, describe them, then wire in a second batch.

### 4. Verify
```bash
uv run skill/rackbridge.py call port.getConnections '{"moduleId": N}'          # structural: all connections match plan?
uv run skill/rackbridge.py call cable.getAverage '{"cableId": N, "duration": 0.3}'  # signal: audio flowing?
```
The result includes a `classification` field: `"silent"` = problem upstream; `"dc"` = stuck/not running; `"clock/trigger"` = pulsing gate/clock signal; `"audio"` = audio; `"cv"` = slow CV. Use `duration ≥ 1.0` when checking clocks or sequencers so enough steps are captured.

**At minimum**, verify the final output cable has signal. Report what was built and verification results.

## Key Commands

| Command | Use |
|---------|-----|
| `uv run skill/rackbridge.py discover` | Engine state + module list |
| `uv run skill/rackbridge.py status` | Connection test |
| `module.add {plugin, model, position?}` | Add module (position in HP grid: `{x: col, y: row}`) |
| `module.describe {moduleId, summary?}` | Params, ports, values (use `summary:true` to reduce noise) |
| `module.ports {moduleId}` | Ports only (cheapest wiring info) |
| `port.getConnections {moduleId}` | What's wired where |
| `cable.add {outputModuleId, outputPortId, inputModuleId, inputPortId}` | Connect (ports by index or name, case-insensitive) |
| `param.set {moduleId, paramId\|param, value}` | Set param by normalized 0–1 value |
| `param.set {moduleId, paramId\|param, displayValue}` | **Preferred for real-unit values** (Hz, ms, dB, BPM…) — uses Rack UI's own conversion, returns achieved displayValue |
| `cable.getAverage {cableId, duration?}` | Signal stats: avg, rms, min, max |
| `cable.getFFT {cableId, fftSize?}` | Frequency analysis |
| `port.getVoltage {moduleId, type, portId}` | Read voltage without cable |
| `patch.summary` | Lightweight module overview |
| `patch.save/load {path}` | Save/load patch file |
| `batch {ops: [...]}` | Atomic multi-op (single undo step) |

## Module Placement

Positions use HP grid: `{x: column, y: row}`. **Always specify a position.** Omitting `position` places the module at the origin (0,0), far from existing modules.

**How to place correctly:** Run `patch.summary` during Discover to get position and size of every module. Find the **most-populated row** (the `y` value shared by the most modules). Among all modules on that row, find the one with the largest `x + width` — that is your placement anchor. Place new modules at `x = anchor.x + anchor.width`, `y = anchor.y`. Do not assume `y = 0`. If the patch has modules on multiple rows with different `y` values, ignore minority-row modules when computing the anchor — place new modules alongside the main cluster. Place multiple new modules sequentially so they don't overlap. No extra gap — modules butt up directly against each other (`x = rightmost.x + rightmost.width`, not `+ 1` or more).

**Placing multiple modules in a batch:** `module.add` returns a `nextX` field (= `position.x + size.width`). Use `"$vco.nextX"` as the `x` for the next module in the same batch — this is the only reliable way to chain placements without gaps, since module widths vary and can't be known in advance.

## Gotchas — Common Failure Modes

Check these during the Plan step.

- **Module placed far from patch / on wrong row**: New modules default to (0,0) if no position given. When adding to an existing patch, run `patch.summary` and identify the dominant row (most modules share the same `y`). Place new modules to the right of the rightmost module **on that row** — not the globally rightmost module across all rows.
- **Adding modules that aren't used**: Only add modules you have a concrete plan to wire and use. If you add a module "in case it's useful" and then don't use it, remove it with `module.remove` before finishing.
- **Module placement gaps**: Use `x = rightmost.x + rightmost.width` exactly — do not add extra padding. Rack modules are designed to butt up flush against each other.
- **Setting frequency params — use `displayValue` in `param.set`, never iterate**: Pass `"displayValue": 1000` (a JSON number, not a string) directly to `param.set` to set 1kHz. This uses Rack's own UI conversion and returns the achieved display value. Never binary-search or manually iterate normalized values.
- **Using Fundamental Random (VCV Random) for clocked melodies**: This module has its own internal clock and interpolation — behavior is specific to this module. When patching a clock into the TRIG input, the internal clock is bypassed and it steps on each trigger — this is correct. However, you **must** use the STEP output (not LIN/SMTH/EXP) and set the SHAPE param to 0% (`displayValue: 0`). Any non-zero SHAPE causes interpolation between values, which sounds like continuous fast movement rather than clean steps. Also set OFST to unipolar (0–10V) for a useful pitch range. Other random/noise modules work differently — always `module.describe` an unfamiliar module before assuming how it responds to triggers. When in doubt, use **Fundamental Noise → S&H** (e.g. CountModula SampleAndHold2) clocked at the BPM — this approach works universally.
- **Clock modules added via API default to stopped**: Unlike adding via the UI, `module.add` leaves clock modules with Run=0. Always set the Run param to 1 immediately after adding any clock — include it in the same batch as the module add: `{"method": "param.set", "params": {"moduleId": "$clock.id", "paramId": "Run", "value": 1}}`. Do not wait until verification to discover the clock isn't running.
- **Verifying a clock is running**: After setting the Run param, use `port.getVoltage {"moduleId": N, "type": "output", "portId": 0}` for a quick check — a running clock will show non-zero voltage at least some of the time. For definitive confirmation, use `cable.getAverage {"duration": 2.0}` once the clock is wired and check `classification == "clock/trigger"` and `min != max`. If classification is `"dc"` or `"silent"`, the clock is not running — check the Run param.
- **Don't stop/restart or replace working modules when debugging**: Never toggle a clock's run param, remove and re-add a module, or otherwise disrupt a working signal chain to "test" it. Use `cable.getAverage` with `duration ≥ 1.5s` to verify signal flow non-destructively. Stopping and restarting a clock resets sequencer state and wastes undo history.
- **Silent VCA — check Level param first**: When a VCA has signal on its input and CV but outputs nothing, check the Level param immediately via `module.describe` before tracing upstream. Some VCA variants default to Level=0; in other cases a Level param may be set wrong during batch construction. Don't spend many `cable.getAverage` calls searching upstream — inspect the VCA's params first.
- **Adding effects to an existing patch**: Prefer non-destructive routing. If a mixer is present, check whether it has aux send/return ports and route the effect through those rather than cutting the main output chain. Inserting an effect between the mixer output and the audio interface removes existing connections and is harder to undo.
- **Effects in send/return loops must be 100% wet**: When routing an effect through a mixer's aux send/return, set the effect's wet/dry mix to fully wet (1.0). The dry signal is already present in the main mix — the return only carries the effect portion. Effect amount is then controlled by the send level on the mixer channel.

## Handling $ARGUMENTS

- **describe/status**: Run `discover` or `status`
- **generate `<description>`**: Build patch from natural language
- **analyze**: Read signals on all cables
- No subcommand → treat as natural language request. Always follow the workflow.
