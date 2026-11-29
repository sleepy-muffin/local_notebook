#pragma once

#include <string>
#include <string_view>

#include <boost/json.hpp>

#include <felis/net/llm.hpp>

#include "common.hpp"

namespace felis::bell {

class database;

// Read-only tools that let the model look at the assistant's *other* sessions.
// They are offered whenever any tool is enabled and are executed by
// `execute_local_tool`, which supplies the open database and the current
// session id so these calls can never read the session they run inside.
namespace session_tools {

inline constexpr std::string_view list_sessions_name = "list_sessions";
inline constexpr std::string_view read_summary_name = "read_session_summary";
inline constexpr std::string_view read_messages_name = "read_session_messages";

// True for each tool name above; `execute_local_tool` uses it to dispatch here
// before treating the call as a filesystem/network/command job.
[[nodiscard]] bool handles(std::string_view name);

// Runs one session-reading tool. `args` is the already-parsed argument object.
// Throws `std::runtime_error` for a bad or unknown session id; the caller turns
// that into an ordinary `Tool error: …` result for the model.
std::string execute(
    const felis::net::llm::ToolCall& call, const boost::json::object& args, const database& db,
    size_type current_session
);

} // namespace session_tools

} // namespace felis::bell
