"""Build a VCO → VCF → VCA chain using batch for atomic wiring.

The entire chain is created as a single undo step — one Ctrl+Z in Rack undoes everything.
"""

from rackbridge import RackBridge

with RackBridge() as rb:
    print("Connected to Rack")

    # Find the rightmost module to place the chain next to
    modules = rb.list_modules()
    if modules:
        rightmost = max(modules, key=lambda m: m["position"]["x"] + m["size"]["width"])
        vco = rb.add_module_next_to("Fundamental", "VCO", rightmost["id"])
    else:
        vco = rb.add_module("Fundamental", "VCO")

    # Chain each module tightly next to the previous one
    vcf = rb.add_module_next_to("Fundamental", "VCF", vco["id"])
    vca = rb.add_module_next_to("Fundamental", "VCA-1", vcf["id"])

    # Wire everything up and set VCF cutoff in one batch (single undo step)
    result = rb.batch([
        # Cable VCO SAW output (port 2) → VCF audio IN (port 3)
        {
            "method": "cable.add",
            "params": {
                "outputModuleId": vco["id"],
                "outputPortId": 2,
                "inputModuleId": vcf["id"],
                "inputPortId": 3,
            },
        },
        # Cable VCF LPF output (port 0) → VCA IN (port 1)
        {
            "method": "cable.add",
            "params": {
                "outputModuleId": vcf["id"],
                "outputPortId": 0,
                "inputModuleId": vca["id"],
                "inputPortId": 1,
            },
        },
        # Set VCF cutoff (param 0) to ~2 kHz range
        {
            "method": "param.set",
            "params": {"moduleId": vcf["id"], "paramId": 0, "value": 0.5},
        },
    ])

    print(f"VCO id={vco['id']} → VCF id={vcf['id']} → VCA id={vca['id']}")
    print(f"Cables: {result[0]['cableId']}, {result[1]['cableId']}")
    print(f"VCF cutoff set to {result[2]['value']}")
    print("\nChain built — Ctrl+Z in Rack to undo.")
