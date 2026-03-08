"""CLI entry point for RackBridge.

Usage:
    python -m rackbridge discover              Show API schema + current patch summary
    python -m rackbridge status                Connection test + patch overview
    python -m rackbridge call METHOD [JSON]    Execute a single RPC method
"""

from __future__ import annotations

import json
import sys

from . import RackBridge
from .exceptions import RackBridgeError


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


def cmd_discover(rb: RackBridge):
    """Print API schema and current patch summary."""
    try:
        modules = rb.get_module_ids()
        stats = rb.get_stats()
    except RackBridgeError:
        modules = []
        stats = {}

    print(json.dumps({"api": API_SCHEMA, "connection": rb.url, "engine": stats, "modules": modules}, indent=2))


def cmd_status(rb: RackBridge):
    """Print connection status and patch overview."""
    stats = rb.get_stats()
    modules = rb.get_module_ids()
    cables = rb.list_cables()

    print(json.dumps({
        "connected": True, "url": rb.url, "engine": stats,
        "moduleCount": len(modules), "cableCount": len(cables), "modules": modules,
    }, indent=2))


def cmd_call(rb: RackBridge, method: str, params_json: str | None):
    """Execute a single RPC call and print the result."""
    params = json.loads(params_json) if params_json else {}
    result = rb.call(method, params)
    print(json.dumps(result, indent=2))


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
            print("Usage: python -m rackbridge call METHOD [JSON_PARAMS]", file=sys.stderr)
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
