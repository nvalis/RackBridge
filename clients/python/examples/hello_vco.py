"""Add a VCO to Rack and read its parameters."""

from rackbridge import RackBridge

with RackBridge() as rb:
    print("Connected to Rack")
    print(f"Engine: {rb.get_stats()}")

    # Add a Fundamental VCO-1 next to the rightmost existing module
    modules = rb.list_modules()
    if modules:
        rightmost = max(modules, key=lambda m: m["position"]["x"] + m["size"]["width"])
        vco = rb.add_module_next_to("Fundamental", "VCO", rightmost["id"])
    else:
        vco = rb.add_module("Fundamental", "VCO")
    print(f"\nAdded VCO: id={vco['id']} at position ({vco['position']['x']}, {vco['position']['y']})")

    # Read all its parameters
    info = rb.describe_module(vco["id"])
    print(f"\n{info['name']} — {len(info['params'])} params, {len(info['inputs'])} inputs, {len(info['outputs'])} outputs")

    for p in info["params"]:
        print(f"  param {p['paramId']:2d}: {p['name']:>12s} = {p['displayValue']}")

    for port in info["outputs"]:
        v = rb.get_voltage(vco["id"], "output", port["portId"])
        volts = f"{v['voltages'][0]:.3f}V" if v["voltages"] else "—"
        print(f"  output {port['portId']}: {port['name']:>12s} — {volts}")

    print("\nDone — Ctrl+Z in Rack to undo.")
