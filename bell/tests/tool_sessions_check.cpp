// Checks the session-reading tools: `list_sessions`, `read_session_summary` and
// `read_session_messages` read another session's rows through the database, omit
// the session the turn is running in, and degrade to an ordinary `Tool error: …`
// result for a bad id or the current session. They are offered only with the
// `session_history` capability, so they can be enabled without any other tool.
//
//   tool-sessions-check [data_root]
//
// The root defaults to a throwaway directory under /tmp.

#include "tools.hpp"
#include "database.hpp"
#include "message.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

using namespace felis::bell;

static int failures = 0;

static void check(bool ok, const char* what) {
  std::printf("%-60s %s\n", what, ok ? "ok" : "FAIL");
  std::fflush(stdout);
  if (!ok) {
    ++failures;
  }
}

static void append(database& db, std::uint32_t session_id, const std::string& text, message_kind kind) {
  shadowed_message message(text, kind);
  message.session_id_ = session_id;
  db.insert_message(message);
}

static felis::net::llm::ToolCall tool_call(const std::string& name, const std::string& arguments) {
  felis::net::llm::ToolCall call;
  call.id = "call-" + name;
  call.name = name;
  call.arguments = arguments;
  return call;
}

static tool_capabilities session_caps() {
  return tool_capabilities(
      static_cast<tool_capabilities::store_type>(tool_capability::session_history)
  );
}

static bool offered(const boost::json::array& definitions, const std::string& name) {
  for (const boost::json::value& value: definitions) {
    if (std::string(value.as_object().at("function").as_object().at("name").as_string()) == name) {
      return true;
    }
  }
  return false;
}

static std::string run(
    const database& db, const std::string& name, const std::string& arguments,
    size_type current_session
) {
  return execute_local_tool(
      tool_call(name, arguments), {}, std::nullopt, session_caps(), std::nullopt,
      std::stop_token{}, &db, current_session
  );
}

int main(int argc, char** argv) {
  const std::filesystem::path root = argc > 1
      ? std::filesystem::path(argv[1])
      : std::filesystem::path("/tmp/local-notebook-tool-sessions");

  std::error_code ignored;
  std::filesystem::remove_all(root, ignored);
  std::filesystem::create_directories(root, ignored);

  database db((root / "sessions.sqlite3").string());

  const std::uint32_t alpha = db.insert_session(shadowed_session(0, "Alpha session"));
  const std::uint32_t beta = db.insert_session(shadowed_session(0, "Beta session"));

  append(db, alpha, "Alpha summary: worked on the parser.", message_kind::inline_compact);
  append(db, alpha, "Hello from alpha.", message_kind::user_prompt);
  append(db, alpha, "Reply from alpha.", message_kind::assistant_output);
  append(db, beta, "Beta prompt.", message_kind::user_prompt);

  const size_type current(beta);

  // list_sessions: shows the other session and hides the current one.
  {
    const std::string out = run(db, "list_sessions", "{}", current);
    check(out.find("Alpha session") != std::string::npos, "list_sessions shows another session");
    check(out.find("Beta session") == std::string::npos, "list_sessions hides the current session");
  }

  // read_session_summary: returns the newest inline summary.
  {
    const std::string out = run(
        db, "read_session_summary",
        "{\"session_id\": " + std::to_string(alpha) + "}", current
    );
    check(out.find("Alpha summary") != std::string::npos, "read_session_summary returns the summary");
    check(out.find("Alpha session") != std::string::npos, "read_session_summary names the session");
  }

  // read_session_messages: returns the recent prose, oldest first.
  {
    const std::string out = run(
        db, "read_session_messages",
        "{\"session_id\": " + std::to_string(alpha) + ", \"count\": 5}", current
    );
    check(out.find("Hello from alpha.") != std::string::npos, "read_session_messages returns the prompt");
    check(out.find("Reply from alpha.") != std::string::npos, "read_session_messages returns the reply");
    check(
        out.find("Hello from alpha.") < out.find("Reply from alpha."),
        "read_session_messages keeps oldest-first order"
    );
  }

  // Refusals never throw out of `execute_local_tool`.
  {
    const std::string out = run(
        db, "read_session_messages",
        "{\"session_id\": " + std::to_string(beta) + "}", current
    );
    check(out.rfind("Tool error:", 0) == 0, "reading the current session is refused");
  }

  {
    const std::string out = run(db, "read_session_summary", "{\"session_id\": 999999}", current);
    check(out.rfind("Tool error:", 0) == 0, "an unknown session id becomes a tool error");
  }

  {
    const std::string out = run(db, "read_session_summary", "{}", current);
    check(out.rfind("Tool error:", 0) == 0, "a missing session_id becomes a tool error");
  }

  // Without the capability the tool is refused, even when other tools are on.
  {
    const tool_capabilities read_only(
        static_cast<tool_capabilities::store_type>(tool_capability::repo_read)
    );
    const std::string out = execute_local_tool(
        tool_call("list_sessions", "{}"), {}, std::nullopt, read_only, std::nullopt,
        std::stop_token{}, &db, current
    );
    check(out.rfind("Tool error:", 0) == 0, "session tools refuse without the capability");
  }

  // The definitions carry the tools only when the capability is set.
  {
    const boost::json::array with_cap = tool_definitions(session_caps());
    check(
        offered(with_cap, "list_sessions") && offered(with_cap, "read_session_summary") &&
            offered(with_cap, "read_session_messages"),
        "tool_definitions offers the session tools with the capability"
    );

    const boost::json::array read_only = tool_definitions(tool_capabilities(
        static_cast<tool_capabilities::store_type>(tool_capability::repo_read)
    ));
    check(
        !offered(read_only, "list_sessions") && !offered(read_only, "read_session_summary") &&
            !offered(read_only, "read_session_messages"),
        "tool_definitions withholds the session tools without the capability"
    );
  }

  std::printf(
      "\n%s (%d failure(s))\n", failures == 0 ? "ALL PASSED" : "FAILED", failures
  );
  return failures == 0 ? 0 : 1;
}
