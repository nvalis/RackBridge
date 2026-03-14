#include "BridgeServer.hpp"
#include <rack.hpp>
#include <tag.hpp>
#include <algorithm>
#include <chrono>
#include <thread>

using namespace rack;

BridgeServer::~BridgeServer() {
	stop();
}

void BridgeServer::start(uint16_t port, const std::string& bindAddr) {
	stop();

	// Capture the APP context so WS thread callbacks can use it
	rackContext = contextGet();

	registerRpcs();

	rtc::WebSocketServer::Configuration config;
	config.port = port;
	config.bindAddress = bindAddr;

	try {
		server = std::make_unique<rtc::WebSocketServer>(config);
	} catch (const std::exception& e) {
		WARN("BridgeServer: failed to start on %s:%d — %s", bindAddr.c_str(), port, e.what());
		return;
	}

	server->onClient([this](std::shared_ptr<rtc::WebSocket> ws) {
		onClient(ws);
	});

	currentPort = port;
	currentBindAddr = bindAddr;
	running = true;
	INFO("BridgeServer: listening on %s:%d", bindAddr.c_str(), port);
}

void BridgeServer::stop() {
	if (!running)
		return;

	// Close all clients
	{
		std::lock_guard<std::mutex> lock(clientsMutex);
		for (auto& ws : clients) {
			try {
				ws->close();
			} catch (...) {}
		}
		clients.clear();
		authenticatedClients.clear();
	}

	// Stop server
	if (server) {
		server->stop();
		server.reset();
	}

	running = false;
	INFO("BridgeServer: stopped");
}

bool BridgeServer::isRunning() const {
	return running;
}

int BridgeServer::clientCount() const {
	std::lock_guard<std::mutex> lock(clientsMutex);
	return static_cast<int>(clients.size());
}

uint16_t BridgeServer::getPort() const {
	return currentPort;
}

std::string BridgeServer::getBindAddr() const {
	return currentBindAddr;
}

void BridgeServer::setAuthToken(const std::string& token) {
	std::lock_guard<std::mutex> lock(clientsMutex);
	authToken = token;
}

std::string BridgeServer::getAuthToken() const {
	std::lock_guard<std::mutex> lock(clientsMutex);
	return authToken;
}

void BridgeServer::disconnectAll() {
	std::lock_guard<std::mutex> lock(clientsMutex);
	for (auto& ws : clients) {
		try {
			ws->close();
		} catch (...) {}
	}
	clients.clear();
	authenticatedClients.clear();
	INFO("BridgeServer: disconnected all clients");
}

void BridgeServer::onClient(std::shared_ptr<rtc::WebSocket> ws) {
	// Ensure Rack context is set on the WS thread
	if (rackContext)
		contextSet(rackContext);

	{
		std::lock_guard<std::mutex> lock(clientsMutex);
		clients.insert(ws);
	}
	INFO("BridgeServer: client connected (%d total)", clientCount());

	ws->onMessage([this, ws](auto data) {
		if (auto* msg = std::get_if<std::string>(&data)) {
			// Check if auth is required
			std::string token;
			bool isAuthenticated;
			{
				std::lock_guard<std::mutex> lock(clientsMutex);
				token = authToken;
				isAuthenticated = authenticatedClients.count(ws) > 0;
			}

			if (!token.empty() && !isAuthenticated) {
				// First message must be {"auth": "token"}
				try {
					json authMsg = json::parse(*msg);
					if (authMsg.is_object() && authMsg.contains("auth")
						&& authMsg["auth"].is_string()
						&& authMsg["auth"].get<std::string>() == token) {
						{
							std::lock_guard<std::mutex> lock(clientsMutex);
							authenticatedClients.insert(ws);
						}
						ws->send(json({{"authenticated", true}}).dump());
						return;
					}
				} catch (...) {}

				// Auth failed
				json err = {
					{"jsonrpc", "2.0"},
					{"id", nullptr},
					{"error", {{"code", -7}, {"message", "Unauthorized: auth required"}}}
				};
				ws->send(err.dump());
				return;
			}

			std::string response = rpcHandler.handleMessage(*msg);
			messageCount.fetch_add(1, std::memory_order_relaxed);
			if (!response.empty()) {
				ws->send(response);
			}
		}
	});

	ws->onClosed([this, ws]() {
		{
			std::lock_guard<std::mutex> lock(clientsMutex);
			clients.erase(ws);
			authenticatedClients.erase(ws);
		}
		INFO("BridgeServer: client disconnected (%d remaining)", clientCount());
	});

	ws->onError([this, ws](std::string error) {
		WARN("BridgeServer: client error — %s", error.c_str());
		{
			std::lock_guard<std::mutex> lock(clientsMutex);
			clients.erase(ws);
			authenticatedClients.erase(ws);
		}
	});
}

// --- RPC method registration ---

static json rpcError(int code, const std::string& message) {
	return {{"__rpc_error", true}, {"code", code}, {"message", message}};
}

void BridgeServer::registerRpcs() {

	// engine.getStats
	rpcHandler.registerMethod("engine.getStats", [this](const json& params) -> json {
		contextSet(rackContext);
		return {
			{"sampleRate", APP->engine->getSampleRate()},
			{"frame", APP->engine->getFrame()},
			{"block", APP->engine->getBlock()},
			{"blockFrames", APP->engine->getBlockFrames()}
		};
	});

	// engine.getModuleIds
	rpcHandler.registerMethod("engine.getModuleIds", [this](const json& params) -> json {
		contextSet(rackContext);
		std::vector<int64_t> ids = APP->engine->getModuleIds();
		json result = json::array();
		for (int64_t id : ids) {
			engine::Module* mod = APP->engine->getModule(id);
			if (mod) {
				int connectedInputs = 0, connectedOutputs = 0;
				for (auto& p : mod->inputs)  if (p.isConnected()) connectedInputs++;
				for (auto& p : mod->outputs) if (p.isConnected()) connectedOutputs++;
				result.push_back({
					{"id", id},
					{"plugin", mod->model->plugin->slug},
					{"model", mod->model->slug},
					{"name", mod->model->name},
					{"numParams", mod->paramQuantities.size()},
					{"numInputs", mod->inputs.size()},
					{"numOutputs", mod->outputs.size()},
					{"connectedInputs", connectedInputs},
					{"connectedOutputs", connectedOutputs}
				});
			}
		}
		return result;
	});

	// plugin.list
	rpcHandler.registerMethod("plugin.list", [this](const json& params) -> json {
		contextSet(rackContext);
		json result = json::array();
		for (auto* p : plugin::plugins) {
			json models = json::array();
			for (auto* m : p->models) {
				json tags = json::array();
				for (int tagId : m->tagIds) {
					tags.push_back(tag::getTag(tagId));
				}
				models.push_back({
					{"slug", m->slug},
					{"name", m->name},
					{"description", m->description},
					{"tags", tags}
				});
			}
			result.push_back({
				{"slug", p->slug},
				{"name", p->name},
				{"models", models}
			});
		}
		return result;
	});

	// plugin.search — {query?, tag?, plugin?, limit?}
	rpcHandler.registerMethod("plugin.search", [this](const json& params) -> json {
		contextSet(rackContext);

		std::string queryLower, tagLower, pluginFilter;
		int limit = params.value("limit", 0); // 0 = no limit

		if (params.contains("query")) {
			queryLower = params["query"].get<std::string>();
			std::transform(queryLower.begin(), queryLower.end(), queryLower.begin(), ::tolower);
		}
		if (params.contains("tag")) {
			tagLower = params["tag"].get<std::string>();
			std::transform(tagLower.begin(), tagLower.end(), tagLower.begin(), ::tolower);
		}
		if (params.contains("plugin"))
			pluginFilter = params["plugin"].get<std::string>();

		json result = json::array();

		for (auto* p : plugin::plugins) {
			if (!pluginFilter.empty() && p->slug != pluginFilter)
				continue;
			for (auto* m : p->models) {
				// Tag filter: any tag must match
				if (!tagLower.empty()) {
					bool tagMatch = false;
					for (int tagId : m->tagIds) {
						std::string t = tag::getTag(tagId);
						std::transform(t.begin(), t.end(), t.begin(), ::tolower);
						if (t.find(tagLower) != std::string::npos) { tagMatch = true; break; }
					}
					if (!tagMatch) continue;
				}
				// Query filter: substring match against name, slug, description
				if (!queryLower.empty()) {
					auto toLower = [](std::string s) {
						std::transform(s.begin(), s.end(), s.begin(), ::tolower);
						return s;
					};
					bool hit = toLower(m->name).find(queryLower) != std::string::npos
					        || toLower(m->slug).find(queryLower) != std::string::npos
					        || toLower(m->description).find(queryLower) != std::string::npos;
					if (!hit) continue;
				}
				// Build tags array
				json tags = json::array();
				for (int tagId : m->tagIds)
					tags.push_back(tag::getTag(tagId));
				result.push_back({
					{"plugin", p->slug},
					{"model", m->slug},
					{"name", m->name},
					{"description", m->description},
					{"tags", tags}
				});
				if (limit > 0 && static_cast<int>(result.size()) >= limit)
					goto done;
			}
		}
		done:
		return result;
	});

	// param.get — {moduleId, paramId}
	rpcHandler.registerMethod("param.get", [this](const json& params) -> json {
		contextSet(rackContext);
		int64_t moduleId = params.at("moduleId").get<int64_t>();
		int paramId = params.at("paramId").get<int>();

		engine::Module* mod = APP->engine->getModule(moduleId);
		if (!mod)
			return rpcError(-1, "Module not found: " + std::to_string(moduleId));

		if (paramId < 0 || paramId >= static_cast<int>(mod->paramQuantities.size()))
			return rpcError(-5, "Invalid paramId: " + std::to_string(paramId));

		engine::ParamQuantity* pq = mod->paramQuantities[paramId];
		return {
			{"value", pq->getValue()},
			{"minValue", pq->getMinValue()},
			{"maxValue", pq->getMaxValue()},
			{"defaultValue", pq->getDefaultValue()},
			{"name", pq->getLabel()},
			{"unit", pq->getUnit()},
			{"displayValue", pq->getDisplayValueString()}
		};
	});

	// port.getVoltage — {moduleId, type: "input"|"output", portId, channels? (default: 1)}
	rpcHandler.registerMethod("port.getVoltage", [this](const json& params) -> json {
		contextSet(rackContext);
		int64_t moduleId = params.at("moduleId").get<int64_t>();
		std::string type = params.at("type").get<std::string>();
		int portId = params.at("portId").get<int>();
		int channels = params.value("channels", 1);

		engine::Module* mod = APP->engine->getModule(moduleId);
		if (!mod)
			return rpcError(-1, "Module not found: " + std::to_string(moduleId));

		if (type == "input") {
			if (portId < 0 || portId >= static_cast<int>(mod->inputs.size()))
				return rpcError(-5, "Invalid input portId: " + std::to_string(portId));

			auto& port = mod->inputs[portId];
			json voltages = json::array();
			int maxCh = std::min(channels, port.getChannels());
			for (int c = 0; c < maxCh; c++)
				voltages.push_back(port.getVoltage(c));
			return {
				{"connected", port.isConnected()},
				{"channels", port.getChannels()},
				{"voltages", voltages}
			};
		}
		else if (type == "output") {
			if (portId < 0 || portId >= static_cast<int>(mod->outputs.size()))
				return rpcError(-5, "Invalid output portId: " + std::to_string(portId));

			auto& port = mod->outputs[portId];
			json voltages = json::array();
			int maxCh = std::min(channels, port.getChannels());
			for (int c = 0; c < maxCh; c++)
				voltages.push_back(port.getVoltage(c));
			return {
				{"connected", port.isConnected()},
				{"channels", port.getChannels()},
				{"voltages", voltages}
			};
		}
		else {
			return rpcError(-5, "type must be 'input' or 'output'");
		}
	});

	// cable.getSignal — {cableId, channel? (default 0)}
	// Returns the instantaneous voltage on the cable's output port.
	rpcHandler.registerMethod("cable.getSignal", [this](const json& params) -> json {
		contextSet(rackContext);
		int64_t cableId = params.at("cableId").get<int64_t>();
		int channel = params.value("channel", 0);

		engine::Cable* cable = APP->engine->getCable(cableId);
		if (!cable)
			return rpcError(-6, "Cable not found: " + std::to_string(cableId));

		engine::Module* outMod = cable->outputModule;
		int outPortId = cable->outputId;
		if (!outMod)
			return rpcError(-1, "Output module not found for cable " + std::to_string(cableId));

		auto& port = outMod->outputs[outPortId];
		int maxCh = port.getChannels();
		json voltages = json::array();
		if (channel < 0) {
			// Return all channels
			for (int c = 0; c < maxCh; c++)
				voltages.push_back(port.getVoltage(c));
		} else {
			voltages.push_back(port.getVoltage(channel));
		}

		return {
			{"cableId", cableId},
			{"outputModuleId", outMod->id},
			{"outputPortId", outPortId},
			{"inputModuleId", cable->inputModule->id},
			{"inputPortId", cable->inputId},
			{"channels", maxCh},
			{"voltages", voltages}
		};
	});

	// cable.getAverage — {cableId, duration? (seconds, default 1.0), channel? (default 0)}
	// Arms a probe, blocks until samples are collected, returns statistics.
	rpcHandler.registerMethod("cable.getAverage", [this](const json& params) -> json {
		contextSet(rackContext);
		int64_t cableId = params.at("cableId").get<int64_t>();
		float duration = params.value("duration", 1.0f);
		int channel = params.value("channel", 0);

		engine::Cable* cable = APP->engine->getCable(cableId);
		if (!cable)
			return rpcError(-6, "Cable not found: " + std::to_string(cableId));

		engine::Module* outMod = cable->outputModule;
		if (!outMod)
			return rpcError(-1, "Output module not found for cable " + std::to_string(cableId));

		float sampleRate = APP->engine->getSampleRate();
		size_t numSamples = static_cast<size_t>(duration * sampleRate);
		if (numSamples == 0) numSamples = 1;
		// Cap at 30 seconds to prevent excessive memory use
		if (numSamples > static_cast<size_t>(30.0f * sampleRate))
			return rpcError(-32602, "Duration too long (max 30s)");

		if (!signalMonitor->armAverage(cableId, outMod->id, cable->outputId, channel, numSamples))
			return rpcError(-32603, "No free probe slots (max 16 concurrent probes)");

		// Poll until ready (with timeout = duration + 2s)
		auto deadline = std::chrono::steady_clock::now()
			+ std::chrono::milliseconds(static_cast<int>((duration + 2.0f) * 1000));

		while (std::chrono::steady_clock::now() < deadline) {
			json result = signalMonitor->getAverageResult(cableId);
			if (result.contains("ready") && result["ready"].get<bool>()) {
				signalMonitor->removeProbe(cableId);
				return result;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}

		signalMonitor->removeProbe(cableId);
		return rpcError(-32603, "Timeout waiting for average collection");
	});

	// cable.getFFT — {cableId, duration? (seconds, default 0.1), fftSize? (default: auto from duration), channel? (default 0)}
	// Arms a probe, blocks until samples are collected, returns FFT analysis.
	rpcHandler.registerMethod("cable.getFFT", [this](const json& params) -> json {
		contextSet(rackContext);
		int64_t cableId = params.at("cableId").get<int64_t>();
		float duration = params.value("duration", 0.1f);
		int channel = params.value("channel", 0);

		engine::Cable* cable = APP->engine->getCable(cableId);
		if (!cable)
			return rpcError(-6, "Cable not found: " + std::to_string(cableId));

		engine::Module* outMod = cable->outputModule;
		if (!outMod)
			return rpcError(-1, "Output module not found for cable " + std::to_string(cableId));

		float sampleRate = APP->engine->getSampleRate();
		size_t fftSize;
		if (params.contains("fftSize")) {
			fftSize = params["fftSize"].get<size_t>();
		} else {
			fftSize = static_cast<size_t>(duration * sampleRate);
		}
		if (fftSize < 2) fftSize = 2;
		// Cap FFT size at 2^17 = 131072 (~2.7s at 48kHz) to keep computation reasonable
		if (fftSize > 131072)
			return rpcError(-32602, "FFT size too large (max 131072)");

		if (!signalMonitor->armFft(cableId, outMod->id, cable->outputId, channel, fftSize))
			return rpcError(-32603, "No free probe slots (max 16 concurrent probes)");

		// Poll until ready (with timeout = estimated time + 2s)
		float estTime = static_cast<float>(fftSize) / sampleRate;
		auto deadline = std::chrono::steady_clock::now()
			+ std::chrono::milliseconds(static_cast<int>((estTime + 2.0f) * 1000));

		while (std::chrono::steady_clock::now() < deadline) {
			json result = signalMonitor->getFftResult(cableId, sampleRate);
			if (result.contains("ready") && result["ready"].get<bool>()) {
				signalMonitor->removeProbe(cableId);
				return result;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}

		signalMonitor->removeProbe(cableId);
		return rpcError(-32603, "Timeout waiting for FFT collection");
	});

	// UI-thread methods — routed through CommandQueue
	auto uiMethod = [this](const std::string& name) {
		rpcHandler.registerMethod(name, [this, name](const json& params) -> json {
			return commandQueue.enqueue(name, params);
		});
	};

	uiMethod("echo.ui");
	uiMethod("module.add");
	uiMethod("module.remove");
	uiMethod("module.move");
	uiMethod("module.bypass");
	uiMethod("module.reset");
	uiMethod("module.randomize");
	uiMethod("module.list");
	uiMethod("module.describe");
	uiMethod("module.ports");
	uiMethod("cable.list");
	uiMethod("cable.add");
	uiMethod("cable.remove");
	uiMethod("param.set");
	uiMethod("batch");
	uiMethod("patch.list");
	uiMethod("patch.summary");
	uiMethod("patch.positions");
	uiMethod("patch.save");
	uiMethod("patch.load");
	uiMethod("module.getData");
	uiMethod("port.getConnections");

	// rack.info — document coordinate system for AI clients
	rpcHandler.registerMethod("rack.info", [this](const json& params) -> json {
		contextSet(rackContext);
		return {
			{"gridUnit", "HP"},
			{"rowHeightHP", 3},
			{"HP_per_column", 1},
			{"pixelsPerHP", 15.24},
			{"notes", {
				"position.x is in HP columns (1HP = 15.24px)",
				"position.y is in rack rows (1 row = 3U = 45.72px)",
				"y=N+1 places a module directly below y=N",
				"size.width is in HP, size.height is in rack rows (always 1 for standard modules)",
				"To place modules side-by-side: set same y, increment x by size.width",
				"module.add without position auto-places; use position explicitly for layout control"
			}}
		};
	});

	// param.toNormalized — convert a display value to normalized [0,1]
	rpcHandler.registerMethod("param.toNormalized", [this](const json& params) -> json {
		contextSet(rackContext);
		int64_t moduleId = params.at("moduleId").get<int64_t>();
		int paramId = params.at("paramId").get<int>();
		float displayValue = params.at("displayValue").get<float>();

		engine::Module* mod = APP->engine->getModule(moduleId);
		if (!mod)
			return rpcError(-1, "Module not found: " + std::to_string(moduleId));
		if (paramId < 0 || paramId >= static_cast<int>(mod->paramQuantities.size()))
			return rpcError(-5, "Invalid paramId: " + std::to_string(paramId));

		engine::ParamQuantity* pq = mod->paramQuantities[paramId];
		float minV = pq->getMinValue();
		float maxV = pq->getMaxValue();
		float range = maxV - minV;
		float normalized = (range != 0.0f) ? ((displayValue - minV) / range) : 0.0f;
		normalized = std::max(0.0f, std::min(1.0f, normalized));
		// Convert normalized [0,1] to param value
		float paramValue = minV + normalized * range;
		return {
			{"paramId", paramId},
			{"displayValue", displayValue},
			{"value", paramValue},
			{"minValue", minV},
			{"maxValue", maxV}
		};
	});
}
