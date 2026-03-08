#pragma once
#include <nlohmann/json.hpp>
#include <string>

using json = nlohmann::json;

/// Dispatches commands that must run on the UI thread.
/// Called from BridgeWidget::step() via CommandQueue::drain().
json handleUiCommand(const std::string& method, const json& params);
