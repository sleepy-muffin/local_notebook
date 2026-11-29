#include "session_tools.hpp"

#include "database.hpp"
#include "message.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <sstream>
#include <stdexcept>

namespace felis::bell::session_tools {

namespace detail {

// Enough sessions for a useful menu without letting the listing overrun the
// model's context on an assistant with a very long history.
constexpr std::size_t max_listed_sessions = 100;
constexpr std::size_t default_message_count = 10;
constexpr std::size_t max_message_count = 50;
constexpr std::size_t max_message_chars = 4000;
constexpr std::size_t max_total_chars = 32000;

[[nodiscard]] std::optional<std::uint32_t> parse_session_id(const boost::json::object& args) {
  const boost::json::value* value = args.if_contains("session_id");
  if (value == nullptr) {
    return std::nullopt;
  }

  std::uint64_t raw = 0;

  if (value->is_uint64()) {
    raw = value->as_uint64();
  } else if (value->is_int64()) {
    const std::int64_t signed_raw = value->as_int64();
    if (signed_raw <= 0) {
      return std::nullopt;
    }
    raw = static_cast<std::uint64_t>(signed_raw);
  } else if (value->is_string()) {
    const std::string text(value->as_string());
    try {
      std::size_t consumed = 0;
      raw = std::stoull(text, &consumed);
      if (consumed != text.size()) {
        return std::nullopt;
      }
    } catch (...) {
      return std::nullopt;
    }
  } else {
    return std::nullopt;
  }

  if (raw == 0 || raw > std::numeric_limits<std::uint32_t>::max()) {
    return std::nullopt;
  }
  return static_cast<std::uint32_t>(raw);
}

[[nodiscard]] size_type require_session_id(const boost::json::object& args) {
  const std::optional<std::uint32_t> id = parse_session_id(args);
  if (!id.has_value()) {
    throw std::runtime_error(
        "Missing or invalid session_id; use list_sessions to find one"
    );
  }
  return size_type(*id);
}

[[nodiscard]] std::size_t requested_message_count(const boost::json::object& args) {
  const boost::json::value* value = args.if_contains("count");
  if (value == nullptr) {
    return default_message_count;
  }

  std::uint64_t raw = 0;
  if (value->is_uint64()) {
    raw = value->as_uint64();
  } else if (value->is_int64()) {
    const std::int64_t signed_raw = value->as_int64();
    raw = signed_raw <= 0 ? 0 : static_cast<std::uint64_t>(signed_raw);
  } else if (value->is_string()) {
    try {
      raw = std::stoull(std::string(value->as_string()));
    } catch (...) {
      return default_message_count;
    }
  } else {
    return default_message_count;
  }

  return std::clamp<std::size_t>(
      static_cast<std::size_t>(raw), 1, max_message_count);
}

// Guards against the model naming the session it is already running in: its
// live transcript is the request itself, so reading it back only wastes context.
void reject_current_session(size_type id, size_type current_session) {
  if (current_session.is_set() && id.get() == current_session.get()) {
    throw std::runtime_error(
        "That is the current session; its conversation is already in this request"
    );
  }
}

[[nodiscard]] std::string session_heading(const database& db, size_type id) {
  const std::optional<session> loaded = db.get_session(id);
  if (!loaded.has_value()) {
    throw std::runtime_error("No session with id " + std::to_string(id.get()));
  }
  return "Session #" + std::to_string(id.get()) + " \"" + loaded->title() + "\"";
}

[[nodiscard]] std::string kind_label(const shadowed_message& message) {
  switch (message.kind_) {
    case message_kind::user_prompt:
      return "user";
    case message_kind::assistant_output:
      return "assistant";
    case message_kind::assistant_tool_call:
      return "tool call";
    case message_kind::tool_result:
      return "tool result";
    case message_kind::inline_compact:
      return "summary";
    case message_kind::assistant_reasoning_payload:
      return "reasoning";
    case message_kind::undefined:
      return "unknown";
  }
  return "unknown";
}

// Hidden reasoning rows carry an opaque replay payload, not prose, so they are
// left out of the transcript the model reads back.
[[nodiscard]] bool is_printable(const shadowed_message& message) {
  return message.kind_ != message_kind::assistant_reasoning_payload &&
      message.kind_ != message_kind::undefined;
}

[[nodiscard]] std::string message_text(const shadowed_message& message) {
  if ((message.kind_ == message_kind::assistant_tool_call ||
       message.kind_ == message_kind::tool_result) &&
      message.tool_call_.has_value() && !message.tool_call_->tool_name_.empty()) {
    return message.tool_call_->tool_name_ + ": " + message.content_;
  }
  return message.content_;
}

[[nodiscard]] std::string truncate(const std::string& text, std::size_t limit) {
  if (text.size() <= limit) {
    return text;
  }

  std::string cut = text.substr(0, limit);
  cut += "\n... (truncated)";
  return cut;
}

[[nodiscard]] std::string list_sessions_text(
    const database& db, size_type current_session
) {
  const std::vector<shadowed_session> sessions = db.sessions_by_recent();

  std::ostringstream out;
  std::size_t listed = 0;
  bool omitted = false;

  for (const shadowed_session& listed_session: sessions) {
    if (current_session.is_set() && listed_session.id_ == current_session.get()) {
      continue;
    }
    if (listed >= max_listed_sessions) {
      omitted = true;
      break;
    }

    if (listed == 0) {
      out << "Other sessions (pinned first, then most recently active):\n";
    }

    out << "- #" << listed_session.id_ << " \"" << listed_session.title_ << "\"";
    if (listed_session.pinned_) {
      out << " [pinned]";
    }
    out << "\n";
    ++listed;
  }

  if (listed == 0) {
    return "There are no other sessions.";
  }
  if (omitted) {
    out << "... (more sessions omitted)\n";
  }
  return out.str();
}

[[nodiscard]] std::string read_summary_text(
    const database& db, size_type id, size_type current_session
) {
  reject_current_session(id, current_session);

  const std::string heading = session_heading(db, id);
  const std::optional<std::string> summary = db.latest_summary(id);
  if (!summary.has_value()) {
    return heading + " has no summary yet.";
  }

  return heading + " - latest summary:\n" + summary.value();
}

[[nodiscard]] std::string read_messages_text(
    const database& db, size_type id, size_type current_session, std::size_t count
) {
  reject_current_session(id, current_session);

  const std::string heading = session_heading(db, id);
  const std::vector<shadowed_message> messages = db.recent_messages(id, count);

  std::ostringstream out;
  out << heading << " - recent messages (oldest first):\n";

  std::size_t printed = 0;
  std::size_t total_chars = 0;
  bool truncated = false;

  for (const shadowed_message& message: messages) {
    if (!is_printable(message)) {
      continue;
    }

    std::string line = "[" + kind_label(message) + " #" +
        std::to_string(message.id_) + "] " +
        truncate(message_text(message), max_message_chars) + "\n";

    if (total_chars + line.size() > max_total_chars) {
      truncated = true;
      break;
    }

    total_chars += line.size();
    out << line;
    ++printed;
  }

  if (printed == 0) {
    return heading + " has no readable messages in that range.";
  }
  if (truncated) {
    out << "... (older messages omitted to fit the output budget)\n";
  }
  return out.str();
}

} // namespace detail

bool handles(std::string_view name) {
  return name == list_sessions_name || name == read_summary_name ||
      name == read_messages_name;
}

std::string execute(
    const felis::net::llm::ToolCall& call, const boost::json::object& args, const database& db,
    size_type current_session
) {
  const std::string_view name(call.name);

  if (name == list_sessions_name) {
    return detail::list_sessions_text(db, current_session);
  }

  const size_type id = detail::require_session_id(args);

  if (name == read_summary_name) {
    return detail::read_summary_text(db, id, current_session);
  }

  if (name == read_messages_name) {
    return detail::read_messages_text(
        db, id, current_session, detail::requested_message_count(args)
    );
  }

  throw std::runtime_error("Unknown session tool: " + call.name);
}

} // namespace felis::bell::session_tools
