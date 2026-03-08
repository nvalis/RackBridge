# RackBridge

A VCV Rack 2 plugin that exposes a WebSocket JSON-RPC 2.0 server for external patch control. Add, remove, and configure modules, connect cables, read voltages, and manage patches — all from any language that speaks WebSocket.

> [!WARNING]
> This plugin is fully "vibecoded". I did basic testing but cannot guarantee for anything, use at your own risk.

![RackBridge module](doc/Screenshot.png)

## Installation

Build the plugin against your VCV Rack SDK:

```sh
make svg          # Convert SVG panel sources (requires Inkscape)
make              # Build the plugin
```

Copy the built files to your Rack plugins directory:

```sh
cp plugin.so plugin.json ~/.local/share/Rack2/plugins-lin-x64/RackBridge/
cp -r res ~/.local/share/Rack2/plugins-lin-x64/RackBridge/
```

Or use the standard Rack install target:

```sh
make install
```

### Dependencies

- VCV Rack 2 SDK
- [libdatachannel](https://github.com/nicehash/libdatachannel) (linked via `-ldatachannel` for WebSocket support)
- C++17 compiler
- [Inkscape](https://inkscape.org/) (for SVG panel generation — converts text to paths)

## Usage

1. Add the **Bridge** module to your patch (found under RackBridge in the module browser).
2. The module starts a WebSocket server on `127.0.0.1:2600` by default.
3. Connect from any WebSocket client and send JSON-RPC 2.0 requests.

### Module Configuration

Right-click the module to access:

- **Port** — Change the listening port (default: 2600)
- **Bind: localhost only** — Toggle between `127.0.0.1` (local) and `0.0.0.0` (all interfaces)
- **Auth token** — Set a token that clients must present to authenticate
- **Copy connection URL** — Copy the `ws://` URL to clipboard
- **Disconnect all clients** — Drop all connected clients

## API Reference

All methods follow JSON-RPC 2.0. Send requests as:

```json
{"jsonrpc": "2.0", "method": "method.name", "params": {...}, "id": 1}
```

### Engine

| Method | Params | Description |
|--------|--------|-------------|
| `ping` | — | Returns `{"pong": true}` |
| `engine.getStats` | — | Sample rate, frame count, block size |
| `engine.getModuleIds` | — | Lightweight list of all module IDs, plugins, and models |

### Plugins

| Method | Params | Description |
|--------|--------|-------------|
| `plugin.list` | — | All installed plugins with their available models |

### Modules

| Method | Params | Description |
|--------|--------|-------------|
| `module.add` | `plugin`, `model`, `position?` | Add a module to the patch |
| `module.remove` | `moduleId` | Remove a module |
| `module.move` | `moduleId`, `position` | Move to grid position `{x, y}` |
| `module.bypass` | `moduleId`, `bypassed` | Set bypass state |
| `module.reset` | `moduleId` | Reset to defaults |
| `module.randomize` | `moduleId` | Randomize parameters |
| `module.list` | — | All modules with full detail (params, ports, position) |
| `module.describe` | `moduleId` | Detailed info for one module |

### Cables

| Method | Params | Description |
|--------|--------|-------------|
| `cable.list` | `moduleId?` | List cables, optionally filtered by module |
| `cable.add` | `outputModuleId`, `outputPortId`, `inputModuleId`, `inputPortId` | Connect two ports |
| `cable.remove` | `cableId` | Remove a cable |
| `cable.getSignal` | `cableId`, `channel?` | Instantaneous voltage on a cable (`channel`: default 0, -1 for all) |
| `cable.getAverage` | `cableId`, `duration?`, `channel?` | Average, RMS, min, max over a time window (default 1s, max 30s) |
| `cable.getFFT` | `cableId`, `duration?`, `fftSize?`, `channel?` | Hann-windowed FFT: frequencies, magnitudes, peak info |

### Parameters

| Method | Params | Description |
|--------|--------|-------------|
| `param.get` | `moduleId`, `paramId` | Get parameter value and metadata |
| `param.set` | `moduleId`, `paramId`, `value` | Set parameter value |

### Ports

| Method | Params | Description |
|--------|--------|-------------|
| `port.getVoltage` | `moduleId`, `type`, `portId`, `channels?` | Read voltage(s) from a port (`type`: `"input"` or `"output"`) |

### Patch

| Method | Params | Description |
|--------|--------|-------------|
| `patch.list` | — | Full patch state: modules, cables, sample rate, path |
| `patch.save` | `path` | Save patch to file |
| `patch.load` | `path` | Load patch from file |

### Batch Operations

Execute multiple operations as a single atomic undo step:

```json
{
  "jsonrpc": "2.0",
  "method": "batch",
  "params": {
    "ops": [
      {"method": "module.add", "params": {"plugin": "Fundamental", "model": "VCO"}},
      {"method": "module.add", "params": {"plugin": "Fundamental", "model": "VCA-1"}},
      {"method": "cable.add", "params": {
        "outputModuleId": "$0.id", "outputPortId": 0,
        "inputModuleId": "$1.id", "inputPortId": 0
      }}
    ]
  },
  "id": 1
}
```

Use `"$N.field"` to reference results from earlier operations in the batch (zero-indexed). If any operation fails, all previous operations in the batch are rolled back.

## Python Client

A Python client library is included in `clients/python/`.

### Install

```sh
cd clients/python
uv pip install .
```

### Example

```python
from rackbridge import RackBridge

with RackBridge() as rb:
    # Add a VCO and read its parameters
    vco = rb.add_module("Fundamental", "VCO")
    info = rb.describe_module(vco["id"])

    for p in info["params"]:
        print(f"{p['name']}: {p['displayValue']}")

    # Connect two modules
    rb.add_cable(vco["id"], 0, mixer_id, 0)

    # Batch: add modules + cable in one undo step
    rb.batch([
        {"method": "module.add", "params": {"plugin": "Fundamental", "model": "VCO"}},
        {"method": "module.add", "params": {"plugin": "Fundamental", "model": "VCF"}},
        {"method": "cable.add", "params": {
            "outputModuleId": "$0.id", "outputPortId": 0,
            "inputModuleId": "$1.id", "inputPortId": 0
        }},
    ])
```

See `clients/python/examples/` for more examples.

## CLI Tool

A standalone CLI script with inline dependencies is included in `skill/rackbridge.py`. No install needed — just run with `uv`:

```sh
uv run skill/rackbridge.py discover            # API schema + current patch summary
uv run skill/rackbridge.py status              # Connection test + patch overview
uv run skill/rackbridge.py call METHOD [JSON]  # Execute a single RPC method
```

Examples:

```sh
uv run skill/rackbridge.py call module.list
uv run skill/rackbridge.py call module.add '{"plugin": "Fundamental", "model": "VCO"}'
uv run skill/rackbridge.py call cable.getFFT '{"cableId": 12345, "fftSize": 4096}'
```

Output uses [TOON](https://github.com/toon-format/toon) format for compact, human-readable results.

## Claude Code Skill

The `skill/` directory contains a [Claude Code](https://claude.com/claude-code) skill that lets Claude control a running VCV Rack instance via natural language. To install, symlink the skill directory:

```sh
ln -s "$(pwd)/skill" ~/.claude/skills/vcvrack
```

Then use `/vcvrack` in Claude Code to add modules, connect cables, tweak parameters, and analyze signals conversationally.

## License

GPL-3.0-or-later
