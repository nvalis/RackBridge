"""Analyze all cables in the current patch to understand signal flow."""

from rackbridge import RackBridge

with RackBridge(timeout=30.0) as rb:
    stats = rb.get_stats()
    sr = stats["sampleRate"]
    print(f"Sample rate: {sr} Hz\n")

    # Get all modules
    modules = rb.get_module_ids()
    mod_map = {}
    for m in modules:
        mod_map[m["id"]] = m
        print(f"Module {m['id']}: {m['plugin']}/{m['model']} ({m['name']})"
              f"  [{m['numInputs']} in, {m['numOutputs']} out, {m['numParams']} params]")
    print()

    # Get detailed module info (params, port names)
    print("=== Module Details ===\n")
    for m in modules:
        desc = rb.describe_module(m["id"])
        print(f"--- {desc['plugin']}/{desc['model']} ({desc['name']}) [id={desc['id']}] ---")
        if desc["params"]:
            for p in desc["params"]:
                print(f"  Param {p['paramId']}: {p['name']} = {p['displayValue']}{p['unit']}")
        for inp in desc["inputs"]:
            conn = "CONNECTED" if inp["connected"] else "open"
            print(f"  Input  {inp['portId']}: {inp['name']} [{conn}, {inp['channels']}ch]")
        for out in desc["outputs"]:
            conn = "CONNECTED" if out["connected"] else "open"
            print(f"  Output {out['portId']}: {out['name']} [{conn}, {out['channels']}ch]")
        print()

    # Get all cables
    cables = rb.list_cables()
    print(f"=== Cable Analysis ({len(cables)} cables) ===\n")

    for cable in cables:
        cid = cable["cableId"]
        out_mod = mod_map.get(cable["outputModuleId"], {})
        in_mod = mod_map.get(cable["inputModuleId"], {})
        out_name = f"{out_mod.get('name', '?')}:{cable['outputPortId']}"
        in_name = f"{in_mod.get('name', '?')}:{cable['inputPortId']}"

        # Get instantaneous signal
        sig = rb.get_cable_signal(cid)
        v = sig["voltages"][0]

        # Get short average (0.1s) for quick stats
        avg = rb.get_cable_average(cid, duration=0.1)

        # Get FFT (4096 samples for decent resolution)
        fft = rb.get_cable_fft(cid, fft_size=4096)

        peak_freq = fft["peakFrequency"]
        peak_db = fft["peakMagnitudeDb"]

        # Classify signal type
        if avg["rms"] < 0.001:
            sig_type = "SILENT"
        elif peak_freq < 1.0:
            sig_type = "DC"
        elif peak_freq < 30:
            sig_type = "LFO/CV"
        elif peak_freq < 20000:
            sig_type = "AUDIO"
        else:
            sig_type = "NOISE/HF"

        # Find top 3 peaks for harmonic analysis
        mags = fft["magnitudes"]
        freqs = fft["frequencies"]
        indexed = sorted(enumerate(mags), key=lambda x: -x[1])
        # skip DC
        top_peaks = [(freqs[i], mags[i]) for i, m in indexed if freqs[i] > 1.0][:5]

        print(f"Cable {cid}: {out_name} -> {in_name}")
        print(f"  Type: {sig_type}  |  Instant: {v:.3f}V  |  Avg: {avg['average']:.3f}V  "
              f"|  RMS: {avg['rms']:.3f}V  |  Range: [{avg['min']:.3f}, {avg['max']:.3f}]V")
        print(f"  Peak: {peak_freq:.1f} Hz ({peak_db:.1f} dB)")
        if top_peaks:
            harmonics = "  Top freqs: " + ", ".join(
                f"{f:.1f}Hz ({m:.3f})" for f, m in top_peaks
            )
            print(harmonics)
        print()
