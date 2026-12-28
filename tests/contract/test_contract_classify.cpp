// Contract cases: the classification does not depend on order, and the worst indicator decides.

#include "contract/contract_support.hpp"

namespace {

using namespace linkobs::contract;

LO_TEST(classify, a_quality_of_zero_is_the_worst_quality) {
  Rig rig{};
  rig.declare("link-a");
  Agent agent{*rig, "agent-0"};
  agent.oper("link-a", OperStateValue::Up, 0);
  agent.say("link-a", quality_key(Direction::In), QualityReading{0U, false}, 0);
  agent.say("link-a", quality_key(Direction::Out), QualityReading{kPpbFullScale, false}, 0);
  LO_CHECK_EQ(rig.state("link-a"), LinkState::Degraded);
}

LO_TEST(classify, the_worst_error_class_decides) {
  Rig rig{};
  rig.declare("link-a");
  Agent agent{*rig, "agent-0"};
  agent.oper("link-a", OperStateValue::Up, 0);
  for (const Nanos at : {Nanos{0}, kSecond}) {
    const std::uint64_t step = at == 0 ? 0U : 1U;
    agent.counter("link-a", octets_key(), step * 1000000U, at);
    agent.counter("link-a", errors_key(Direction::In, ErrorClass::Crc), step * 100000U, at);
    agent.counter("link-a", errors_key(Direction::In, ErrorClass::Other), 0U, at);
  }
  rig.at(kSecond);
  LO_CHECK_EQ(rig.state("link-a"), LinkState::Erroring);
}

LO_TEST(classify, errors_are_measured_against_their_own_direction) {
  Rig rig{};
  rig.declare("link-a", 1000000000000ULL);
  Agent agent{*rig, "agent-0"};
  agent.oper("link-a", OperStateValue::Up, 0);
  for (const Nanos at : {Nanos{0}, kSecond}) {
    const std::uint64_t step = at == 0 ? 0U : 1U;
    agent.counter("link-a", octets_key(Direction::In), step * 10000000000ULL, at);
    agent.counter("link-a", octets_key(Direction::Out), step * 1000U, at);
    agent.counter("link-a", errors_key(Direction::Out), step * 500U, at);
  }
  rig.at(kSecond);
  LO_CHECK_EQ(rig.report("link-a", errors_key(Direction::Out)).ratio_ppb,
              static_cast<std::uint64_t>(500000000));
  LO_CHECK_EQ(rig.state("link-a"), LinkState::Erroring);
}

LO_TEST(classify, a_conflict_does_not_depend_on_who_reported_last) {
  for (const bool swapped : {false, true}) {
    Rig rig{};
    rig.declare("link-a");
    Agent first{*rig, "agent-1"};
    Agent second{*rig, "agent-2"};
    first.oper("link-a", OperStateValue::Up, 0);
    const auto busy = [&first]() {
      first.counter("link-a", octets_key(), 0U, 0);
      first.counter("link-a", octets_key(), 100000000U, 2 * kSecond);
    };
    const auto idle = [&second]() {
      second.counter("link-a", octets_key(), 0U, 0);
      second.counter("link-a", octets_key(), 1000U, kSecond);
    };
    if (swapped) {
      idle();
      busy();
    } else {
      busy();
      idle();
    }
    rig.at(2 * kSecond);
    LO_CHECK_EQ(rig.report("link-a", octets_key()).conflict, ConflictState::Conflicting);
    LO_CHECK_EQ(rig.state("link-a"), LinkState::Conflicting);
  }
}

LO_TEST(classify, what_was_not_compared_is_not_corroborated) {
  Rig rig{};
  rig.declare("link-a");
  Agent first{*rig, "agent-1"};
  Agent second{*rig, "agent-2"};
  first.counter("link-a", octets_key(), 5U, 0);
  second.counter("link-a", octets_key(), 5U, 0);
  LO_CHECK(rig.report("link-a", octets_key()).conflict != ConflictState::Corroborated);
}

LO_TEST(classify, a_stale_sample_supports_no_rate) {
  Rig rig{};
  rig.declare("link-a");
  Agent agent{*rig, "agent-0"};
  agent.counter("link-a", octets_key(), 0U, 0);
  agent.counter("link-a", octets_key(), 1000000U, 20 * kSecond);
  rig.at(20 * kSecond);
  LO_CHECK(rig.report("link-a", octets_key()).has_derived);
  // The older sample is past its fresh window, the newer one is not.
  rig.at(35 * kSecond);
  const FamilyReport octets = rig.report("link-a", octets_key());
  LO_CHECK_EQ(octets.freshness, Freshness::Fresh);
  LO_CHECK(!octets.has_derived);
  LO_CHECK_EQ(octets.derivation_fault, DerivationFault::StaleSample);
}

}  // namespace
