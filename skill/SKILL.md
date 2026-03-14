---
name: vcvrack
description: "Read, modify, and generate VCV Rack 2 patches. Use when the user wants to work with VCV Rack patches, modules, cables, or patch JSON files."
user-invocable: true
argument-hint: "[describe|add-module|connect|set-param|generate|...] [args...]"
---

# VCV Rack 2 — Live Patch Control via RackBridge

You control a running VCV Rack instance through the RackBridge WebSocket plugin. All operations happen live — changes appear immediately in Rack with full undo support (Ctrl+Z).

## Setup

The Python client is a single-file script with inline dependencies, run via `uv`:

```bash
uv run skill/rackbridge.py <command>
```

Shorthand for examples below: `$RB` means the full command above.

## Discovery — Always Start Here

Before doing anything, run `discover` to learn what's available:

```bash
uv run skill/rackbridge.py discover
```

This returns:
- **engine**: Sample rate, frame count, block size
- **modules**: Lightweight list of every module in the patch (id, plugin, model, name, numInputs, numOutputs, **connectedInputs**, **connectedOutputs**)

The `connectedInputs`/`connectedOutputs` counts let you immediately spot orphan modules (both zero) without further round-trips.

Use this to understand the current patch state before making changes.

## Executing Operations

Use `call` for individual operations:

```bash
# List all modules with full detail (params, ports, positions)
$RB call module.list

# Describe a single module
$RB call module.describe '{"moduleId": 12345}'

# Describe multiple modules at once
$RB call module.describe '{"moduleIds": [12345, 67890]}'

# Add a module
$RB call module.add '{"plugin": "Fundamental", "model": "VCO"}'

# Add a module at a specific position
$RB call module.add '{"plugin": "Fundamental", "model": "VCO", "position": {"x": 20, "y": 0}}'

# Connect two ports — by index or by name (case-insensitive)
$RB call cable.add '{"outputModuleId": 111, "outputPortId": 0, "inputModuleId": 222, "inputPortId": 0}'
$RB call cable.add '{"outputModuleId": 111, "outputPortId": "Sine", "inputModuleId": 222, "inputPortId": "Audio"}'

# Set a parameter — by index or by name (case-insensitive)
$RB call param.set '{"moduleId": 111, "paramId": 0, "value": 0.5}'
$RB call param.set '{"moduleId": 111, "param": "Frequency", "value": 0.5}'

# Read a voltage
$RB call port.getVoltage '{"moduleId": 111, "type": "output", "portId": 0}'

# List installed plugins and available modules
$RB call plugin.list

# Search plugins by name, tag, or plugin slug (much faster than filtering plugin.list)
$RB call plugin.search '{"query": "vco"}'
$RB call plugin.search '{"tag": "Oscillator", "limit": 20}'
$RB call plugin.search '{"plugin": "Fundamental"}'

# Get a module's internal data (patch state, preset contents)
$RB call module.getData '{"moduleId": 12345}'

# List cables (optionally filtered to a module)
$RB call cable.list
$RB call cable.list '{"moduleId": 111}'
```

## Batch Operations

For multi-step operations (add modules + wire them), use `batch` to create a single undo step. Use `$N.field` to reference results by position, or give an op an `"as"` name and reference it as `$name.field`:

```bash
$RB call batch '{
  "ops": [
    {"method": "module.add", "params": {"plugin": "Fundamental", "model": "VCO"}, "as": "vco"},
    {"method": "module.add", "params": {"plugin": "Fundamental", "model": "VCF"}, "as": "vcf"},
    {"method": "cable.add", "params": {
      "outputModuleId": "$vco.id", "outputPortId": "Sine",
      "inputModuleId": "$vcf.id", "inputPortId": "Audio"
    }}
  ]
}'
```

If any operation in a batch fails, all previous operations are rolled back.

## Module Placement

- Positions are in HP grid units: `{"x": column, "y": row}`
- `y` is in rack rows (3U each): `y=0` is the top, `y=1` is directly below `y=0`
- `x` is in HP columns: `x=N+width` places a module directly to the right of one at `x=N` with that width
- `size.height` is always 1 for standard Eurorack modules (all modules are 3U)
- To place a module next to an existing one, first `module.describe` the neighbor to get its position and width, then set `x = neighbor.x + neighbor.width`
- If you omit `position`, Rack will auto-place the module (often far from existing modules — specify position explicitly for layout work)
- Run `rack.info` to get the full coordinate system reference

```bash
# Get coordinate system documentation
$RB call rack.info
```

## Finding Port and Parameter IDs

When working with a module for the first time:
1. `module.describe` it to see all params (with names, values, min/max) and ports (with names, connection status)
2. For complex modules (many params), use `module.describe '{"moduleId": N, "summary": true}'` to get only named params/ports — avoids flooding context with unnamed `#N` entries
3. Use `module.ports` to get only inputs/outputs without params — cheaper when you just need wiring info
4. Params and ports are 0-indexed, listed in the order they appear on the module panel (typically top-to-bottom, left-to-right)
5. You can use string names instead of integer IDs in `cable.add` (`outputPortId`/`inputPortId`) and `param.set` (`param`). Names are case-insensitive.
6. Before `cable.add`, check what's already connected with `port.getConnections '{"moduleId": N}'` — returns `{inputs: {portId→cableId}, outputs: {portId→[cableId]}}`

```bash
# Summary view (only named params/ports — much smaller)
$RB call module.describe '{"moduleId": 12345, "summary": true}'

# Ports-only view (no params at all)
$RB call module.ports '{"moduleId": 12345}'

# Check which ports are already wired before connecting
$RB call port.getConnections '{"moduleId": 12345}'
```

## Signal Monitoring

Read live audio signals from cables without disturbing audio playback (lock-free implementation):

```bash
# Instantaneous voltage on a cable
$RB call cable.getSignal '{"cableId": 12345}'

# Average voltage over a time window (blocks until done)
$RB call cable.getAverage '{"cableId": 12345, "duration": 0.5}'
# Returns: average, rms, min, max, samples

# FFT analysis of the signal (blocks until done)
$RB call cable.getFFT '{"cableId": 12345, "fftSize": 4096}'
# Returns: frequencies[], magnitudes[], magnitudesDb[], peakFrequency, peakMagnitude, frequencyResolution

# Read all polyphony channels
$RB call cable.getSignal '{"cableId": 12345, "channel": -1}'
```

Up to 16 probes can be active concurrently. Use `cable.list` to get cable IDs first.

### Signal Classification

Use `cable.getAverage` results to classify signals:
- **Silent**: `rms ≈ 0` and `max ≈ 0`
- **DC / stuck**: `min == max` (constant voltage)
- **Pulsing clock/trigger**: `min == 0` and `max > 0` and `rms > 0`
- **LFO / audio**: Use `cable.getFFT` to check frequency content

A clock stuck at 10V DC (stopped mid-cycle) looks like `min=max=10` — **not** a running clock. Always check `min == max` to distinguish stuck-high from pulsing.

### Parameter Values

Parameters use normalized [minValue, maxValue] range. To convert a display-unit value (e.g. "200 Hz"):

```bash
$RB call param.toNormalized '{"moduleId": 111, "paramId": 0, "displayValue": 200}'
# Returns: {value, paramId, displayValue, minValue, maxValue}
# Use the returned "value" field in param.set
```

## Patch Management

```bash
# Get full patch state (large — includes all params/ports for all modules)
$RB call patch.list

# Lightweight overview — [{id, plugin, model, position, size, connectedInputs, connectedOutputs}]
# Use this instead of patch.list for layout work or spotting orphan modules
$RB call patch.summary

# Position map only — {id → {x, y, width, height}} — for verifying batch moves
$RB call patch.positions

# Save patch
$RB call patch.save '{"path": "/home/novalis/patches/my_patch.vcv"}'

# Load patch
$RB call patch.load '{"path": "/home/novalis/patches/my_patch.vcv"}'
```

## Connection Check

```bash
# Quick connectivity test + overview
$RB status
```

## Error Handling

If the connection fails, check that:
1. VCV Rack is running
2. The Bridge module is added to the patch
3. The default port (2600) hasn't been changed

## Workflow

1. **Start with `discover`** to see the API and current patch state
2. **Use `module.describe`** before connecting cables to learn port IDs and names
3. **Use `batch`** for related operations (add + wire) so they're a single undo step
4. **Use `plugin.search`** to find modules by name/tag/description — much cheaper than `plugin.list` when you know roughly what you're looking for
5. **Use signal monitoring** (`cable.getSignal`, `cable.getAverage`, `cable.getFFT`) to analyze what a patch is doing — classify signals as DC/CV, LFO, audio, or silent based on frequency content and RMS levels

## Handling $ARGUMENTS

Parse the user's command from `$ARGUMENTS`:

- **describe** / **status**: Run `discover` or `status`
- **add-module `<plugin>:<model>`**: Add a module
- **connect `<from_id>:<port>` `<to_id>:<port>`**: Add a cable
- **set-param `<module_id>` `<param_id>` `<value>`**: Set a parameter
- **analyze**: Read signals on all cables to understand what the patch does (use cable.getSignal, cable.getAverage, cable.getFFT)
- **generate `<description>`**: Build a patch section from a natural language description
- **save `<path>`**: Save patch to file
- **load `<path>`**: Load patch from file

If no subcommand is given, treat the full argument as a natural language request about the current patch. Always run `discover` first to understand what's there.
