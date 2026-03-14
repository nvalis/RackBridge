"""RackBridge — Python client for controlling VCV Rack 2 over WebSocket."""

from __future__ import annotations

import json
import threading
from typing import Any

import websocket

from .exceptions import RackBridgeError, TimeoutError, raise_for_error

__all__ = ["RackBridge", "RackBridgeError"]


class RackBridge:
    """Synchronous client for the RackBridge JSON-RPC 2.0 WebSocket API.

    Usage::

        rb = RackBridge()
        rb.connect()
        modules = rb.list_modules()
        rb.close()

    Or as a context manager::

        with RackBridge() as rb:
            modules = rb.list_modules()
    """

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

    # -- Connection lifecycle --------------------------------------------------

    def connect(self) -> None:
        """Open the WebSocket connection."""
        self._ws = websocket.create_connection(self.url, timeout=self.timeout)
        if self.auth_token:
            self._ws.send(json.dumps({"auth": self.auth_token}))

    def close(self) -> None:
        """Close the WebSocket connection."""
        if self._ws:
            self._ws.close()
            self._ws = None

    def __enter__(self) -> RackBridge:
        self.connect()
        return self

    def __exit__(self, *exc: object) -> None:
        self.close()

    # -- Low-level RPC ---------------------------------------------------------

    def _next_id(self) -> int:
        with self._lock:
            self._id_counter += 1
            return self._id_counter

    def call(self, method: str, params: dict[str, Any] | None = None) -> Any:
        """Send a JSON-RPC 2.0 request and return the result.

        Raises the appropriate RackBridgeError subclass on RPC errors.
        """
        if self._ws is None:
            raise RackBridgeError("Not connected — call connect() first", code=0)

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
            raise TimeoutError(f"Timed out waiting for response to {method}")

        response = json.loads(raw)

        if "error" in response:
            err = response["error"]
            raise_for_error(err["code"], err.get("message", "Unknown error"))

        return response.get("result")

    # -- Ping ------------------------------------------------------------------

    def ping(self) -> bool:
        """Ping the server. Returns True if server responds."""
        result = self.call("ping")
        return result.get("pong", False)

    # -- Engine ----------------------------------------------------------------

    def get_stats(self) -> dict[str, Any]:
        """Get engine stats: sampleRate, frame, block, blockFrames."""
        return self.call("engine.getStats")

    def get_module_ids(self) -> list[dict[str, Any]]:
        """Get lightweight list of all modules (id, plugin, model, name, counts)."""
        return self.call("engine.getModuleIds")

    # -- Plugins ---------------------------------------------------------------

    def list_plugins(self) -> list[dict[str, Any]]:
        """List all installed plugins with their models."""
        return self.call("plugin.list")

    # -- Modules ---------------------------------------------------------------

    def add_module(
        self,
        plugin: str,
        model: str,
        position: dict[str, float] | None = None,
    ) -> dict[str, Any]:
        """Add a module to the patch.

        Returns module info including assigned id and position.
        """
        params: dict[str, Any] = {"plugin": plugin, "model": model}
        if position is not None:
            params["position"] = position
        return self.call("module.add", params)

    def add_module_next_to(
        self,
        plugin: str,
        model: str,
        neighbor_id: int,
        side: str = "right",
    ) -> dict[str, Any]:
        """Add a module immediately adjacent to an existing module.

        Args:
            neighbor_id: Module ID to place next to.
            side: "right" (default) or "left".
        """
        neighbor = self.describe_module(neighbor_id)
        nx = neighbor["position"]["x"]
        ny = neighbor["position"]["y"]
        nw = neighbor["size"]["width"]
        if side == "right":
            pos = {"x": nx + nw, "y": ny}
        else:
            # Place to the left — the new module's width isn't known yet,
            # but setModulePosNearest will snap it to the nearest free slot.
            pos = {"x": nx - 1, "y": ny}
        return self.add_module(plugin, model, position=pos)

    def remove_module(self, module_id: int) -> dict[str, Any]:
        """Remove a module from the patch."""
        return self.call("module.remove", {"moduleId": module_id})

    def move_module(
        self, module_id: int, position: dict[str, float]
    ) -> dict[str, Any]:
        """Move a module to a new grid position (HP units)."""
        return self.call("module.move", {"moduleId": module_id, "position": position})

    def bypass_module(self, module_id: int, bypassed: bool) -> dict[str, Any]:
        """Set module bypass state."""
        return self.call(
            "module.bypass", {"moduleId": module_id, "bypassed": bypassed}
        )

    def reset_module(self, module_id: int) -> dict[str, Any]:
        """Reset a module to default state."""
        return self.call("module.reset", {"moduleId": module_id})

    def randomize_module(self, module_id: int) -> dict[str, Any]:
        """Randomize a module's parameters."""
        return self.call("module.randomize", {"moduleId": module_id})

    def list_modules(self) -> list[dict[str, Any]]:
        """List all modules with full detail (position, params, ports)."""
        return self.call("module.list")

    def describe_module(self, module_id: int, summary: bool = False) -> dict[str, Any]:
        """Get detailed info for a single module.

        Args:
            summary: If True, return only named params/ports (much smaller response).
        """
        return self.call("module.describe", {"moduleId": module_id, "summary": summary})

    def get_module_ports(self, module_id: int) -> dict[str, Any]:
        """Get only inputs/outputs for a module (no params). Cheaper than describe_module."""
        return self.call("module.ports", {"moduleId": module_id})

    # -- Cables ----------------------------------------------------------------

    def list_cables(self, module_id: int | None = None) -> list[dict[str, Any]]:
        """List cables, optionally filtered by module."""
        params: dict[str, Any] = {}
        if module_id is not None:
            params["moduleId"] = module_id
        return self.call("cable.list", params)

    def add_cable(
        self,
        output_module_id: int,
        output_port_id: int,
        input_module_id: int,
        input_port_id: int,
    ) -> dict[str, Any]:
        """Connect an output port to an input port. Returns cable info with cableId."""
        return self.call(
            "cable.add",
            {
                "outputModuleId": output_module_id,
                "outputPortId": output_port_id,
                "inputModuleId": input_module_id,
                "inputPortId": input_port_id,
            },
        )

    def remove_cable(self, cable_id: int) -> dict[str, Any]:
        """Remove a cable by its ID."""
        return self.call("cable.remove", {"cableId": cable_id})

    # -- Cable Signal Monitoring -----------------------------------------------

    def get_cable_signal(
        self,
        cable_id: int,
        channel: int = 0,
    ) -> dict[str, Any]:
        """Get the instantaneous voltage on a cable.

        Args:
            cable_id: Cable ID (from list_cables()).
            channel: Polyphony channel (default 0). Use -1 for all channels.

        Returns dict with cableId, outputModuleId, outputPortId,
        inputModuleId, inputPortId, channels, voltages.
        """
        return self.call(
            "cable.getSignal",
            {"cableId": cable_id, "channel": channel},
        )

    def get_cable_average(
        self,
        cable_id: int,
        duration: float = 1.0,
        channel: int = 0,
    ) -> dict[str, Any]:
        """Get the average voltage on a cable over a time window.

        Blocks until samples are collected (duration + up to 2s overhead).

        Args:
            cable_id: Cable ID (from list_cables()).
            duration: Averaging window in seconds (default 1.0, max 30.0).
            channel: Polyphony channel (default 0).

        Returns dict with cableId, average, rms, min, max, samples.
        """
        return self.call(
            "cable.getAverage",
            {"cableId": cable_id, "duration": duration, "channel": channel},
        )

    def get_cable_fft(
        self,
        cable_id: int,
        duration: float = 0.1,
        fft_size: int | None = None,
        channel: int = 0,
    ) -> dict[str, Any]:
        """Get a Fourier transform of the signal on a cable.

        Blocks until samples are collected. Uses a Hann window and
        returns single-sided magnitude spectrum.

        Args:
            cable_id: Cable ID (from list_cables()).
            duration: Collection window in seconds (default 0.1).
                Used to compute fftSize if not specified.
            fft_size: Explicit FFT size in samples (max 131072).
                If None, computed as duration * sampleRate.
            channel: Polyphony channel (default 0).

        Returns dict with cableId, fftSize, sampleRate, frequencyResolution,
        peakFrequency, peakMagnitude, peakMagnitudeDb, frequencies,
        magnitudes, magnitudesDb.
        """
        params: dict[str, Any] = {
            "cableId": cable_id,
            "duration": duration,
            "channel": channel,
        }
        if fft_size is not None:
            params["fftSize"] = fft_size
        return self.call("cable.getFFT", params)

    # -- Parameters ------------------------------------------------------------

    def get_param(self, module_id: int, param_id: int) -> dict[str, Any]:
        """Get a parameter's value and metadata."""
        return self.call("param.get", {"moduleId": module_id, "paramId": param_id})

    def set_param(
        self, module_id: int, param_id: int | str, value: float
    ) -> dict[str, Any]:
        """Set a parameter's value. Returns new and old value.

        param_id can be an integer index or a string name (case-insensitive).
        """
        key = "param" if isinstance(param_id, str) else "paramId"
        return self.call(
            "param.set",
            {"moduleId": module_id, key: param_id, "value": value},
        )

    def param_to_normalized(
        self, module_id: int, param_id: int, display_value: float
    ) -> dict[str, Any]:
        """Convert a display-unit value to a normalized param value.

        Useful when you know the desired value in physical units (e.g. Hz)
        but need the normalized [minValue, maxValue] value for param.set.
        """
        return self.call(
            "param.toNormalized",
            {"moduleId": module_id, "paramId": param_id, "displayValue": display_value},
        )

    # -- Ports -----------------------------------------------------------------

    def get_voltage(
        self,
        module_id: int,
        port_type: str,
        port_id: int,
        channels: int = 1,
    ) -> dict[str, Any]:
        """Read voltage(s) from a port.

        Args:
            port_type: "input" or "output"
            channels: Number of polyphony channels to read (default 1).
        """
        return self.call(
            "port.getVoltage",
            {
                "moduleId": module_id,
                "type": port_type,
                "portId": port_id,
                "channels": channels,
            },
        )

    # -- Batch -----------------------------------------------------------------

    def batch(self, ops: list[dict[str, Any]]) -> list[Any]:
        """Execute multiple operations as a single atomic undo step.

        Each op is ``{"method": "...", "params": {...}}``.
        Use ``"$N.field"`` strings in params to reference results from earlier ops.
        """
        return self.call("batch", {"ops": ops})

    # -- Ports -----------------------------------------------------------------

    def get_connections(self, module_id: int) -> dict[str, Any]:
        """Get a map of connected ports for a module.

        Returns {inputs: {portId → cableId}, outputs: {portId → [cableId]}}.
        Useful for checking which ports are occupied before cable.add.
        """
        return self.call("port.getConnections", {"moduleId": module_id})

    # -- Patch -----------------------------------------------------------------

    def list_patch(self) -> dict[str, Any]:
        """Get full patch state: path, sampleRate, modules, cables."""
        return self.call("patch.list")

    def patch_summary(self) -> list[dict[str, Any]]:
        """Get lightweight patch overview: [{id, plugin, model, position, size, connectedInputs, connectedOutputs}].

        Much smaller than list_patch — no params or port lists.
        Good for layout work and spotting orphan modules.
        """
        return self.call("patch.summary")

    def patch_positions(self) -> dict[str, dict[str, float]]:
        """Get a map of moduleId → {x, y, width, height} for all modules.

        Useful for verifying positions after batch moves.
        """
        return self.call("patch.positions")

    def rack_info(self) -> dict[str, Any]:
        """Get coordinate system documentation for the rack grid."""
        return self.call("rack.info")

    def save_patch(self, path: str) -> dict[str, Any]:
        """Save the current patch to a file."""
        return self.call("patch.save", {"path": path})

    def load_patch(self, path: str) -> dict[str, Any]:
        """Load a patch from a file."""
        return self.call("patch.load", {"path": path})
