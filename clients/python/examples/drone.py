"""Simple drone: VCO straight into the Audio output module."""

from rackbridge import RackBridge

with RackBridge() as rb:
    print("Connected to Rack")

    # Add a VCO
    vco = rb.add_module("Fundamental", "VCO")
    print(f"Added VCO (id={vco['id']})")

    # Add Audio module to the right of the VCO
    audio = rb.add_module_next_to("Fundamental", "Audio", vco["id"], side="right")
    print(f"Added Audio (id={audio['id']})")

    # Look up port IDs
    vco_ports = rb.get_module_ports(vco["id"])
    audio_ports = rb.get_module_ports(audio["id"])

    # Find the VCO SAW output
    saw_port = next(p for p in vco_ports["outputs"] if p["name"] == "SAW")

    # Find Audio input port 1 (first input)
    audio_in = audio_ports["inputs"][0]

    # Cable: VCO SAW -> Audio input 1
    cable = rb.add_cable(
        vco["id"], saw_port["portId"],
        audio["id"], audio_in["portId"],
    )
    print(f"Connected VCO SAW -> Audio input (cable {cable['cableId']})")

    print("\nDrone is running. Ctrl+Z in Rack to undo.")
