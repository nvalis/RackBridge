#include "UiHandler.hpp"
#include <rack.hpp>
#include <patch.hpp>
#include <algorithm>
#include <map>
#include <sstream>

using namespace rack;

static json rpcError(int code, const std::string& message) {
	return {{"__rpc_error", true}, {"code", code}, {"message", message}};
}

// Helper: find ModuleWidget by engine module ID
static app::ModuleWidget* findModuleWidget(int64_t moduleId) {
	return APP->scene->rack->getModule(moduleId);
}

/// Resolve a port index: if the JSON value is a string, search by name
/// (case-insensitive). Otherwise use the integer value directly.
static int resolvePortId(const json& val,
                         const std::vector<engine::PortInfo*>& portInfos,
                         int portCount,
                         bool& found) {
	if (val.is_string()) {
		std::string name = val.get<std::string>();
		std::string nameLower = name;
		std::transform(nameLower.begin(), nameLower.end(), nameLower.begin(), ::tolower);
		for (int i = 0; i < static_cast<int>(portInfos.size()) && i < portCount; i++) {
			if (!portInfos[i]) continue;
			std::string pname = portInfos[i]->name;
			std::transform(pname.begin(), pname.end(), pname.begin(), ::tolower);
			if (pname == nameLower) { found = true; return i; }
		}
		found = false;
		return -1;
	}
	found = true;
	return val.get<int>();
}

/// Resolve a param index: if the JSON value is a string, search by name
/// (case-insensitive). Otherwise use the integer value directly.
static int resolveParamId(const json& val,
                          engine::Module* mod,
                          bool& found) {
	if (val.is_string()) {
		std::string name = val.get<std::string>();
		std::string nameLower = name;
		std::transform(nameLower.begin(), nameLower.end(), nameLower.begin(), ::tolower);
		for (int i = 0; i < static_cast<int>(mod->paramQuantities.size()); i++) {
			std::string pname = mod->paramQuantities[i]->getLabel();
			std::transform(pname.begin(), pname.end(), pname.begin(), ::tolower);
			if (pname == nameLower) { found = true; return i; }
		}
		found = false;
		return -1;
	}
	found = true;
	return val.get<int>();
}

// Helper: serialize a single module's info (needs UI thread for widget data)
static json serializeModule(app::ModuleWidget* mw) {
	engine::Module* mod = mw->module;
	math::Vec gridPos = mw->getGridPosition();
	math::Vec gridSize = mw->getGridSize();

	// Params
	json params = json::array();
	for (int i = 0; i < static_cast<int>(mod->paramQuantities.size()); i++) {
		engine::ParamQuantity* pq = mod->paramQuantities[i];
		params.push_back({
			{"paramId", i},
			{"value", pq->getValue()},
			{"minValue", pq->getMinValue()},
			{"maxValue", pq->getMaxValue()},
			{"defaultValue", pq->getDefaultValue()},
			{"name", pq->getLabel()},
			{"unit", pq->getUnit()},
			{"displayValue", pq->getDisplayValueString()}
		});
	}

	// Inputs
	json inputs = json::array();
	for (int i = 0; i < static_cast<int>(mod->inputs.size()); i++) {
		auto& port = mod->inputs[i];
		std::string name;
		if (i < static_cast<int>(mod->inputInfos.size()) && mod->inputInfos[i])
			name = mod->inputInfos[i]->name;
		inputs.push_back({
			{"portId", i},
			{"name", name},
			{"connected", port.isConnected()},
			{"channels", port.getChannels()}
		});
	}

	// Outputs
	json outputs = json::array();
	for (int i = 0; i < static_cast<int>(mod->outputs.size()); i++) {
		auto& port = mod->outputs[i];
		std::string name;
		if (i < static_cast<int>(mod->outputInfos.size()) && mod->outputInfos[i])
			name = mod->outputInfos[i]->name;
		outputs.push_back({
			{"portId", i},
			{"name", name},
			{"connected", port.isConnected()},
			{"channels", port.getChannels()}
		});
	}

	return {
		{"id", mod->id},
		{"plugin", mod->model->plugin->slug},
		{"model", mod->model->slug},
		{"name", mod->model->name},
		{"bypassed", mod->isBypassed()},
		{"position", {{"x", gridPos.x}, {"y", gridPos.y}}},
		{"size", {{"width", gridSize.x}, {"height", gridSize.y}}},
		{"nextX", gridPos.x + gridSize.x},
		{"params", params},
		{"inputs", inputs},
		{"outputs", outputs}
	};
}

// ── module.add ──────────────────────────────────────────────────────────────
// params: {plugin, model, position?: {x, y}}
static json moduleAdd(const json& params) {
	std::string pluginSlug = params.at("plugin").get<std::string>();
	std::string modelSlug = params.at("model").get<std::string>();

	plugin::Model* model = plugin::getModel(pluginSlug, modelSlug);
	if (!model)
		return rpcError(-3, "Model not found: " + pluginSlug + "/" + modelSlug);

	engine::Module* mod = model->createModule();
	app::ModuleWidget* mw = model->createModuleWidget(mod);

	// Add module to engine first (assigns ID)
	APP->engine->addModule(mod);

	if (params.contains("position")) {
		float x = params["position"].value("x", 0.0f);
		float y = params["position"].value("y", 0.0f);
		mw->setGridPosition(math::Vec(x, y));
	}

	APP->scene->rack->addModule(mw);
	APP->scene->rack->setModulePosNearest(mw, mw->box.pos);

	history::ModuleAdd* h = new history::ModuleAdd;
	h->setModule(mw);
	APP->history->push(h);

	return serializeModule(mw);
}

// ── module.remove ───────────────────────────────────────────────────────────
// params: {moduleId}
static json moduleRemove(const json& params) {
	int64_t moduleId = params.at("moduleId").get<int64_t>();
	app::ModuleWidget* mw = findModuleWidget(moduleId);
	if (!mw)
		return rpcError(-1, "Module not found: " + std::to_string(moduleId));

	mw->removeAction();
	return {{"removed", true}};
}

// ── module.move ─────────────────────────────────────────────────────────────
// params: {moduleId, position: {x, y}}
static json moduleMove(const json& params) {
	int64_t moduleId = params.at("moduleId").get<int64_t>();
	app::ModuleWidget* mw = findModuleWidget(moduleId);
	if (!mw)
		return rpcError(-1, "Module not found: " + std::to_string(moduleId));

	math::Vec oldPixelPos = mw->box.pos;
	float x = params["position"].at("x").get<float>();
	float y = params["position"].at("y").get<float>();

	mw->setGridPosition(math::Vec(x, y));
	APP->scene->rack->setModulePosNearest(mw, mw->box.pos);
	math::Vec newPos = mw->getGridPosition();

	history::ModuleMove* h = new history::ModuleMove;
	h->moduleId = moduleId;
	h->oldPos = oldPixelPos;
	h->newPos = mw->box.pos;
	APP->history->push(h);

	return {{"position", {{"x", newPos.x}, {"y", newPos.y}}}};
}

// ── module.bypass ───────────────────────────────────────────────────────────
// params: {moduleId, bypassed}
static json moduleBypass(const json& params) {
	int64_t moduleId = params.at("moduleId").get<int64_t>();
	app::ModuleWidget* mw = findModuleWidget(moduleId);
	if (!mw)
		return rpcError(-1, "Module not found: " + std::to_string(moduleId));

	bool bypassed = params.at("bypassed").get<bool>();
	mw->bypassAction(bypassed);

	return {{"bypassed", bypassed}};
}

// ── module.reset ────────────────────────────────────────────────────────────
// params: {moduleId}
static json moduleReset(const json& params) {
	int64_t moduleId = params.at("moduleId").get<int64_t>();
	app::ModuleWidget* mw = findModuleWidget(moduleId);
	if (!mw)
		return rpcError(-1, "Module not found: " + std::to_string(moduleId));

	mw->resetAction();
	return {{"reset", true}};
}

// ── module.randomize ────────────────────────────────────────────────────────
// params: {moduleId}
static json moduleRandomize(const json& params) {
	int64_t moduleId = params.at("moduleId").get<int64_t>();
	app::ModuleWidget* mw = findModuleWidget(moduleId);
	if (!mw)
		return rpcError(-1, "Module not found: " + std::to_string(moduleId));

	mw->randomizeAction();
	return {{"randomized", true}};
}

// ── module.list ─────────────────────────────────────────────────────────────
// params: {}
static json moduleList(const json& params) {
	json result = json::array();
	for (auto* mw : APP->scene->rack->getModules()) {
		if (!mw->module)
			continue;
		result.push_back(serializeModule(mw));
	}
	return result;
}

// ── module.describe ─────────────────────────────────────────────────────────
// params: {moduleId} or {moduleIds: [...]}
// Optional: {summary: true} — omit params with empty names; only include named ports
static json serializeModuleSummary(app::ModuleWidget* mw) {
	engine::Module* mod = mw->module;
	math::Vec gridPos = mw->getGridPosition();
	math::Vec gridSize = mw->getGridSize();

	// Only named params
	json params = json::array();
	for (int i = 0; i < static_cast<int>(mod->paramQuantities.size()); i++) {
		engine::ParamQuantity* pq = mod->paramQuantities[i];
		std::string name = pq->getLabel();
		if (name.empty() || name[0] == '#') continue;
		params.push_back({
			{"paramId", i},
			{"name", name},
			{"value", pq->getValue()},
			{"displayValue", pq->getDisplayValueString()},
			{"unit", pq->getUnit()}
		});
	}

	// Only named inputs
	json inputs = json::array();
	for (int i = 0; i < static_cast<int>(mod->inputs.size()); i++) {
		std::string name;
		if (i < static_cast<int>(mod->inputInfos.size()) && mod->inputInfos[i])
			name = mod->inputInfos[i]->name;
		if (name.empty()) continue;
		auto& port = mod->inputs[i];
		inputs.push_back({
			{"portId", i},
			{"name", name},
			{"connected", port.isConnected()}
		});
	}

	// Only named outputs
	json outputs = json::array();
	for (int i = 0; i < static_cast<int>(mod->outputs.size()); i++) {
		std::string name;
		if (i < static_cast<int>(mod->outputInfos.size()) && mod->outputInfos[i])
			name = mod->outputInfos[i]->name;
		if (name.empty()) continue;
		auto& port = mod->outputs[i];
		outputs.push_back({
			{"portId", i},
			{"name", name},
			{"connected", port.isConnected()}
		});
	}

	return {
		{"id", mod->id},
		{"plugin", mod->model->plugin->slug},
		{"model", mod->model->slug},
		{"name", mod->model->name},
		{"bypassed", mod->isBypassed()},
		{"position", {{"x", gridPos.x}, {"y", gridPos.y}}},
		{"size", {{"width", gridSize.x}, {"height", gridSize.y}}},
		{"nextX", gridPos.x + gridSize.x},
		{"params", params},
		{"inputs", inputs},
		{"outputs", outputs}
	};
}

static json moduleDescribe(const json& params) {
	bool summary = params.value("summary", false);

	// Array form: {moduleIds: [111, 222, ...]}
	if (params.contains("moduleIds")) {
		json result = json::array();
		for (auto& idVal : params.at("moduleIds")) {
			int64_t moduleId = idVal.get<int64_t>();
			app::ModuleWidget* mw = findModuleWidget(moduleId);
			if (!mw)
				return rpcError(-1, "Module not found: " + std::to_string(moduleId));
			result.push_back(summary ? serializeModuleSummary(mw) : serializeModule(mw));
		}
		return result;
	}
	// Single form: {moduleId: 111}
	int64_t moduleId = params.at("moduleId").get<int64_t>();
	app::ModuleWidget* mw = findModuleWidget(moduleId);
	if (!mw)
		return rpcError(-1, "Module not found: " + std::to_string(moduleId));
	return summary ? serializeModuleSummary(mw) : serializeModule(mw);
}

// ── module.ports ─────────────────────────────────────────────────────────────
// params: {moduleId} — returns only inputs/outputs (no params), cheaper than describe
static json modulePorts(const json& params) {
	int64_t moduleId = params.at("moduleId").get<int64_t>();
	app::ModuleWidget* mw = findModuleWidget(moduleId);
	if (!mw)
		return rpcError(-1, "Module not found: " + std::to_string(moduleId));

	engine::Module* mod = mw->module;
	json inputs = json::array();
	for (int i = 0; i < static_cast<int>(mod->inputs.size()); i++) {
		std::string name;
		if (i < static_cast<int>(mod->inputInfos.size()) && mod->inputInfos[i])
			name = mod->inputInfos[i]->name;
		auto& port = mod->inputs[i];
		inputs.push_back({{"portId", i}, {"name", name}, {"connected", port.isConnected()}, {"channels", port.getChannels()}});
	}
	json outputs = json::array();
	for (int i = 0; i < static_cast<int>(mod->outputs.size()); i++) {
		std::string name;
		if (i < static_cast<int>(mod->outputInfos.size()) && mod->outputInfos[i])
			name = mod->outputInfos[i]->name;
		auto& port = mod->outputs[i];
		outputs.push_back({{"portId", i}, {"name", name}, {"connected", port.isConnected()}, {"channels", port.getChannels()}});
	}
	return {{"moduleId", moduleId}, {"inputs", inputs}, {"outputs", outputs}};
}

// ── cable.list ──────────────────────────────────────────────────────────────
// params: {moduleId? (optional filter)}
static json cableList(const json& params) {
	json result = json::array();
	std::optional<int64_t> filterModuleId;
	if (params.contains("moduleId"))
		filterModuleId = params["moduleId"].get<int64_t>();

	for (auto* cw : APP->scene->rack->getCompleteCables()) {
		if (!cw->cable)
			continue;
		engine::Cable* c = cw->cable;

		if (filterModuleId.has_value()) {
			if (c->inputModule->id != *filterModuleId && c->outputModule->id != *filterModuleId)
				continue;
		}

		result.push_back({
			{"cableId", c->id},
			{"outputModuleId", c->outputModule->id},
			{"outputPortId", c->outputId},
			{"inputModuleId", c->inputModule->id},
			{"inputPortId", c->inputId}
		});
	}
	return result;
}

// ── cable.add ───────────────────────────────────────────────────────────────
// params: {outputModuleId, outputPortId, inputModuleId, inputPortId}
// portId fields accept either an integer index or a string port name
static json cableAdd(const json& params) {
	int64_t outModId = params.at("outputModuleId").get<int64_t>();
	int64_t inModId = params.at("inputModuleId").get<int64_t>();

	app::ModuleWidget* outMw = findModuleWidget(outModId);
	if (!outMw)
		return rpcError(-1, "Output module not found: " + std::to_string(outModId));

	app::ModuleWidget* inMw = findModuleWidget(inModId);
	if (!inMw)
		return rpcError(-1, "Input module not found: " + std::to_string(inModId));

	bool outFound, inFound;
	int outPortId = resolvePortId(params.at("outputPortId"),
	                              outMw->module->outputInfos,
	                              (int)outMw->module->outputs.size(), outFound);
	if (!outFound)
		return rpcError(-5, "Output port not found: " + params.at("outputPortId").dump());
	int inPortId = resolvePortId(params.at("inputPortId"),
	                             inMw->module->inputInfos,
	                             (int)inMw->module->inputs.size(), inFound);
	if (!inFound)
		return rpcError(-5, "Input port not found: " + params.at("inputPortId").dump());

	app::PortWidget* outPort = outMw->getOutput(outPortId);
	if (!outPort)
		return rpcError(-5, "Invalid output portId: " + std::to_string(outPortId));

	app::PortWidget* inPort = inMw->getInput(inPortId);
	if (!inPort)
		return rpcError(-5, "Invalid input portId: " + std::to_string(inPortId));

	// Check if input port is already connected
	auto existing = APP->scene->rack->getCompleteCablesOnPort(inPort);
	if (!existing.empty()) {
		engine::Cable* occupying = existing[0]->cable;
		std::string msg = "Input port already connected";
		if (occupying) {
			msg += " (moduleId=" + std::to_string(inModId)
			     + " portId=" + std::to_string(inPortId)
			     + " cableId=" + std::to_string(occupying->id) + ")";
		}
		return rpcError(-4, msg);
	}

	app::CableWidget* cw = new app::CableWidget;
	cw->color = APP->scene->rack->getNextCableColor();
	cw->outputPort = outPort;
	cw->inputPort = inPort;
	cw->updateCable();
	APP->scene->rack->addCable(cw);

	history::CableAdd* h = new history::CableAdd;
	h->setCable(cw);
	APP->history->push(h);

	return {
		{"cableId", cw->cable->id},
		{"outputModuleId", outModId},
		{"outputPortId", outPortId},
		{"inputModuleId", inModId},
		{"inputPortId", inPortId}
	};
}

// ── cable.remove ────────────────────────────────────────────────────────────
// params: {cableId}
static json cableRemove(const json& params) {
	int64_t cableId = params.at("cableId").get<int64_t>();
	app::CableWidget* cw = APP->scene->rack->getCable(cableId);
	if (!cw)
		return rpcError(-6, "Cable not found: " + std::to_string(cableId));

	history::CableRemove* h = new history::CableRemove;
	h->setCable(cw);
	APP->history->push(h);

	APP->scene->rack->removeCable(cw);
	delete cw;

	return {{"removed", true}};
}

// ── param.set ───────────────────────────────────────────────────────────────
// params: {moduleId, paramId|param (int index or string name), value | displayValue}
// Use `value` for a normalized [0,1] value, or `displayValue` for a real-unit
// value (Hz, ms, dB, etc.) — displayValue uses the same path as the Rack UI.
static json paramSet(const json& params) {
	int64_t moduleId = params.at("moduleId").get<int64_t>();

	engine::Module* mod = APP->engine->getModule(moduleId);
	if (!mod)
		return rpcError(-1, "Module not found: " + std::to_string(moduleId));

	bool paramFound;
	json paramKey = params.contains("param") ? params.at("param") : params.at("paramId");
	int paramId = resolveParamId(paramKey, mod, paramFound);
	if (!paramFound)
		return rpcError(-5, "Param not found: " + paramKey.dump());

	if (paramId < 0 || paramId >= static_cast<int>(mod->paramQuantities.size()))
		return rpcError(-5, "Invalid paramId: " + std::to_string(paramId));

	engine::ParamQuantity* pq = mod->paramQuantities[paramId];
	float oldValue = pq->getValue();

	if (params.contains("displayValue")) {
		std::ostringstream oss;
		oss << params.at("displayValue").get<float>();
		pq->setDisplayValueString(oss.str());
	} else {
		pq->setValue(params.at("value").get<float>());
	}
	float newValue = pq->getValue(); // clamped

	history::ParamChange* h = new history::ParamChange;
	h->moduleId = moduleId;
	h->paramId = paramId;
	h->oldValue = oldValue;
	h->newValue = newValue;
	APP->history->push(h);

	return {
		{"value", newValue},
		{"displayValue", pq->getDisplayValueString()},
		{"oldValue", oldValue}
	};
}

// ── patch.list ──────────────────────────────────────────────────────────────
static json patchList(const json& params) {
	json modules = moduleList(params);
	json cables = cableList(json::object());
	return {
		{"path", APP->patch->path},
		{"sampleRate", APP->engine->getSampleRate()},
		{"modules", modules},
		{"cables", cables}
	};
}

// ── patch.summary ────────────────────────────────────────────────────────────
// Returns lightweight [{id, plugin, model, position, size}] — no params/ports
static json patchSummary(const json& params) {
	json result = json::array();
	for (auto* mw : APP->scene->rack->getModules()) {
		if (!mw->module) continue;
		engine::Module* mod = mw->module;
		math::Vec gridPos = mw->getGridPosition();
		math::Vec gridSize = mw->getGridSize();
		// Count connected ports for quick orphan detection
		int connectedInputs = 0, connectedOutputs = 0;
		for (auto& p : mod->inputs)  if (p.isConnected()) connectedInputs++;
		for (auto& p : mod->outputs) if (p.isConnected()) connectedOutputs++;
		result.push_back({
			{"id", mod->id},
			{"plugin", mod->model->plugin->slug},
			{"model", mod->model->slug},
			{"name", mod->model->name},
			{"bypassed", mod->isBypassed()},
			{"position", {{"x", gridPos.x}, {"y", gridPos.y}}},
			{"size", {{"width", gridSize.x}, {"height", gridSize.y}}},
			{"connectedInputs", connectedInputs},
			{"connectedOutputs", connectedOutputs}
		});
	}
	return result;
}

// ── patch.positions ──────────────────────────────────────────────────────────
// Returns {id → {x, y, width, height}} map for all modules
static json patchPositions(const json& params) {
	json result = json::object();
	for (auto* mw : APP->scene->rack->getModules()) {
		if (!mw->module) continue;
		math::Vec gridPos = mw->getGridPosition();
		math::Vec gridSize = mw->getGridSize();
		result[std::to_string(mw->module->id)] = {
			{"x", gridPos.x}, {"y", gridPos.y},
			{"width", gridSize.x}, {"height", gridSize.y}
		};
	}
	return result;
}

// ── port.getConnections ──────────────────────────────────────────────────────
// params: {moduleId} — returns {inputs: {portId → cableId}, outputs: {portId → [cableId]}}
static json portGetConnections(const json& params) {
	int64_t moduleId = params.at("moduleId").get<int64_t>();
	app::ModuleWidget* mw = findModuleWidget(moduleId);
	if (!mw)
		return rpcError(-1, "Module not found: " + std::to_string(moduleId));

	json inputs = json::object();
	json outputs = json::object();

	for (auto* cw : APP->scene->rack->getCompleteCables()) {
		if (!cw->cable) continue;
		engine::Cable* c = cw->cable;
		if (c->inputModule && c->inputModule->id == moduleId)
			inputs[std::to_string(c->inputId)] = c->id;
		if (c->outputModule && c->outputModule->id == moduleId) {
			std::string key = std::to_string(c->outputId);
			if (!outputs.contains(key)) outputs[key] = json::array();
			outputs[key].push_back(c->id);
		}
	}
	return {{"moduleId", moduleId}, {"inputs", inputs}, {"outputs", outputs}};
}

// ── patch.save ──────────────────────────────────────────────────────────────
// params: {path}
static json patchSave(const json& params) {
	std::string path = params.at("path").get<std::string>();
	APP->patch->save(path);
	return {{"saved", true}, {"path", path}};
}

// ── patch.load ──────────────────────────────────────────────────────────────
// params: {path}
static json patchLoad(const json& params) {
	std::string path = params.at("path").get<std::string>();
	APP->patch->load(path);
	return {{"loaded", true}, {"path", path}};
}

// ── Reference resolution for batch ──────────────────────────────────────────

/// Recursively resolve "$N.field" or "$name.field" strings in a JSON value.
static json resolveRefs(const json& value,
                        const std::vector<json>& results,
                        const std::map<std::string, json>& named) {
	if (value.is_string()) {
		std::string s = value.get<std::string>();
		if (s.size() >= 3 && s[0] == '$') {
			size_t dot = s.find('.');
			if (dot != std::string::npos) {
				std::string key = s.substr(1, dot - 1);
				std::string field = s.substr(dot + 1);
				// Try named map first
				auto it = named.find(key);
				if (it != named.end() && it->second.contains(field))
					return it->second[field];
				// Fall back to positional index (key must be a number)
				try {
					int idx = std::stoi(key);
					if (idx >= 0 && idx < static_cast<int>(results.size())) {
						if (results[idx].contains(field))
							return results[idx][field];
					}
				} catch (...) {}
			}
		}
		return value;
	}
	if (value.is_object()) {
		json out = json::object();
		for (auto& [k, v] : value.items())
			out[k] = resolveRefs(v, results, named);
		return out;
	}
	if (value.is_array()) {
		json out = json::array();
		for (auto& v : value)
			out.push_back(resolveRefs(v, results, named));
		return out;
	}
	return value;
}

// ── batch ───────────────────────────────────────────────────────────────────
// params: {ops: [{method, params}, ...]}
static json batchExecute(const json& params);

// Forward-declare dispatch for use by batch
static json dispatchSingle(const std::string& method, const json& params);

static json batchExecute(const json& params) {
	auto& ops = params.at("ops");
	if (!ops.is_array())
		return rpcError(-32602, "ops must be an array");

	history::ComplexAction* complex = new history::ComplexAction;
	complex->name = "batch";

	std::vector<json> results;
	std::map<std::string, json> namedResults;
	auto* histState = APP->history;

	for (size_t i = 0; i < ops.size(); i++) {
		auto& op = ops[i];
		std::string method = op.at("method").get<std::string>();
		json opParams = op.value("params", json::object());

		// Resolve $N.field and $name.field references
		opParams = resolveRefs(opParams, results, namedResults);

		// Track history before this sub-op
		int indexBefore = histState->actionIndex;

		json result = dispatchSingle(method, opParams);

		// Check for error
		if (result.is_object() && result.contains("__rpc_error")) {
			// Rollback: undo all actions we collected
			complex->undo();
			delete complex;
			return rpcError(result["code"].get<int>(),
				"batch[" + std::to_string(i) + "] " + method + ": " + result["message"].get<std::string>());
		}

		// Collect any history actions pushed by this sub-op
		while (histState->actionIndex > indexBefore) {
			histState->actionIndex--;
			history::Action* a = histState->actions.back();
			histState->actions.pop_back();
			complex->push(a);
		}

		results.push_back(result);
		// Register named reference if "as" key is present
		if (op.contains("as") && op["as"].is_string())
			namedResults[op["as"].get<std::string>()] = result;
	}

	// Push the complex action as a single undo step
	if (!complex->isEmpty()) {
		APP->history->push(complex);
	} else {
		delete complex;
	}

	return results;
}

// ── module.getData ───────────────────────────────────────────────────────────
// params: {moduleId}
static json moduleGetData(const json& params) {
	int64_t moduleId = params.at("moduleId").get<int64_t>();
	app::ModuleWidget* mw = findModuleWidget(moduleId);
	if (!mw)
		return rpcError(-1, "Module not found: " + std::to_string(moduleId));

	json_t* dataJ = mw->module->dataToJson();
	json data;
	if (dataJ) {
		char* s = json_dumps(dataJ, JSON_COMPACT);
		if (s) {
			data = json::parse(s);
			free(s);
		}
		json_decref(dataJ);
	}
	return {{"moduleId", moduleId}, {"data", data}};
}

// ── Dispatch (single op, used by batch and direct calls) ────────────────────

static json dispatchSingle(const std::string& method, const json& params) {
	if (method == "module.add") return moduleAdd(params);
	if (method == "module.remove") return moduleRemove(params);
	if (method == "module.move") return moduleMove(params);
	if (method == "module.bypass") return moduleBypass(params);
	if (method == "module.reset") return moduleReset(params);
	if (method == "module.randomize") return moduleRandomize(params);
	if (method == "module.list") return moduleList(params);
	if (method == "module.describe") return moduleDescribe(params);
	if (method == "module.ports") return modulePorts(params);
	if (method == "cable.list") return cableList(params);
	if (method == "cable.add") return cableAdd(params);
	if (method == "cable.remove") return cableRemove(params);
	if (method == "param.set") return paramSet(params);
	if (method == "patch.list") return patchList(params);
	if (method == "patch.summary") return patchSummary(params);
	if (method == "patch.positions") return patchPositions(params);
	if (method == "patch.save") return patchSave(params);
	if (method == "patch.load") return patchLoad(params);
	if (method == "module.getData") return moduleGetData(params);
	if (method == "port.getConnections") return portGetConnections(params);
	return rpcError(-32601, "Unknown method: " + method);
}

// ── Dispatch table ──────────────────────────────────────────────────────────

json handleUiCommand(const std::string& method, const json& params) {
	if (method == "batch") return batchExecute(params);
	if (method == "echo.ui") return params;
	return dispatchSingle(method, params);
}
