// Contract cases: the runtime, its state across restarts, and its workers.

#include <atomic>

#include "contract/contract_support.hpp"

#include "linkobs/persist/snapshot.hpp"
#include "linkobs/runtime/worker.hpp"

namespace {

using namespace linkobs::contract;

LO_TEST(runtime, a_runtime_that_never_started_leaves_the_snapshot_alone) {
  TempPath path{"contract-not-started"};
  {
    Rig rig{make_config(path.path())};
    rig.declare("link-a");
    LO_CHECK(rig->stop().ok());
  }
  {
    Observatory idle(make_config(path.path()),
                     std::make_unique<ManualClock>(instant(kBaseInstant)));
    (void)idle.stop();
  }
  const SnapshotLoadResult loaded = read_snapshot(path.path(), make_default_policy());
  LO_REQUIRE(loaded.ok);
  LO_CHECK_EQ(loaded.contents.links.size(), static_cast<std::size_t>(1));
}

LO_TEST(runtime, a_snapshot_is_applied_completely_or_not_at_all) {
  TempPath path{"contract-atomic"};
  Rig rig{make_config(path.path())};
  rig.declare("link-a");
  LO_REQUIRE(rig->persist().status.ok());
  SnapshotContents contents = read_snapshot(path.path(), make_default_policy()).contents;
  LO_REQUIRE(contents.links.size() == 1U);
  contents.links.front().facts.id = derive_link_id("link-b");
  contents.links.front().facts.name = "link-b";
  // Decodes, and is refused when it is applied: more retired scopes than fit.
  StreamState stream{};
  stream.retired_scopes.resize(40U);
  contents.streams.emplace_back(SourceId::from_name("agent-0"), stream);
  LO_REQUIRE(write_snapshot(path.path(), contents, make_default_policy()).status.ok());
  LO_CHECK(!rig->reload().ok());
  LO_CHECK(rig->find_link("link-a").has_value());
  LO_CHECK(!rig->find_link("link-b").has_value());
}

LO_TEST(runtime, a_change_across_a_restart_is_recorded) {
  TempPath path{"contract-change"};
  // Five processes, each of them sees one state.
  for (int index = 0; index < 5; ++index) {
    Rig rig{make_config(path.path()), kBaseInstant + index * kSecond};
    rig.declare("link-a");
    Agent agent{*rig, "agent-0"};
    agent.position.revision = static_cast<std::uint64_t>(index) + 1U;
    agent.oper("link-a", index % 2 == 0 ? OperStateValue::Up : OperStateValue::Down,
               index * kSecond);
    LO_CHECK_EQ(rig.recorded("link-a", TransitionKind::OperStateChanged),
                static_cast<std::size_t>(index));
    if (index == 4) {
      LO_CHECK_EQ(rig.state("link-a"), LinkState::Flapping);
    }
    LO_CHECK(rig->stop().ok());
  }
}

LO_TEST(runtime, lost_freshness_is_no_change_of_the_link) {
  Rig rig{};
  rig.declare("link-a");
  Agent agent{*rig, "agent-0"};
  for (int round = 0; round < 3; ++round) {
    const Nanos start = round * 40 * kSecond;
    rig.at(start);
    agent.oper("link-a", OperStateValue::Up, start);
    rig.at(start + 35 * kSecond);
    agent.counter("link-a", octets_key(), 1U, start + 35 * kSecond);
  }
  rig.at(120 * kSecond);
  agent.oper("link-a", OperStateValue::Up, 120 * kSecond);
  LO_CHECK_EQ(rig.recorded("link-a", TransitionKind::OperStateChanged),
              static_cast<std::size_t>(0));
}

LO_TEST(runtime, a_refused_observation_does_not_change_the_topology) {
  Rig rig{};
  rig.declare("link-a");
  Agent agent{*rig, "agent-0"};
  agent.oper("link-a", OperStateValue::Up, 0);
  agent.position.generation = "gen-of-a-refused-value";
  agent.say("link-a", reported_util_key(), RatioReading{kPpbAcceptedMax + 1U}, 0);
  LO_CHECK_EQ(rig->fence_count(FenceReason::InvalidValue), static_cast<std::uint64_t>(1));
  LO_CHECK_EQ(rig.state("link-a"), LinkState::Healthy);
  LO_CHECK_EQ(rig.recorded("link-a", TransitionKind::GenerationChanged),
              static_cast<std::size_t>(0));
}

LO_TEST(runtime, a_link_nobody_declared_has_no_classification) {
  Rig rig{};
  rig.declare("link-a");
  Agent agent{*rig, "agent-0"};
  agent.oper("link-a", OperStateValue::Up, 0);
  LO_CHECK(rig->classify("link-a").has_value());
  LO_CHECK(!rig->classify("link-nobody-declared").has_value());
}

LO_TEST(runtime, every_declared_link_is_classified) {
  Rig rig{};
  rig.declare("link-a");
  rig.declare("link-b");
  Agent agent{*rig, "agent-0"};
  agent.oper("link-a", OperStateValue::Up, 0);
  const std::vector<Classification> all = rig->classify_all();
  LO_REQUIRE(all.size() == 2U);
  LO_CHECK((all[0].state == LinkState::Unknown) != (all[1].state == LinkState::Unknown));
}

LO_TEST(runtime, every_refusal_belongs_to_the_persisted_total) {
  TempPath path{"contract-refusals"};
  Rig rig{make_config(path.path())};
  rig.declare("link-a");
  Agent agent{*rig, "agent-0"};
  agent.oper("link-nobody-declared", OperStateValue::Up, 0);
  agent.position.generation = "gen-1";
  agent.oper("link-a", OperStateValue::Up, 0);
  agent.position.generation = "gen-0";
  agent.oper("link-a", OperStateValue::Up, 0);
  LO_CHECK_EQ(rig->statistics().records_fenced, static_cast<std::uint64_t>(2));
  LO_REQUIRE(rig->persist().status.ok());
  LO_CHECK_EQ(read_snapshot(path.path(), make_default_policy()).contents.total_fenced,
              static_cast<std::uint64_t>(2));
}

LO_TEST(runtime, an_implicit_link_needs_an_accepted_observation_and_keeps_its_name) {
  RuntimeConfig config = make_config();
  config.policy.allow_implicit_links = true;
  Rig rig{std::move(config)};
  Agent agent{*rig, "agent-0"};
  agent.say("link-z", reported_util_key(), RatioReading{kPpbAcceptedMax + 1U}, 0);
  LO_CHECK(rig->links().empty());
  agent.oper("link-z", OperStateValue::Up, 0);
  LO_REQUIRE(rig->links().size() == 1U);
  LO_CHECK_EQ(rig->links().front().facts.name, std::string{"link-z"});
}

LO_TEST(runtime, declarations_do_not_overtake_observations) {
  Batch batch{};
  const auto declare = [&batch](const char* generation) {
    ParsedRecord record{};
    record.kind = ParsedRecord::Kind::Link;
    record.link = make_link("link-a", 1000U, 1000U, generation);
    batch.records.push_back(std::move(record));
  };
  StreamPosition position{};
  for (const char* generation : {"gen-0", "gen-1", "gen-2"}) {
    declare(generation);
    position.generation = generation;
    for (int index = 0; index < 50; ++index) {
      ParsedRecord record{};
      record.kind = ParsedRecord::Kind::Observation;
      record.observation = make_oper("link-a", "agent-0", position, OperStateValue::Up,
                                     kBaseInstant, kBaseInstant);
      batch.records.push_back(std::move(record));
      position.revision += 1U;
    }
  }
  for (const std::size_t workers : {std::size_t{0}, std::size_t{3}}) {
    Rig rig{make_config({}, workers)};
    (void)rig->apply_source(make_source("agent-0"));
    LO_CHECK(rig->submit_batch(batch).ok());
    // Nor does a declaration that comes on its own.
    LO_CHECK(rig->apply_link(make_link("link-a", 1000U, 1000U, "gen-3")).ok());
    LO_CHECK(rig->stop().ok());
    LO_CHECK_EQ(rig->statistics().records_accepted, static_cast<std::uint64_t>(150));
    LO_CHECK_EQ(rig->statistics().records_fenced, static_cast<std::uint64_t>(0));
  }
}

LO_TEST(runtime, a_worker_pool_can_be_started_again) {
  WorkerPool pool{2U, 4U};
  std::atomic<int> handled{0};
  for (int round = 1; round <= 3; ++round) {
    LO_REQUIRE(pool.start([&handled](Batch&&) { handled.fetch_add(1); }).ok());
    LO_CHECK(pool.submit(0U, Batch{}).ok());
    LO_CHECK(pool.submit(1U, Batch{}).ok());
    pool.stop();
    LO_CHECK_EQ(handled.load(), 2 * round);
  }
}

}  // namespace
