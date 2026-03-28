#!/usr/bin/env python3
# /// script
# requires-python = ">=3.10"
# dependencies = ["websocket-client>=1.6.0", "toons>=0.1.0"]
# ///
"""RackBridge CLI — control a running VCV Rack 2 instance over WebSocket.

Usage:
    uv run rackbridge.py discover              Show API schema + current patch summary
    uv run rackbridge.py status                Connection test + patch overview
    uv run rackbridge.py call METHOD [JSON]    Execute a single RPC method
"""

from __future__ import annotations

import json
import os
import sys
import threading
import time
from typing import Any

import toons
import websocket

_LOG_PATH = os.path.join(os.path.dirname(__file__), "rackbridge.jsonl")
_log_lock = threading.Lock()

def _log(entry: dict) -> None:
    entry["ts"] = time.time()
    with _log_lock:
        with open(_LOG_PATH, "a") as f:
            f.write(json.dumps(entry) + "\n")


# ---------------------------------------------------------------------------
# Exceptions
# ---------------------------------------------------------------------------

class RackBridgeError(Exception):
    def __init__(self, message: str, code: int):
        super().__init__(message)
        self.code = code

class ModuleNotFoundError(RackBridgeError): pass
class ModelNotFoundError(RackBridgeError): pass
class PortOccupiedError(RackBridgeError): pass
class InvalidPortError(RackBridgeError): pass
class CableNotFoundError(RackBridgeError): pass
class AuthError(RackBridgeError): pass
class ParseError(RackBridgeError): pass
class InvalidRequestError(RackBridgeError): pass
class MethodNotFoundError(RackBridgeError): pass
class InvalidParamsError(RackBridgeError): pass
class InternalError(RackBridgeError): pass

class TimeoutError(RackBridgeError):
    def __init__(self, message: str = "Request timed out"):
        super().__init__(message, code=0)

_CODE_MAP: dict[int, type[RackBridgeError]] = {
    -1: ModuleNotFoundError,
    -3: ModelNotFoundError,
    -4: PortOccupiedError,
    -5: InvalidPortError,
    -6: CableNotFoundError,
    -7: AuthError,
    -32700: ParseError,
    -32600: InvalidRequestError,
    -32601: MethodNotFoundError,
    -32602: InvalidParamsError,
    -32603: InternalError,
}

def _raise_for_error(code: int, message: str) -> None:
    exc_class = _CODE_MAP.get(code, RackBridgeError)
    raise exc_class(message, code=code)


# ---------------------------------------------------------------------------
# Client
# ---------------------------------------------------------------------------

class RackBridge:
    """Synchronous client for the RackBridge JSON-RPC 2.0 WebSocket API."""

    def __init__(
        self,
        host: str = "127.0.0.1",
        port: int = 2600,
        timeout: float = 10.0,
        auth_token: str | None = None,
    ):
        self.url = f"ws://{host}:{port}"
        self.timeout = timeout
        self.auth_token = auth_token
        self._ws: websocket.WebSocket | None = None
        self._id_counter = 0
        self._lock = threading.Lock()

    def connect(self) -> None:
        self._ws = websocket.create_connection(self.url, timeout=self.timeout)
        if self.auth_token:
            self._ws.send(json.dumps({"auth": self.auth_token}))

    def close(self) -> None:
        if self._ws:
            self._ws.close()
            self._ws = None

    def __enter__(self) -> RackBridge:
        self.connect()
        return self

    def __exit__(self, *exc: object) -> None:
        self.close()

    def _next_id(self) -> int:
        with self._lock:
            self._id_counter += 1
            return self._id_counter

    def call(self, method: str, params: dict[str, Any] | None = None) -> Any:
        if self._ws is None:
            raise RackBridgeError("Not connected", code=0)

        req_id = self._next_id()
        request = {
            "jsonrpc": "2.0",
            "method": method,
            "params": params or {},
            "id": req_id,
        }
        self._ws.send(json.dumps(request))

        try:
            raw = self._ws.recv()
        except websocket.WebSocketTimeoutException:
            _log({"method": method, "params": params, "error": "timeout"})
            raise TimeoutError(f"Timed out waiting for response to {method}")

        response = json.loads(raw)

        if "error" in response:
            err = response["error"]
            _log({"method": method, "params": params, "error": err})
            _raise_for_error(err["code"], err.get("message", "Unknown error"))

        result = response.get("result")
        _log({"method": method, "params": params, "result": result})
        return result

    # -- Convenience methods ---------------------------------------------------

    def ping(self) -> bool:
        return self.call("ping").get("pong", False)

    def get_stats(self) -> dict[str, Any]:
        return self.call("engine.getStats")

    def get_module_ids(self) -> list[dict[str, Any]]:
        return self.call("engine.getModuleIds")

    def list_plugins(self) -> list[dict[str, Any]]:
        return self.call("plugin.list")

    def add_module(self, plugin: str, model: str, position: dict[str, float] | None = None) -> dict[str, Any]:
        params: dict[str, Any] = {"plugin": plugin, "model": model}
        if position is not None:
            params["position"] = position
        return self.call("module.add", params)

    def add_module_next_to(self, plugin: str, model: str, neighbor_id: int, side: str = "right") -> dict[str, Any]:
        neighbor = self.describe_module(neighbor_id)
        nx, ny = neighbor["position"]["x"], neighbor["position"]["y"]
        nw = neighbor["size"]["width"]
        pos = {"x": nx + nw, "y": ny} if side == "right" else {"x": nx - 1, "y": ny}
        return self.add_module(plugin, model, position=pos)

    def remove_module(self, module_id: int) -> dict[str, Any]:
        return self.call("module.remove", {"moduleId": module_id})

    def move_module(self, module_id: int, position: dict[str, float]) -> dict[str, Any]:
        return self.call("module.move", {"moduleId": module_id, "position": position})

    def bypass_module(self, module_id: int, bypassed: bool) -> dict[str, Any]:
        return self.call("module.bypass", {"moduleId": module_id, "bypassed": bypassed})

    def reset_module(self, module_id: int) -> dict[str, Any]:
        return self.call("module.reset", {"moduleId": module_id})

    def randomize_module(self, module_id: int) -> dict[str, Any]:
        return self.call("module.randomize", {"moduleId": module_id})

    def list_modules(self) -> list[dict[str, Any]]:
        return self.call("module.list")

    def describe_module(self, module_id: int) -> dict[str, Any]:
        return self.call("module.describe", {"moduleId": module_id})

    def list_cables(self, module_id: int | None = None) -> list[dict[str, Any]]:
        params: dict[str, Any] = {}
        if module_id is not None:
            params["moduleId"] = module_id
        return self.call("cable.list", params)

    def add_cable(self, output_module_id: int, output_port_id: int, input_module_id: int, input_port_id: int) -> dict[str, Any]:
        return self.call("cable.add", {
            "outputModuleId": output_module_id, "outputPortId": output_port_id,
            "inputModuleId": input_module_id, "inputPortId": input_port_id,
        })

    def remove_cable(self, cable_id: int) -> dict[str, Any]:
        return self.call("cable.remove", {"cableId": cable_id})

    def get_param(self, module_id: int, param_id: int) -> dict[str, Any]:
        return self.call("param.get", {"moduleId": module_id, "paramId": param_id})

    def set_param(self, module_id: int, param_id: int, value: float) -> dict[str, Any]:
        return self.call("param.set", {"moduleId": module_id, "paramId": param_id, "value": value})

    def get_voltage(self, module_id: int, port_type: str, port_id: int, channels: int = 1) -> dict[str, Any]:
        return self.call("port.getVoltage", {"moduleId": module_id, "type": port_type, "portId": port_id, "channels": channels})

    def get_cable_signal(self, cable_id: int, channel: int = 0) -> dict[str, Any]:
        return self.call("cable.getSignal", {"cableId": cable_id, "channel": channel})

    def get_cable_average(self, cable_id: int, duration: float = 1.0, channel: int = 0) -> dict[str, Any]:
        return self.call("cable.getAverage", {"cableId": cable_id, "duration": duration, "channel": channel})

    def get_cable_fft(self, cable_id: int, duration: float = 0.1, fft_size: int | None = None, channel: int = 0) -> dict[str, Any]:
        params: dict[str, Any] = {"cableId": cable_id, "duration": duration, "channel": channel}
        if fft_size is not None:
            params["fftSize"] = fft_size
        return self.call("cable.getFFT", params)

    def batch(self, ops: list[dict[str, Any]]) -> list[Any]:
        return self.call("batch", {"ops": ops})

    def list_patch(self) -> dict[str, Any]:
        return self.call("patch.list")

    def save_patch(self, path: str) -> dict[str, Any]:
        return self.call("patch.save", {"path": path})

    def load_patch(self, path: str) -> dict[str, Any]:
        return self.call("patch.load", {"path": path})


# ---------------------------------------------------------------------------
# API Schema (for self-discovery)
# ---------------------------------------------------------------------------

API_SCHEMA = {
    "ping": {
        "description": "Check server connectivity. Returns {pong: true}.",
        "params": {},
    },
    "engine.getStats": {
        "description": "Get engine stats: sampleRate, frame, block size.",
        "params": {},
    },
    "engine.getModuleIds": {
        "description": "Lightweight list of all module IDs with plugin/model slugs.",
        "params": {},
    },
    "plugin.list": {
        "description": "List all installed plugins and their available module models.",
        "params": {},
    },
    "module.add": {
        "description": "Add a module to the patch. Returns {id, position, size}.",
        "params": {
            "plugin": {"type": "string", "required": True, "description": "Plugin slug, e.g. 'Fundamental'"},
            "model": {"type": "string", "required": True, "description": "Model slug, e.g. 'VCO'"},
            "position": {"type": "{x, y}", "required": False, "description": "Grid position in HP units. Omit for auto-placement."},
        },
    },
    "module.remove": {
        "description": "Remove a module and its cables from the patch.",
        "params": {"moduleId": {"type": "int", "required": True}},
    },
    "module.move": {
        "description": "Move a module to a new grid position.",
        "params": {
            "moduleId": {"type": "int", "required": True},
            "position": {"type": "{x, y}", "required": True, "description": "Target position in HP units"},
        },
    },
    "module.bypass": {
        "description": "Set module bypass state.",
        "params": {"moduleId": {"type": "int", "required": True}, "bypassed": {"type": "bool", "required": True}},
    },
    "module.reset": {
        "description": "Reset a module to default parameter values.",
        "params": {"moduleId": {"type": "int", "required": True}},
    },
    "module.randomize": {
        "description": "Randomize a module's parameters.",
        "params": {"moduleId": {"type": "int", "required": True}},
    },
    "module.list": {
        "description": "List all modules with full detail: position, size, params, inputs, outputs, lights.",
        "params": {},
    },
    "module.describe": {
        "description": "Get detailed info for a single module by ID.",
        "params": {"moduleId": {"type": "int", "required": True}},
    },
    "cable.list": {
        "description": "List all cables, optionally filtered to a single module.",
        "params": {"moduleId": {"type": "int", "required": False, "description": "Filter to cables connected to this module"}},
    },
    "cable.add": {
        "description": "Connect an output port to an input port. Returns {cableId}.",
        "params": {
            "outputModuleId": {"type": "int", "required": True},
            "outputPortId": {"type": "int", "required": True, "description": "0-based output port index"},
            "inputModuleId": {"type": "int", "required": True},
            "inputPortId": {"type": "int", "required": True, "description": "0-based input port index"},
        },
    },
    "cable.remove": {
        "description": "Remove a cable by ID.",
        "params": {"cableId": {"type": "int", "required": True}},
    },
    "cable.getSignal": {
        "description": "Get instantaneous voltage on a cable. Returns voltages, channel count, and cable endpoint info.",
        "params": {
            "cableId": {"type": "int", "required": True},
            "channel": {"type": "int", "required": False, "description": "Polyphony channel (default 0, use -1 for all)"},
        },
    },
    "cable.getAverage": {
        "description": "Collect samples at audio rate and return average, RMS, min, max. Blocks until collection completes.",
        "params": {
            "cableId": {"type": "int", "required": True},
            "duration": {"type": "float", "required": False, "description": "Averaging window in seconds (default 1.0, max 30)"},
            "channel": {"type": "int", "required": False, "description": "Polyphony channel (default 0)"},
        },
    },
    "cable.getFFT": {
        "description": "Collect samples and compute FFT. Returns frequencies, magnitudes, magnitudesDb, peak info. Hann-windowed, single-sided.",
        "params": {
            "cableId": {"type": "int", "required": True},
            "duration": {"type": "float", "required": False, "description": "Collection window in seconds (default 0.1, used to auto-compute fftSize)"},
            "fftSize": {"type": "int", "required": False, "description": "Explicit FFT size in samples (max 131072). Overrides duration."},
            "channel": {"type": "int", "required": False, "description": "Polyphony channel (default 0)"},
        },
    },
    "param.get": {
        "description": "Get a parameter's current value and metadata (name, min, max, default, displayValue).",
        "params": {"moduleId": {"type": "int", "required": True}, "paramId": {"type": "int", "required": True}},
    },
    "param.set": {
        "description": "Set a parameter's value. Returns old and new value.",
        "params": {"moduleId": {"type": "int", "required": True}, "paramId": {"type": "int", "required": True}, "value": {"type": "float", "required": True}},
    },
    "port.getVoltage": {
        "description": "Read voltage(s) from a port.",
        "params": {
            "moduleId": {"type": "int", "required": True},
            "type": {"type": "string", "required": True, "description": "'input' or 'output'"},
            "portId": {"type": "int", "required": True},
            "channels": {"type": "int", "required": False, "description": "Number of polyphony channels to read (default 1)"},
        },
    },
    "batch": {
        "description": "Execute multiple operations as a single atomic undo step. Use $N.field to reference results from earlier ops.",
        "params": {"ops": {"type": "array", "required": True, "description": 'Array of {method, params} objects. Use "$N.field" to reference earlier results.'}},
    },
    "patch.list": {
        "description": "Get full patch state: path, sampleRate, modules, cables.",
        "params": {},
    },
    "patch.save": {
        "description": "Save the current patch to a file.",
        "params": {"path": {"type": "string", "required": True}},
    },
    "patch.load": {
        "description": "Load a patch from a file.",
        "params": {"path": {"type": "string", "required": True}},
    },
}


# ---------------------------------------------------------------------------
# CLI commands
# ---------------------------------------------------------------------------

def cmd_discover(rb: RackBridge):
    try:
        modules = rb.get_module_ids()
        stats = rb.get_stats()
    except RackBridgeError:
        modules = []
        stats = {}

    print(toons.dumps({"connection": rb.url, "engine": stats, "modules": modules}))


def cmd_status(rb: RackBridge):
    stats = rb.get_stats()
    modules = rb.get_module_ids()
    cables = rb.list_cables()

    print(toons.dumps({
        "connected": True, "url": rb.url, "engine": stats,
        "moduleCount": len(modules), "cableCount": len(cables), "modules": modules,
    }))


def cmd_call(rb: RackBridge, method: str, params_json: str | None):
    params = json.loads(params_json) if params_json else {}
    result = rb.call(method, params)
    print(toons.dumps(result))


def main():
    if len(sys.argv) < 2 or sys.argv[1] in ("-h", "--help", "help"):
        print(__doc__.strip())
        sys.exit(0)

    cmd = sys.argv[1]

    if cmd == "discover":
        with RackBridge() as rb:
            cmd_discover(rb)
    elif cmd == "status":
        with RackBridge() as rb:
            cmd_status(rb)
    elif cmd == "call":
        if len(sys.argv) < 3:
            print("Usage: uv run rackbridge.py call METHOD [JSON_PARAMS]", file=sys.stderr)
            sys.exit(1)
        method = sys.argv[2]
        params_json = sys.argv[3] if len(sys.argv) > 3 else None
        with RackBridge() as rb:
            cmd_call(rb, method, params_json)
    else:
        print(f"Unknown command: {cmd}", file=sys.stderr)
        print(__doc__.strip(), file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main()
