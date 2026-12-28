// Contract cases: the snapshot keeps the state that was saved.

#include <chrono>
#include <fstream>
#include <sstream>
#include <thread>

#include "contract/contract_support.hpp"

#include "linkobs/persist/snapshot.hpp"

#if defined(_WIN32)
#include <windows.h>
#endif

namespace {

using namespace linkobs::contract;

[[nodiscard]] std::string read_file(const std::string& path) {
  std::ifstream stream(path, std::ios::binary);
  std::ostringstream buffer;
  buffer << stream.rdbuf();
  return buffer.str();
}

void damage(const std::string& path) {
  std::string bytes = read_file(path);
  bytes[bytes.size() / 2U] = static_cast<char>(bytes[bytes.size() / 2U] ^ 0x5A);
  std::ofstream stream(path, std::ios::binary | std::ios::trunc);
  stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

LO_TEST(persist, a_damaged_snapshot_does_not_take_the_place_of_the_backup) {
  TempPath path{"contract-backup"};
  {
    Rig rig{make_config(path.path())};
    rig.declare("link-a");
    LO_REQUIRE(rig->persist().status.ok());
    LO_REQUIRE(rig->persist().status.ok());
    LO_REQUIRE(rig->stop().ok());
  }
  damage(path.path());
  Rig rig{make_config(path.path())};
  LO_REQUIRE(rig->loaded_from_backup());
  LO_REQUIRE(rig->persist().status.ok());
  LO_CHECK(read_snapshot(snapshot_backup_path(path.path()), make_default_policy()).ok);
  LO_CHECK(read_snapshot(path.path(), make_default_policy()).ok);
}

LO_TEST(persist, a_slot_holds_what_the_policy_allows) {
  TempPath path{"contract-large-slot"};
  RuntimeConfig config = make_config(path.path());
  config.policy.limits.max_evidence_per_key = 1500U;
  {
    Rig rig{config};
    rig.declare("link-a");
    Agent agent{*rig, "agent-0"};
    for (int index = 0; index < 1200; ++index) {
      agent.oper("link-a", OperStateValue::Up, index);
    }
    LO_CHECK(rig->stop().ok());
  }
  Rig rig{config};
  LO_CHECK_MSG(rig.started().ok(), rig.started().to_string());
  LO_CHECK(rig->restored_from_snapshot());
}

#if defined(_WIN32)
LO_TEST(persist, saving_does_not_stop_the_runtime) {
  TempPath path{"contract-held"};
  Rig rig{make_config(path.path())};
  rig.declare("link-a");
  LO_REQUIRE(rig->persist().status.ok());
  // A reader holds the file, so the next save has to wait until it lets go. It
  // lets go once the runtime has answered a query.
  const HANDLE held = ::CreateFileA(path.path().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  LO_REQUIRE(held != INVALID_HANDLE_VALUE);
  Status saved{};
  std::thread writer([&rig, &saved]() { saved = rig->persist().status; });
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  LO_CHECK(rig->classify("link-a").has_value());
  ::CloseHandle(held);
  writer.join();
  LO_CHECK_MSG(saved.ok(), saved.to_string());
}

LO_TEST(persist, a_snapshot_that_cannot_be_opened_is_not_an_empty_start) {
  TempPath path{"contract-locked"};
  {
    Rig rig{make_config(path.path())};
    rig.declare("link-a");
    LO_REQUIRE(rig->persist().status.ok());
    LO_REQUIRE(rig->stop().ok());
  }
  const HANDLE held = ::CreateFileA(path.path().c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
  LO_REQUIRE(held != INVALID_HANDLE_VALUE);
  Observatory observatory(make_config(path.path()),
                          std::make_unique<ManualClock>(instant(kBaseInstant)));
  const Status started = observatory.start();
  ::CloseHandle(held);
  LO_CHECK_EQ(started.code(), StatusCode::IoError);
}
#endif

}  // namespace
