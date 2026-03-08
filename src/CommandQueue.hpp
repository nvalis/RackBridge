#pragma once
#include <nlohmann/json.hpp>

#include <chrono>
#include <deque>
#include <functional>
#include <future>
#include <mutex>
#include <string>

using json = nlohmann::json;

/// A command to be executed on the UI thread with a promise for the result.
struct Command {
	std::string method;
	json params;
	std::promise<json> promise;
};

/// Thread-safe MPSC queue. WS thread pushes commands, UI thread drains them.
class CommandQueue {
public:
	using UiHandler = std::function<json(const std::string& method, const json& params)>;

	/// Enqueue a command from the WS thread. Returns a future for the result.
	/// Blocks the caller until the UI thread fulfills the promise (with timeout).
	json enqueue(const std::string& method, const json& params,
	             std::chrono::milliseconds timeout = std::chrono::milliseconds(5000)) {
		std::future<json> future;
		{
			std::lock_guard<std::mutex> lock(mutex);
			queue.emplace_back();
			auto& cmd = queue.back();
			cmd.method = method;
			cmd.params = params;
			future = cmd.promise.get_future();
		}

		if (future.wait_for(timeout) == std::future_status::timeout) {
			return {{"__rpc_error", true}, {"code", -32603}, {"message", "UI thread timeout"}};
		}
		return future.get();
	}

	/// Called from UI thread (ModuleWidget::step) to process all pending commands.
	void drain(UiHandler handler) {
		std::deque<Command> pending;
		{
			std::lock_guard<std::mutex> lock(mutex);
			pending.swap(queue);
		}

		for (auto& cmd : pending) {
			try {
				json result = handler(cmd.method, cmd.params);
				cmd.promise.set_value(std::move(result));
			} catch (const std::exception& e) {
				cmd.promise.set_value({
					{"__rpc_error", true},
					{"code", -32603},
					{"message", std::string("UI error: ") + e.what()}
				});
			}
		}
	}

private:
	std::mutex mutex;
	std::deque<Command> queue;
};
