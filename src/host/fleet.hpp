#pragma once
#include "core/usage.hpp"
#include "fleet/protocol.hpp"

namespace usage::host {
std::string usage_snapshot(const Usage& usage, int codex_interval, int claude_interval, bool paused,
                           bool record_history = true);
bool send_usage_message(std::string_view packet,
                        const std::filesystem::path& endpoint = fleet::publisher_endpoint());
} // namespace usage::host
