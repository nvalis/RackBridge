#include "plugin.hpp"
#include "BridgeServer.hpp"
#include "UiHandler.hpp"

static const uint16_t DEFAULT_PORT = 2600;
static const std::string DEFAULT_BIND = "127.0.0.1";

struct Bridge : Module {
	enum ParamId {
		PARAMS_LEN
	};
	enum InputId {
		INPUTS_LEN
	};
	enum OutputId {
		OUTPUTS_LEN
	};
	enum LightId {
		STATUS_LIGHT_G,
		STATUS_LIGHT_R,
		ACTIVITY_LIGHT,
		LIGHTS_LEN
	};

	std::shared_ptr<BridgeServer> server;
	uint16_t port = DEFAULT_PORT;
	std::string bindAddr = DEFAULT_BIND;
	std::string authToken;
	float activityBrightness = 0.f;

	Bridge() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		server = std::make_shared<BridgeServer>();
	}

	void onAdd(const AddEvent& e) override {
		Module::onAdd(e);
		if (!authToken.empty())
			server->setAuthToken(authToken);
		server->start(port, bindAddr);
	}

	void onRemove(const RemoveEvent& e) override {
		server->stop();
		Module::onRemove(e);
	}

	void process(const ProcessArgs& args) override {
		if (server && server->isRunning()) {
			lights[STATUS_LIGHT_G].setBrightness(1.f);
			lights[STATUS_LIGHT_R].setBrightness(0.f);
		} else {
			lights[STATUS_LIGHT_G].setBrightness(0.f);
			lights[STATUS_LIGHT_R].setBrightness(1.f);
		}

		// Activity LED: flash on RPC messages, slow exponential decay (~0.5s)
		if (server) {
			uint32_t msgs = server->consumeMessageCount();
			if (msgs > 0) {
				activityBrightness = 1.f;
			} else {
				activityBrightness *= 1.f - 4.f * args.sampleTime;
				if (activityBrightness < 0.001f)
					activityBrightness = 0.f;
			}
			lights[ACTIVITY_LIGHT].setBrightness(activityBrightness);

			// Tick signal monitor probes — collect samples at audio rate (lock-free)
			auto monitor = server->getSignalMonitor();
			if (monitor) {
				monitor->processSample([](int64_t moduleId, int portId, int channel) -> float {
					engine::Module* mod = APP->engine->getModule(moduleId);
					if (!mod || portId < 0 || portId >= static_cast<int>(mod->outputs.size()))
						return 0.f;
					return mod->outputs[portId].getVoltage(channel);
				});
			}
		}
	}

	json_t* dataToJson() override {
		json_t* rootJ = json_object();
		json_object_set_new(rootJ, "port", json_integer(port));
		json_object_set_new(rootJ, "bindAddr", json_string(bindAddr.c_str()));
		if (!authToken.empty())
			json_object_set_new(rootJ, "authToken", json_string(authToken.c_str()));
		return rootJ;
	}

	void dataFromJson(json_t* rootJ) override {
		json_t* portJ = json_object_get(rootJ, "port");
		if (portJ)
			port = static_cast<uint16_t>(json_integer_value(portJ));

		json_t* bindJ = json_object_get(rootJ, "bindAddr");
		if (bindJ)
			bindAddr = json_string_value(bindJ);

		json_t* tokenJ = json_object_get(rootJ, "authToken");
		if (tokenJ)
			authToken = json_string_value(tokenJ);
	}
};

// --- Menu items ---

struct PortTextField : ui::TextField {
	Bridge* bridge;

	PortTextField() {
		placeholder = "2600";
	}

	void onSelectKey(const event::SelectKey& e) override {
		if (e.action == GLFW_PRESS && e.key == GLFW_KEY_ENTER) {
			try {
				int p = std::stoi(text);
				if (p > 0 && p < 65536) {
					bridge->port = static_cast<uint16_t>(p);
					bridge->server->stop();
					if (!bridge->authToken.empty())
						bridge->server->setAuthToken(bridge->authToken);
					bridge->server->start(bridge->port, bridge->bindAddr);
				}
			} catch (...) {}
			ui::MenuOverlay* overlay = getAncestorOfType<ui::MenuOverlay>();
			if (overlay)
				overlay->requestDelete();
			e.consume(this);
			return;
		}
		TextField::onSelectKey(e);
	}
};

struct AuthTokenTextField : ui::TextField {
	Bridge* bridge;

	AuthTokenTextField() {
		placeholder = "(none)";
	}

	void onSelectKey(const event::SelectKey& e) override {
		if (e.action == GLFW_PRESS && e.key == GLFW_KEY_ENTER) {
			bridge->authToken = text;
			bridge->server->setAuthToken(text);
			ui::MenuOverlay* overlay = getAncestorOfType<ui::MenuOverlay>();
			if (overlay)
				overlay->requestDelete();
			e.consume(this);
			return;
		}
		TextField::onSelectKey(e);
	}
};

// --- Display widget for dynamic text ---

struct BridgeDisplay : widget::Widget {
	Bridge* module = nullptr;
	std::string fontPath;

	BridgeDisplay() {
		fontPath = asset::system("res/fonts/ShareTechMono-Regular.ttf");
	}

	void drawLayer(const DrawArgs& args, int layer) override {
		if (layer == 1) {
			std::shared_ptr<window::Font> font = APP->window->loadFont(fontPath);
			if (!font || font->handle < 0) {
				Widget::drawLayer(args, layer);
				return;
			}

			nvgFontFaceId(args.vg, font->handle);
			nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
			nvgFillColor(args.vg, nvgRGB(0xe0, 0xe0, 0xe0));

			// Address text (port number) — below ADDRESS label
			std::string addr;
			if (module && module->server) {
				addr = ":" + std::to_string(module->port);
			}
			nvgFontSize(args.vg, 12);
			nvgText(args.vg, box.size.x / 2.f, mm2px(7.f), addr.c_str(), NULL);

			// Client count — below CLIENTS label
			std::string clients;
			if (module && module->server) {
				clients = std::to_string(module->server->clientCount());
			}
			nvgFontSize(args.vg, 16);
			nvgText(args.vg, box.size.x / 2.f, mm2px(20.5f), clients.c_str(), NULL);
		}
		Widget::drawLayer(args, layer);
	}
};

// --- Widget ---

struct BridgeWidget : ModuleWidget {
	BridgeWidget(Bridge* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Bridge.svg")));

		// Screws in four corners (offset outward by one grid width)
		addChild(createWidget<ThemedScrew>(Vec(0, 0)));
		addChild(createWidget<ThemedScrew>(Vec(box.size.x - RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ThemedScrew>(Vec(0, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ThemedScrew>(Vec(box.size.x - RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		// Status LED (green/red, centered, below STATUS label)
		addChild(createLightCentered<MediumSimpleLight<GreenRedLight>>(
			mm2px(Vec(10.16f, 34.f)), module, Bridge::STATUS_LIGHT_G));

		// Activity LED (yellow, below ACTIVITY label)
		addChild(createLightCentered<MediumSimpleLight<YellowLight>>(
			mm2px(Vec(10.16f, 80.f)), module, Bridge::ACTIVITY_LIGHT));

		// Text display (address + client count, below separator line)
		BridgeDisplay* display = createWidget<BridgeDisplay>(mm2px(Vec(0.f, 38.f)));
		display->box.size = mm2px(Vec(20.32f, 24.f));
		display->module = module;
		addChild(display);
	}

	void step() override {
		ModuleWidget::step();
		Bridge* bridge = dynamic_cast<Bridge*>(module);
		if (!bridge || !bridge->server)
			return;

		bridge->server->getCommandQueue().drain(handleUiCommand);
	}

	void appendContextMenu(Menu* menu) override {
		Bridge* bridge = dynamic_cast<Bridge*>(module);
		if (!bridge)
			return;

		menu->addChild(new MenuSeparator());

		// Port number
		menu->addChild(createMenuLabel("Port"));
		PortTextField* portField = new PortTextField();
		portField->box.size.x = 100;
		portField->text = std::to_string(bridge->port);
		portField->bridge = bridge;
		menu->addChild(portField);

		menu->addChild(new MenuSeparator());

		// Bind address toggle
		menu->addChild(createMenuItem("Bind: localhost only", CHECKMARK(bridge->bindAddr == "127.0.0.1"), [bridge]() {
			bridge->bindAddr = (bridge->bindAddr == "127.0.0.1") ? "0.0.0.0" : "127.0.0.1";
			bridge->server->stop();
			if (!bridge->authToken.empty())
				bridge->server->setAuthToken(bridge->authToken);
			bridge->server->start(bridge->port, bridge->bindAddr);
		}));

		menu->addChild(new MenuSeparator());

		// Auth token
		menu->addChild(createMenuLabel("Auth token"));
		AuthTokenTextField* authField = new AuthTokenTextField();
		authField->box.size.x = 100;
		authField->text = bridge->authToken;
		authField->bridge = bridge;
		menu->addChild(authField);

		menu->addChild(new MenuSeparator());

		// Copy connection URL
		menu->addChild(createMenuItem("Copy connection URL", "", [bridge]() {
			std::string url = "ws://" + bridge->bindAddr + ":" + std::to_string(bridge->port);
			glfwSetClipboardString(APP->window->win, url.c_str());
		}));

		// Disconnect all
		menu->addChild(createMenuItem("Disconnect all clients", "", [bridge]() {
			bridge->server->disconnectAll();
		}));
	}
};

Model* modelBridge = createModel<Bridge, BridgeWidget>("Bridge");
