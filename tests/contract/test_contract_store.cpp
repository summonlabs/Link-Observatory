// Contract cases: what a refused observation leaves behind, and which evidence is kept.

#include "contract/contract_support.hpp"

namespace {

using namespace linkobs::contract;

LO_TEST(store, a_refused_revision_is_not_a_missing_one) {
  // The same source reports a family that is disabled, a link nobody declared
  // and a value out of range between two samples of a counter.
  RuntimeConfig config = make_config();
  config.families.disable(MetricFamily::SignalQuality);
  Rig rig{std::move(config)};
  rig.declare("link-a");
  Agent agent{*rig, "agent-0"};
  agent.oper("link-a", OperStateValue::Up, 0);
  agent.counter("link-a", octets_key(), 1000U, 0);
  agent.say("link-a", quality_key(), QualityReading{kPpbFullScale, false}, 0);
  agent.oper("link-nobody-declared", OperStateValue::Up, 0);
  agent.say("link-a", reported_util_key(), RatioReading{kPpbAcceptedMax + 1U}, 0);
  agent.counter("link-a", octets_key(), 2000U, kSecond);
  rig.at(kSecond);
  LO_CHECK_EQ(rig->statistics().records_fenced, static_cast<std::uint64_t>(3));
  const FamilyReport octets = rig.report("link-a", octets_key());
  LO_CHECK_EQ(octets.completeness, Completeness::Complete);
  LO_CHECK(octets.has_derived);
  LO_CHECK_EQ(rig.state("link-a"), LinkState::Healthy);
  LO_CHECK_EQ(rig.recorded("link-a", TransitionKind::RevisionGap), static_cast<std::size_t>(0));
}

LO_TEST(store, a_refused_observation_keeps_the_scope_in_force) {
  Rig rig{};
  rig.declare("link-a");
  Agent primary{*rig, "agent-0"};
  Agent secondary{*rig, "agent-1", SourceAuthority::Secondary};
  secondary.admin("link-a", AdminStateValue::Enabled, 0);
  primary.oper("link-a", OperStateValue::Up, 2 * kSecond);
  // Older than the primary evidence, and the first word of a new incarnation.
  secondary.position.incarnation = "inc-1";
  secondary.oper("link-a", OperStateValue::Down, kSecond);
  LO_CHECK_EQ(rig->fence_count(FenceReason::AuthorityDowngrade), static_cast<std::uint64_t>(1));
  LO_CHECK(rig.report("link-a", admin_key()).has_value);
}

LO_TEST(store, newer_evidence_of_a_higher_authority_is_found_behind_the_latest) {
  Rig rig{};
  rig.declare("link-a");
  Agent primary{*rig, "agent-0"};
  Agent secondary{*rig, "agent-1", SourceAuthority::Secondary};
  primary.oper("link-a", OperStateValue::Up, 10 * kSecond);
  secondary.oper("link-a", OperStateValue::Up, 11 * kSecond);
  secondary.oper("link-a", OperStateValue::Down, 5 * kSecond);
  LO_CHECK_EQ(rig->fence_count(FenceReason::AuthorityDowngrade), static_cast<std::uint64_t>(1));
}

LO_TEST(store, a_source_that_reports_often_does_not_push_out_the_others) {
  Rig rig{};
  rig.declare("link-a");
  Agent primary{*rig, "agent-0"};
  Agent secondary{*rig, "agent-1", SourceAuthority::Secondary};
  primary.oper("link-a", OperStateValue::Down, 0);
  for (int index = 1; index <= 20; ++index) {
    secondary.oper("link-a", OperStateValue::Up, index * (kSecond / 10));
  }
  rig.at(2 * kSecond);
  LO_CHECK_EQ(rig.state("link-a"), LinkState::Down);
}

LO_TEST(store, the_bound_on_contenders_keeps_the_ones_that_decide) {
  RuntimeConfig config = make_config();
  config.policy.limits.max_contenders_per_key = 2U;
  Rig rig{std::move(config)};
  rig.declare("link-a");
  Agent primary{*rig, "agent-0"};
  primary.oper("link-a", OperStateValue::Down, 0);
  for (const char* name : {"agent-1", "agent-2", "agent-3"}) {
    Agent secondary{*rig, name, SourceAuthority::Secondary};
    secondary.oper("link-a", OperStateValue::Up, kSecond);
  }
  rig.at(kSecond);
  LO_CHECK_EQ(rig.state("link-a"), LinkState::Down);
  LO_CHECK_EQ(rig.report("link-a", oper_key()).contenders, static_cast<std::size_t>(2));
}

LO_TEST(store, a_clock_that_steps_back_does_not_close_a_gap) {
  Rig rig{};
  rig.declare("link-a");
  Agent agent{*rig, "agent-0"};
  rig.at(10 * kSecond);
  agent.oper("link-a", OperStateValue::Up, 10 * kSecond);
  agent.position.revision += 3U;
  agent.oper("link-a", OperStateValue::Up, 10 * kSecond);
  LO_CHECK_EQ(rig.report("link-a", oper_key()).completeness, Completeness::Incomplete);
  rig.at(9 * kSecond);
  LO_CHECK_EQ(rig.report("link-a", oper_key()).completeness, Completeness::Incomplete);
}

LO_TEST(store, a_slot_counts_what_it_refused) {
  Rig rig{};
  rig.declare("link-a");
  Agent agent{*rig, "agent-0"};
  agent.oper("link-a", OperStateValue::Up, 0);
  agent.position.revision = 1U;
  agent.oper("link-a", OperStateValue::Up, 0);
  agent.position.revision = 1U;
  agent.oper("link-a", OperStateValue::Down, 0);
  const std::vector<SlotView> views = rig->slot_views(derive_link_id("link-a"));
  LO_REQUIRE(views.size() == 1U);
  LO_CHECK_EQ(views.front().accepted, static_cast<std::uint64_t>(1));
  LO_CHECK_EQ(views.front().fenced, static_cast<std::uint64_t>(2));
}

LO_TEST(store, a_counter_that_changes_its_width_starts_again) {
  Rig rig{};
  rig.declare("link-a");
  Agent agent{*rig, "agent-0"};
  // Near the top of 32 bits, then a small 64 bit value: not a wrap.
  agent.say("link-a", octets_key(), CounterReading{4294967000ULL, CounterWidth::Bits32, false}, 0);
  agent.say("link-a", octets_key(), CounterReading{500U, CounterWidth::Bits64, false}, kSecond);
  // And forward: not a step.
  agent.say("link-a", octets_key(Direction::Out), CounterReading{1000U, CounterWidth::Bits32, false},
            0);
  agent.say("link-a", octets_key(Direction::Out), CounterReading{9000U, CounterWidth::Bits64, false},
            kSecond);
  rig.at(kSecond);
  for (const Direction direction : {Direction::In, Direction::Out}) {
    const FamilyReport octets = rig.report("link-a", octets_key(direction));
    LO_CHECK(!octets.has_delta);
    LO_CHECK_EQ(octets.derivation_fault, DerivationFault::CounterReset);
    LO_CHECK_EQ(octets.reset_count, static_cast<std::uint64_t>(1));
  }
}

}  // namespace
