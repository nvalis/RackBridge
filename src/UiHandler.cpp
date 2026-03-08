#include "UiHandler.hpp"
#include <rack.hpp>
#include <patch.hpp>

using namespace rack;

static json rpcError(int code, const std::string& message) {
	return {{"__rpc_error", true}, {"code", code}, {"message", message}};
}

// Helper: find ModuleWidget by engine module ID
static app::ModuleWidget* findModuleWidget(int64_t moduleId) {
	return APP->scene->rack->getModule(moduleId);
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

	return {
		{"id", mod->id},
		{"plugin", pluginSlug},
		{"model", modelSlug},
		{"name", model->name},
		{"position", {{"x", mw->getGridPosition().x}, {"y", mw->getGridPosition().y}}},
		{"size", {{"width", mw->getGridSize().x}, {"height", mw->getGridSize().y}}}
	};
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
// params: {moduleId}
static json moduleDescribe(const json& params) {
	int64_t moduleId = params.at("moduleId").get<int64_t>();
	app::ModuleWidget* mw = findModuleWidget(moduleId);
	if (!mw)
		return rpcError(-1, "Module not found: " + std::to_string(moduleId));

	return serializeModule(mw);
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
static json cableAdd(const json& params) {
	int64_t outModId = params.at("outputModuleId").get<int64_t>();
	int outPortId = params.at("outputPortId").get<int>();
	int64_t inModId = params.at("inputModuleId").get<int64_t>();
	int inPortId = params.at("inputPortId").get<int>();

	app::ModuleWidget* outMw = findModuleWidget(outModId);
	if (!outMw)
		return rpcError(-1, "Output module not found: " + std::to_string(outModId));

	app::ModuleWidget* inMw = findModuleWidget(inModId);
	if (!inMw)
		return rpcError(-1, "Input module not found: " + std::to_string(inModId));

	app::PortWidget* outPort = outMw->getOutput(outPortId);
	if (!outPort)
		return rpcError(-5, "Invalid output portId: " + std::to_string(outPortId));

	app::PortWidget* inPort = inMw->getInput(inPortId);
	if (!inPort)
		return rpcError(-5, "Invalid input portId: " + std::to_string(inPortId));

	// Check if input port is already connected
	auto existing = APP->scene->rack->getCompleteCablesOnPort(inPort);
	if (!existing.empty())
		return rpcError(-4, "Input port already connected");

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
// params: {moduleId, paramId, value}
static json paramSet(const json& params) {
	int64_t moduleId = params.at("moduleId").get<int64_t>();
	int paramId = params.at("paramId").get<int>();
	float value = params.at("value").get<float>();

	engine::Module* mod = APP->engine->getModule(moduleId);
	if (!mod)
		return rpcError(-1, "Module not found: " + std::to_string(moduleId));

	if (paramId < 0 || paramId >= static_cast<int>(mod->paramQuantities.size()))
		return rpcError(-5, "Invalid paramId: " + std::to_string(paramId));

	float oldValue = mod->paramQuantities[paramId]->getValue();
	mod->paramQuantities[paramId]->setValue(value);
	float newValue = mod->paramQuantities[paramId]->getValue(); // clamped

	history::ParamChange* h = new history::ParamChange;
	h->moduleId = moduleId;
	h->paramId = paramId;
	h->oldValue = oldValue;
	h->newValue = newValue;
	APP->history->push(h);

	return {
		{"value", newValue},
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

/// Recursively resolve "$N.field" strings in a JSON value using prior results.
static json resolveRefs(const json& value, const std::vector<json>& results) {
	if (value.is_string()) {
		std::string s = value.get<std::string>();
		// Match "$N.field" pattern
		if (s.size() >= 3 && s[0] == '$') {
			size_t dot = s.find('.');
			if (dot != std::string::npos) {
				int idx = std::stoi(s.substr(1, dot - 1));
				std::string field = s.substr(dot + 1);
				if (idx >= 0 && idx < static_cast<int>(results.size())) {
					if (results[idx].contains(field)) {
						return results[idx][field];
					}
				}
			}
		}
		return value;
	}
	if (value.is_object()) {
		json out = json::object();
		for (auto& [k, v] : value.items()) {
			out[k] = resolveRefs(v, results);
		}
		return out;
	}
	if (value.is_array()) {
		json out = json::array();
		for (auto& v : value) {
			out.push_back(resolveRefs(v, results));
		}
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
	auto* histState = APP->history;

	for (size_t i = 0; i < ops.size(); i++) {
		auto& op = ops[i];
		std::string method = op.at("method").get<std::string>();
		json opParams = op.value("params", json::object());

		// Resolve $N.field references
		opParams = resolveRefs(opParams, results);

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
	}

	// Push the complex action as a single undo step
	if (!complex->isEmpty()) {
		APP->history->push(complex);
	} else {
		delete complex;
	}

	return results;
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
	if (method == "cable.list") return cableList(params);
	if (method == "cable.add") return cableAdd(params);
	if (method == "cable.remove") return cableRemove(params);
	if (method == "param.set") return paramSet(params);
	if (method == "patch.list") return patchList(params);
	if (method == "patch.save") return patchSave(params);
	if (method == "patch.load") return patchLoad(params);
	return rpcError(-32601, "Unknown method: " + method);
}

// ── Dispatch table ──────────────────────────────────────────────────────────

json handleUiCommand(const std::string& method, const json& params) {
	if (method == "batch") return batchExecute(params);
	if (method == "echo.ui") return params;
	return dispatchSingle(method, params);
}
