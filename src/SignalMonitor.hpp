#pragma once

#include <nlohmann/json.hpp>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <vector>

using json = nlohmann::json;

/// Lock-free probe for a single cable.
///
/// Lifecycle (thread safety by state machine):
///   1. WS thread sets config fields, then sets state = ARMING
///   2. Audio thread sees ARMING, calls initBuffer(), sets state = ACTIVE
///   3. Audio thread writes samples while ACTIVE, sets state = DONE when finished
///   4. WS thread reads results only when state == DONE (audio thread no longer writes)
///   5. WS thread sets state = IDLE to release the slot
///
/// This avoids any mutex on the audio thread path.
struct CableProbe {
	enum State : int { IDLE = 0, ARMING = 1, ACTIVE = 2, DONE = 3 };
	std::atomic<int> state{IDLE};

	// Config — written by WS thread before setting ARMING, read by audio thread after
	int64_t cableId = -1;
	int64_t outputModuleId = -1;
	int outputPortId = -1;
	int channel = 0;
	size_t targetAvgSamples = 0;
	size_t targetFftSamples = 0;

	// Buffer — allocated by audio thread in initBuffer(), written only by audio thread
	std::vector<float> buffer;
	size_t writePos = 0;
	size_t samplesCollected = 0;
	double sum = 0.0;
	size_t avgCount = 0;
	bool avgDone = false;
	bool fftDone = false;

	/// Called by audio thread when state transitions from ARMING to ACTIVE.
	void initBuffer() {
		size_t bufSize = std::max(targetAvgSamples, targetFftSamples);
		if (bufSize == 0) bufSize = 1;
		buffer.resize(bufSize);
		std::fill(buffer.begin(), buffer.end(), 0.f);
		writePos = 0;
		samplesCollected = 0;
		sum = 0.0;
		avgCount = 0;
		avgDone = (targetAvgSamples == 0);
		fftDone = (targetFftSamples == 0);
	}

	/// Called by audio thread each sample while ACTIVE. Returns true when collection is complete.
	bool pushSample(float v) {
		buffer[writePos] = v;
		writePos = (writePos + 1) % buffer.size();
		samplesCollected++;

		if (!avgDone) {
			sum += v;
			avgCount++;
			if (avgCount >= targetAvgSamples)
				avgDone = true;
		}

		if (!fftDone) {
			if (samplesCollected >= targetFftSamples)
				fftDone = true;
		}

		return avgDone && fftDone;
	}

	/// Read results — only safe to call when state == DONE.
	double getAverage() const {
		if (avgCount == 0) return 0.0;
		return sum / static_cast<double>(avgCount);
	}

	std::vector<float> getSamples(size_t n) const {
		std::vector<float> out(n);
		size_t available = std::min(n, buffer.size());
		for (size_t i = 0; i < available; i++) {
			size_t idx = (writePos + buffer.size() - available + i) % buffer.size();
			out[i] = buffer[idx];
		}
		return out;
	}
};

/// Manages signal probes for cables.
///
/// Audio thread path is completely lock-free: it iterates fixed-size probe slots,
/// checks atomic state, reads/writes buffer data that no other thread touches
/// while the probe is ACTIVE.
///
/// WS thread uses a mutex only for arming and reading results (never contends
/// with the audio thread since they operate in different states).
class SignalMonitor {
	static constexpr int MAX_PROBES = 16;
	CableProbe probes[MAX_PROBES];

	// Mutex protects only WS-thread operations (arm/read/remove).
	// Audio thread never takes this mutex.
	std::mutex wsMutex;

	int findSlot(int64_t cableId) {
		for (int i = 0; i < MAX_PROBES; i++) {
			if (probes[i].cableId == cableId && probes[i].state.load(std::memory_order_relaxed) != CableProbe::IDLE)
				return i;
		}
		return -1;
	}

	int findFreeSlot() {
		for (int i = 0; i < MAX_PROBES; i++) {
			if (probes[i].state.load(std::memory_order_relaxed) == CableProbe::IDLE)
				return i;
		}
		return -1;
	}

public:
	/// Arm a probe for average collection. Called from WS thread.
	bool armAverage(int64_t cableId, int64_t outputModuleId, int outputPortId,
	                int channel, size_t numSamples) {
		std::lock_guard<std::mutex> lock(wsMutex);
		int slot = findSlot(cableId);
		if (slot < 0) slot = findFreeSlot();
		if (slot < 0) return false;  // no free slots

		auto& p = probes[slot];
		int st = p.state.load(std::memory_order_relaxed);
		if (st != CableProbe::IDLE && st != CableProbe::DONE)
			return false;  // slot is busy

		p.cableId = cableId;
		p.outputModuleId = outputModuleId;
		p.outputPortId = outputPortId;
		p.channel = channel;
		p.targetAvgSamples = numSamples;
		p.targetFftSamples = 0;
		p.state.store(CableProbe::ARMING, std::memory_order_release);
		return true;
	}

	/// Arm a probe for FFT collection. Called from WS thread.
	bool armFft(int64_t cableId, int64_t outputModuleId, int outputPortId,
	            int channel, size_t numSamples) {
		std::lock_guard<std::mutex> lock(wsMutex);
		int slot = findSlot(cableId);
		if (slot < 0) slot = findFreeSlot();
		if (slot < 0) return false;

		auto& p = probes[slot];
		int st = p.state.load(std::memory_order_relaxed);
		if (st != CableProbe::IDLE && st != CableProbe::DONE)
			return false;

		p.cableId = cableId;
		p.outputModuleId = outputModuleId;
		p.outputPortId = outputPortId;
		p.channel = channel;
		p.targetAvgSamples = 0;
		p.targetFftSamples = numSamples;
		p.state.store(CableProbe::ARMING, std::memory_order_release);
		return true;
	}

	/// Called from the audio thread every sample. Completely lock-free.
	template<typename VoltageFunc>
	void processSample(VoltageFunc getVoltage) {
		for (int i = 0; i < MAX_PROBES; i++) {
			int st = probes[i].state.load(std::memory_order_acquire);

			if (st == CableProbe::ARMING) {
				// Transition: allocate buffer and start collecting
				probes[i].initBuffer();
				probes[i].state.store(CableProbe::ACTIVE, std::memory_order_release);
				st = CableProbe::ACTIVE;
			}

			if (st == CableProbe::ACTIVE) {
				float v = getVoltage(probes[i].outputModuleId,
				                     probes[i].outputPortId,
				                     probes[i].channel);
				bool done = probes[i].pushSample(v);
				if (done) {
					probes[i].state.store(CableProbe::DONE, std::memory_order_release);
				}
			}
		}
	}

	/// Check if any probes are actively collecting. Lock-free.
	bool hasActiveProbes() const {
		for (int i = 0; i < MAX_PROBES; i++) {
			int st = probes[i].state.load(std::memory_order_relaxed);
			if (st == CableProbe::ARMING || st == CableProbe::ACTIVE)
				return true;
		}
		return false;
	}

	/// Get average result. Called from WS thread. Only reads data when probe is DONE.
	json getAverageResult(int64_t cableId) {
		std::lock_guard<std::mutex> lock(wsMutex);
		int slot = findSlot(cableId);
		if (slot < 0)
			return {{"__rpc_error", true}, {"code", -6}, {"message", "No probe for cable " + std::to_string(cableId)}};

		auto& probe = probes[slot];
		int st = probe.state.load(std::memory_order_acquire);

		if (st == CableProbe::ARMING || st == CableProbe::ACTIVE)
			return {{"ready", false}, {"samplesCollected", static_cast<int64_t>(probe.avgCount)},
			        {"samplesNeeded", static_cast<int64_t>(probe.targetAvgSamples)}};

		if (st != CableProbe::DONE)
			return {{"__rpc_error", true}, {"code", -6}, {"message", "Probe not active for cable " + std::to_string(cableId)}};

		// DONE — audio thread is no longer writing, safe to read
		double avg = probe.getAverage();
		size_t n = probe.targetAvgSamples;
		auto samples = probe.getSamples(n);

		double sumSq = 0.0;
		float minVal = samples[0], maxVal = samples[0];
		for (float s : samples) {
			sumSq += static_cast<double>(s) * s;
			if (s < minVal) minVal = s;
			if (s > maxVal) maxVal = s;
		}
		double rms = std::sqrt(sumSq / n);

		// Classify signal type for easy interpretation
		std::string classification;
		float range = maxVal - minVal;
		if (rms < 0.01)
			classification = "silent";
		else if (range < 0.01f)
			classification = "dc";
		else if (minVal >= -0.1f && maxVal > 0.5f && avg < maxVal * 0.6)
			classification = "clock/trigger";  // unipolar pulsing (0 to +V)
		else if (rms > 0.3 && range > 1.0f)
			classification = "audio";
		else
			classification = "cv";  // slow-moving or bipolar CV

		return {
			{"ready", true},
			{"cableId", cableId},
			{"average", avg},
			{"rms", rms},
			{"min", minVal},
			{"max", maxVal},
			{"samples", static_cast<int64_t>(n)},
			{"classification", classification}
		};
	}

	/// Get FFT result. Called from WS thread. Only reads data when probe is DONE.
	json getFftResult(int64_t cableId, float sampleRate) {
		std::lock_guard<std::mutex> lock(wsMutex);
		int slot = findSlot(cableId);
		if (slot < 0)
			return {{"__rpc_error", true}, {"code", -6}, {"message", "No probe for cable " + std::to_string(cableId)}};

		auto& probe = probes[slot];
		int st = probe.state.load(std::memory_order_acquire);

		if (st == CableProbe::ARMING || st == CableProbe::ACTIVE)
			return {{"ready", false}, {"samplesCollected", static_cast<int64_t>(probe.samplesCollected)},
			        {"samplesNeeded", static_cast<int64_t>(probe.targetFftSamples)}};

		if (st != CableProbe::DONE)
			return {{"__rpc_error", true}, {"code", -6}, {"message", "Probe not active for cable " + std::to_string(cableId)}};

		size_t N = probe.targetFftSamples;
		auto samples = probe.getSamples(N);

		// Apply Hann window
		for (size_t i = 0; i < N; i++) {
			double w = 0.5 * (1.0 - std::cos(2.0 * M_PI * i / (N - 1)));
			samples[i] *= static_cast<float>(w);
		}

		// Compute DFT (only positive frequencies: bins 0..N/2)
		size_t numBins = N / 2 + 1;
		std::vector<double> magnitudes(numBins);
		std::vector<double> frequencies(numBins);
		double freqResolution = sampleRate / static_cast<double>(N);

		for (size_t k = 0; k < numBins; k++) {
			double re = 0.0, im = 0.0;
			for (size_t n = 0; n < N; n++) {
				double angle = 2.0 * M_PI * k * n / N;
				re += samples[n] * std::cos(angle);
				im -= samples[n] * std::sin(angle);
			}
			double mag = std::sqrt(re * re + im * im) / N;
			if (k > 0 && k < N / 2) mag *= 2.0;
			magnitudes[k] = mag;
			frequencies[k] = k * freqResolution;
		}

		// Convert magnitudes to dB
		std::vector<double> magnitudesDb(numBins);
		for (size_t k = 0; k < numBins; k++) {
			if (magnitudes[k] > 1e-12)
				magnitudesDb[k] = 20.0 * std::log10(magnitudes[k]);
			else
				magnitudesDb[k] = -240.0;
		}

		// Find peak frequency (skip DC bin)
		size_t peakBin = 1;
		double peakMag = magnitudes[1];
		for (size_t k = 2; k < numBins; k++) {
			if (magnitudes[k] > peakMag) {
				peakMag = magnitudes[k];
				peakBin = k;
			}
		}

		return {
			{"ready", true},
			{"cableId", cableId},
			{"fftSize", static_cast<int64_t>(N)},
			{"sampleRate", sampleRate},
			{"frequencyResolution", freqResolution},
			{"peakFrequency", frequencies[peakBin]},
			{"peakMagnitude", magnitudes[peakBin]},
			{"peakMagnitudeDb", magnitudesDb[peakBin]},
			{"frequencies", frequencies},
			{"magnitudes", magnitudes},
			{"magnitudesDb", magnitudesDb}
		};
	}

	/// Release a probe slot. Called from WS thread.
	void removeProbe(int64_t cableId) {
		std::lock_guard<std::mutex> lock(wsMutex);
		int slot = findSlot(cableId);
		if (slot >= 0)
			probes[slot].state.store(CableProbe::IDLE, std::memory_order_release);
	}

	/// Release all probe slots.
	void clear() {
		std::lock_guard<std::mutex> lock(wsMutex);
		for (int i = 0; i < MAX_PROBES; i++)
			probes[i].state.store(CableProbe::IDLE, std::memory_order_release);
	}
};
