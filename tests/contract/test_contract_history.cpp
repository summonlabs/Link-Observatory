// Contract cases: topology changes and the bounded history.

#include "contract/contract_support.hpp"

#include "linkobs/persist/snapshot.hpp"

namespace {

using namespace linkobs::contract;

[[nodiscard]] TransitionEvent event_of(std::string_view link, Nanos at) {
  TransitionEvent event{};
  event.link = derive_link_id(link);
  event.kind = TransitionKind::OperStateChanged;
  event.at = instant(at);
  return event;
}

LO_TEST(history, a_retired_topology_cannot_be_declared_again) {
  Rig rig{};
  rig.declare("link-a");
  Agent agent{*rig, "agent-0"};
  agent.position.generation = "gen-1";
  agent.oper("link-a", OperStateValue::Up, 0);
  LO_CHECK_EQ(rig->apply_link(make_link("link-a", 1000U, 1000U, "gen-0")).code(),
              StatusCode::Conflict);
  LO_CHECK(rig->apply_link(make_link("link-a", 1000U, 1000U, "gen-1")).ok());
}

LO_TEST(history, a_declared_topology_change_is_recorded) {
  Rig rig{};
  rig.declare("link-a");
  LO_CHECK(rig->apply_link(make_link("link-a", 1000U, 1000U, "gen-1")).ok());
  LO_CHECK(rig->apply_link(make_link("link-a", 1000U, 1000U, "gen-1")).ok());
  LO_CHECK_EQ(rig.recorded("link-a", TransitionKind::GenerationChanged),
              static_cast<std::size_t>(1));
}

LO_TEST(history, the_total_bound_holds_across_the_links) {
  Limits limits{};
  limits.max_transitions_per_link = 4U;
  limits.max_total_transitions = 6U;
  TransitionLog log{limits};
  std::size_t retained = 0;
  for (int link = 0; link < 5; ++link) {
    for (int index = 0; index < 4; ++index) {
      log.record(event_of("link-" + to_dec(static_cast<std::uint64_t>(link)), link * 10 + index));
    }
  }
  for (int link = 0; link < 5; ++link) {
    retained += log.events_for(derive_link_id("link-" + to_dec(static_cast<std::uint64_t>(link))));
  }
  LO_CHECK_EQ(retained, static_cast<std::size_t>(6));
  LO_CHECK_EQ(log.dropped_events(), static_cast<std::uint64_t>(14));
}

LO_TEST(history, an_event_is_dropped_only_once) {
  Limits limits{};
  limits.max_transitions_per_link = 4U;
  limits.max_total_transitions = 6U;
  TransitionLog log{limits};
  for (int index = 0; index < 12; ++index) {
    log.record(event_of("link-a", index));
  }
  LO_CHECK_EQ(log.events_for(derive_link_id("link-a")), static_cast<std::size_t>(4));
  LO_CHECK_EQ(log.dropped_events(), static_cast<std::uint64_t>(8));
}

LO_TEST(history, every_retained_transition_survives_a_restart) {
  TempPath path{"contract-history"};
  RuntimeConfig config = make_config(path.path());
  config.policy.limits.max_result_rows = 8U;
  config.policy.limits.max_transitions_per_link = 30U;
  {
    Rig rig{config};
    rig.declare("link-a");
    rig.declare("link-b");
    Agent agent{*rig, "agent-0"};
    agent.oper("link-b", OperStateValue::Up, 0);
    for (int index = 0; index < 60; ++index) {
      agent.oper("link-a", index % 2 == 0 ? OperStateValue::Up : OperStateValue::Down, index);
    }
    LO_CHECK(rig->stop().ok());
  }
  Rig rig{config};
  LO_REQUIRE(rig.started().ok());
  const std::optional<Classification> quiet = rig->classify("link-b");
  const std::optional<Classification> busy = rig->classify("link-a");
  LO_REQUIRE(quiet.has_value() && busy.has_value());
  // The registration and the first classification of the quiet link are older
  // than everything the busy one recorded.
  LO_CHECK_EQ(quiet->transitions, static_cast<std::size_t>(2));
  LO_CHECK_EQ(busy->transitions, static_cast<std::size_t>(30));
  // What the busy link had to drop is still on record.
  LO_CHECK(busy->dropped_transitions > 0U);
}

}  // namespace
