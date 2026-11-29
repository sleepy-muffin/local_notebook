#pragma once

#include "common.hpp"
#include "message.hpp"

#include <boost/json.hpp>

#include <felis/net/llm.hpp>

#include <stop_token>

namespace felis::bell{

class database;

boost::json::array tool_definitions(const tool_capabilities& capabilities);
boost::json::array responses_tools(const felis::bell::tool_capabilities& capabilities);

// `stop` is polled while a long-running tool (the command tool) is executing, so
// a cancelled turn does not leave a child process behind. The optional
// parameter keeps callers that never cancel from having to pass one.
//
// `sessions` backs the read-only tools that inspect other sessions; it may be
// null, in which case those tools answer with a disabled error. `current_session`
// is excluded from the listing and refused by the per-session readers so a turn
// cannot read its own transcript back.
std::string execute_local_tool(
    const felis::net::llm::ToolCall& call, const std::vector<std::string>& shared_directories,
    const std::optional<std::string>& proxy, const felis::bell::tool_capabilities& permissions,
    const std::optional<std::string> search_endpoint,
    std::stop_token stop = {},
    const database* sessions = nullptr,
    size_type current_session = {}
);

}
