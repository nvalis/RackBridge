"""Test the cable signal monitoring endpoints."""

from rackbridge import RackBridge

with RackBridge() as rb:
    print("=== Connected to RackBridge ===")
    print(f"Engine stats: {rb.get_stats()}")
    print()

    # List all cables
    cables = rb.list_cables()
    print(f"Found {len(cables)} cable(s)")
    if not cables:
        print("No cables in patch — add some modules and cables first!")
        exit(0)

    for cable in cables:
        print(f"  Cable {cable['cableId']}: "
              f"module {cable['outputModuleId']}:{cable['outputPortId']} -> "
              f"module {cable['inputModuleId']}:{cable['inputPortId']}")
    print()

    # Test each endpoint on the first cable
    cable_id = cables[0]["cableId"]
    print(f"--- Testing on cable {cable_id} ---")
    print()

    # 1. Instantaneous signal
    print("1) cable.getSignal (instantaneous):")
    sig = rb.get_cable_signal(cable_id)
    print(f"   Voltages: {sig['voltages']}")
    print(f"   Channels: {sig['channels']}")
    print()

    # 2. Average over 0.5s
    print("2) cable.getAverage (0.5s window):")
    avg = rb.get_cable_average(cable_id, duration=0.5)
    print(f"   Average: {avg['average']:.6f} V")
    print(f"   RMS:     {avg['rms']:.6f} V")
    print(f"   Min:     {avg['min']:.6f} V")
    print(f"   Max:     {avg['max']:.6f} V")
    print(f"   Samples: {avg['samples']}")
    print()

    # 3. FFT (4096 samples)
    print("3) cable.getFFT (4096-sample FFT):")
    fft = rb.get_cable_fft(cable_id, fft_size=4096)
    print(f"   FFT size:        {fft['fftSize']}")
    print(f"   Sample rate:     {fft['sampleRate']} Hz")
    print(f"   Freq resolution: {fft['frequencyResolution']:.2f} Hz")
    print(f"   Peak frequency:  {fft['peakFrequency']:.2f} Hz")
    print(f"   Peak magnitude:  {fft['peakMagnitude']:.6f}")
    print(f"   Peak mag (dB):   {fft['peakMagnitudeDb']:.2f} dB")
    print(f"   Num freq bins:   {len(fft['frequencies'])}")
    print()

    print("=== All tests passed! ===")
