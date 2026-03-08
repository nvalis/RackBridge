#pragma once
#include "CommandQueue.hpp"
#include "RpcHandler.hpp"
#include "SignalMonitor.hpp"
#include <rtc/rtc.hpp>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <set>
#include <string>

namespace rack { struct Context; }

class BridgeServer {
public:
	BridgeServer() : signalMonitor(std::make_shared<SignalMonitor>()) {}
	~BridgeServer();

	void start(uint16_t port, const std::string& bindAddr);
	void stop();
	bool isRunning() const;
	int clientCount() const;
	uint16_t getPort() const;
	std::string getBindAddr() const;

	void setAuthToken(const std::string& token);
	std::string getAuthToken() const;

	void disconnectAll();

	RpcHandler& getRpcHandler() { return rpcHandler; }
	CommandQueue& getCommandQueue() { return commandQueue; }
	std::shared_ptr<SignalMonitor> getSignalMonitor() { return signalMonitor; }

	/// Returns the number of RPC messages handled since last call, then resets.
	uint32_t consumeMessageCount() { return messageCount.exchange(0); }

private:
	void onClient(std::shared_ptr<rtc::WebSocket> ws);
	void registerRpcs();

	std::unique_ptr<rtc::WebSocketServer> server;
	RpcHandler rpcHandler;
	CommandQueue commandQueue;
	mutable std::mutex clientsMutex;
	std::set<std::shared_ptr<rtc::WebSocket>> clients;
	std::set<std::shared_ptr<rtc::WebSocket>> authenticatedClients;
	uint16_t currentPort = 0;
	std::string currentBindAddr;
	std::string authToken;
	bool running = false;
	std::atomic<uint32_t> messageCount{0};

	// Rack context captured at start(), used by WS thread callbacks
	rack::Context* rackContext = nullptr;

	// Signal monitoring for cable probes
	std::shared_ptr<SignalMonitor> signalMonitor;
};
