// Contract cases: instants, metric keys and bounds.

#include <limits>

#include "contract/contract_support.hpp"

namespace {

using namespace linkobs::contract;

LO_TEST(domain, an_instant_far_in_the_past_is_not_fresh) {
  Rig rig{};
  rig.declare("link-a");
  Agent agent{*rig, "agent-0"};
  constexpr Nanos ancient = std::numeric_limits<Nanos>::min() + 1;
  (void)rig->submit_observation(
      make_oper("link-a", "agent-0", agent.position, OperStateValue::Up, ancient, ancient));
  LO_CHECK_EQ(rig.report("link-a", oper_key()).freshness, Freshness::Expired);
  LO_CHECK_EQ(rig.state("link-a"), LinkState::Stale);

  CounterSample sample{};
  sample.observed_at = instant(ancient);
  sample.received_at = instant(ancient);
  LO_CHECK_EQ(classify_sample_freshness(
                  sample, instant(kBaseInstant),
                  freshness_policy_for(make_default_policy(), MetricFamily::Octets)),
              Freshness::Expired);
}

LO_TEST(domain, a_printed_metric_key_parses) {
  for (const MetricKey& key : {MetricKey{MetricFamily::Errors, Direction::Unknown, ErrorClass::Crc},
                               MetricKey{MetricFamily::Discards, Direction::Unknown,
                                         ErrorClass::Congestion}}) {
    const Result<MetricKey> parsed = MetricKey::parse(key.to_string());
    LO_REQUIRE(parsed.ok());
    LO_CHECK(parsed.value() == key);
  }
}

LO_TEST(domain, the_queue_depth_is_bounded) {
  RuntimeConfig config = make_config();
  config.queue_depth = config.policy.limits.max_ingest_queue_depth;
  LO_CHECK(validate(config).ok());
  config.queue_depth += 1U;
  LO_CHECK(!validate(config).ok());
}

}  // namespace
