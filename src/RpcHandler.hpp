#pragma once
#include <nlohmann/json.hpp>

#include <functional>
#include <string>
#include <unordered_map>

using json = nlohmann::json;

class RpcHandler {
public:
	using Handler = std::function<json(const json& params)>;

	RpcHandler();

	/// Parse a raw message and return a JSON-RPC response string.
	/// Returns empty string for notifications (no id).
	std::string handleMessage(const std::string& msg);

	/// Register a method handler.
	void registerMethod(const std::string& name, Handler handler);

private:
	json dispatch(const std::string& method, const json& params);
	static json makeResponse(const json& id, const json& result);
	static json makeError(const json& id, int code, const std::string& message);

	std::unordered_map<std::string, Handler> methods;
};
