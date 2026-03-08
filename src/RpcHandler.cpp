#include "RpcHandler.hpp"

RpcHandler::RpcHandler() {
	registerMethod("ping", [](const json&) -> json {
		return {{"pong", true}};
	});
}

std::string RpcHandler::handleMessage(const std::string& msg) {
	json req;
	try {
		req = json::parse(msg);
	} catch (...) {
		// -32700: Parse error
		return makeError(nullptr, -32700, "Parse error").dump();
	}

	// Validate JSON-RPC 2.0 envelope
	if (!req.is_object()
		|| !req.contains("jsonrpc") || req["jsonrpc"] != "2.0"
		|| !req.contains("method") || !req["method"].is_string()) {
		json id = req.contains("id") ? req["id"] : json(nullptr);
		// -32600: Invalid Request
		return makeError(id, -32600, "Invalid Request").dump();
	}

	std::string method = req["method"];
	json params = req.value("params", json::object());
	bool isNotification = !req.contains("id");
	json id = isNotification ? json(nullptr) : req["id"];

	json result = dispatch(method, params);

	// Notifications get no response
	if (isNotification)
		return "";

	// Check if dispatch returned an error object
	if (result.is_object() && result.contains("__rpc_error")) {
		return makeError(id, result["code"], result["message"]).dump();
	}

	return makeResponse(id, result).dump();
}

void RpcHandler::registerMethod(const std::string& name, Handler handler) {
	methods[name] = std::move(handler);
}

json RpcHandler::dispatch(const std::string& method, const json& params) {
	auto it = methods.find(method);
	if (it == methods.end()) {
		// -32601: Method not found
		return {{"__rpc_error", true}, {"code", -32601}, {"message", "Method not found: " + method}};
	}

	try {
		return it->second(params);
	} catch (const json::exception& e) {
		// -32602: Invalid params
		return {{"__rpc_error", true}, {"code", -32602}, {"message", std::string("Invalid params: ") + e.what()}};
	} catch (const std::exception& e) {
		// -32603: Internal error
		return {{"__rpc_error", true}, {"code", -32603}, {"message", std::string("Internal error: ") + e.what()}};
	}
}

json RpcHandler::makeResponse(const json& id, const json& result) {
	return {
		{"jsonrpc", "2.0"},
		{"id", id},
		{"result", result}
	};
}

json RpcHandler::makeError(const json& id, int code, const std::string& message) {
	return {
		{"jsonrpc", "2.0"},
		{"id", id},
		{"error", {{"code", code}, {"message", message}}}
	};
}
