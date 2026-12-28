// Contract cases: the command line reports what it refused.

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

#include "contract/contract_support.hpp"

#include "linkobs/persist/snapshot.hpp"

#ifdef LINKOBS_CLI_PATH
namespace {

using namespace linkobs::contract;

struct Outcome {
  int exit_code{-1};
  std::string output{};
};

[[nodiscard]] std::string quote(const std::string& text) { return "\"" + text + "\""; }

[[nodiscard]] Outcome linkobs_cli(const std::string& arguments) {
  TempPath captured{"contract-cli-output-" +
                    to_dec(static_cast<std::uint64_t>(
                        std::chrono::steady_clock::now().time_since_epoch().count()))};
#if defined(_WIN32)
  // "call" keeps the shell from splitting a quoted path.
  const std::string shell = "call ";
#else
  const std::string shell{};
#endif
  const std::string command = shell + quote(LINKOBS_CLI_PATH) + " " + arguments + " > " +
                              quote(captured.path()) + " 2>&1";
  Outcome outcome{};
  outcome.exit_code = std::system(command.c_str());
  std::ifstream stream(captured.path(), std::ios::binary);
  std::ostringstream buffer;
  buffer << stream.rdbuf();
  outcome.output = buffer.str();
  return outcome;
}

void write_file(const std::string& path, const std::string& text) {
  std::ofstream stream(path, std::ios::binary | std::ios::trunc);
  stream << text;
}

constexpr std::string_view kNow = " --now-ns 1700000000000000000";

[[nodiscard]] std::string link_lines(int count) {
  std::string text;
  for (int index = 0; index < count; ++index) {
    text += "v=1 kind=link name=link-" + to_dec(static_cast<std::uint64_t>(index)) +
            " link-kind=physical linkgen=gen-1 provenance=real\n";
  }
  return text;
}

LO_TEST(cli, an_input_above_the_batch_bound_is_a_failure) {
  TempPath database{"contract-cli-bound"};
  TempPath input{"contract-cli-bound-input"};
  write_file(input.path(), link_lines(4097));
  const Outcome outcome = linkobs_cli("ingest --db " + quote(database.path()) + " --input " +
                                      quote(input.path()) + std::string{kNow});
  LO_CHECK_EQ(outcome.exit_code, 2);
  LO_CHECK(!snapshot_exists(database.path()));
}

LO_TEST(cli, a_refused_declaration_is_a_failure) {
  TempPath database{"contract-cli-conflict"};
  TempPath input{"contract-cli-conflict-input"};
  write_file(input.path(),
             "v=1 kind=source name=agent authority=primary provenance=real\n"
             "v=1 kind=source name=agent authority=secondary provenance=real\n");
  const Outcome outcome = linkobs_cli("ingest --db " + quote(database.path()) + " --input " +
                                      quote(input.path()) + std::string{kNow});
  LO_CHECK_EQ(outcome.exit_code, 2);
}

LO_TEST(cli, a_malformed_option_is_a_usage_error) {
  TempPath database{"contract-cli-options"};
  const std::string db = " --db " + quote(database.path());
  for (const std::string& command :
       {"classify" + db + " --now-ns soon", "classify" + db + " --now-ns",
        "classify" + db + " --now-ns=", "history" + db + " --limit many",
        "inspect" + db + " --lnik link-a", "classify" + db + " link-a",
        std::string{"selftest --seed -1"}, std::string{"inspect --db"}}) {
    const Outcome outcome = linkobs_cli(command);
    LO_CHECK_MSG(outcome.exit_code == 1, command + ": " + outcome.output);
  }
}

LO_TEST(cli, a_snapshot_is_verified_under_the_bounds_it_was_written_with) {
  TempPath database{"contract-cli-verify"};
  const std::string common = " --db " + quote(database.path()) + " --max-links 5000";
  for (const char* prefix : {"a", "b"}) {
    TempPath input{std::string{"contract-cli-verify-"} + prefix};
    std::string text = link_lines(2500);
    std::size_t at = 0;
    while ((at = text.find("name=link-", at)) != std::string::npos) {
      text.replace(at, 10U, std::string{"name=link"} + prefix);
    }
    write_file(input.path(), text);
    LO_REQUIRE(linkobs_cli("ingest" + common + " --input " + quote(input.path()) +
                           std::string{kNow})
                   .exit_code == 0);
  }
  const Outcome verified = linkobs_cli("verify" + common);
  LO_CHECK_MSG(verified.exit_code == 0, verified.output);
  LO_CHECK(verified.output.find("links=5000") != std::string::npos);
}

}  // namespace
#endif
