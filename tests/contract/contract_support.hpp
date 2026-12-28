// Shared helpers of the contract cases.

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "support/fixtures.hpp"
#include "support/harness.hpp"

#include "linkobs/core/text.hpp"
#include "linkobs/runtime/observatory.hpp"

namespace linkobs::contract {

using namespace linkobs;
using namespace linkobs::test;

inline constexpr Nanos kSecond = 1000000000LL;

/// A runtime on a manual clock.
class Rig {
 public:
  explicit Rig(RuntimeConfig config = make_config(), Nanos start = kBaseInstant) {
    auto clock = std::make_unique<ManualClock>(instant(start));
    clock_ = clock.get();
    observatory_ = std::make_unique<Observatory>(std::move(config), std::move(clock));
    started_ = observatory_->start();
  }

  [[nodiscard]] Observatory& operator*() { return *observatory_; }
  [[nodiscard]] Observatory* operator->() { return observatory_.get(); }
  [[nodiscard]] const Status& started() const { return started_; }

  void at(Nanos offset) { clock_->set(instant(kBaseInstant + offset)); }

  void declare(std::string_view link, std::uint64_t capacity = 1000000000ULL) {
    (void)observatory_->apply_source(make_source("agent-0"));
    (void)observatory_->apply_link(make_link(link, capacity, capacity));
  }

  [[nodiscard]] LinkState state(std::string_view link) {
    const std::optional<Classification> found = observatory_->classify(link);
    return found.has_value() ? found->state : LinkState::Unknown;
  }

  [[nodiscard]] std::vector<TransitionEvent> history(std::string_view link) {
    return observatory_->transitions(derive_link_id(link), 4096U);
  }

  [[nodiscard]] std::size_t recorded(std::string_view link, TransitionKind kind) {
    std::size_t count = 0;
    for (const TransitionEvent& event : history(link)) {
      count += event.kind == kind ? 1U : 0U;
    }
    return count;
  }

  /// The report of one key, or an empty one.
  [[nodiscard]] FamilyReport report(std::string_view link, const MetricKey& key) {
    const std::optional<Classification> found = observatory_->classify(link);
    if (found.has_value()) {
      for (const FamilyReport& candidate : found->families) {
        if (candidate.key == key) {
          return candidate;
        }
      }
    }
    return FamilyReport{};
  }

 private:
  ManualClock* clock_{nullptr};
  std::unique_ptr<Observatory> observatory_{};
  Status started_{};
};

/// A source stream that numbers its own revisions. Times are relative to the
/// base instant.
class Agent {
 public:
  Agent(Observatory& observatory, std::string name,
        SourceAuthority authority = SourceAuthority::Primary)
      : observatory_(observatory), name_(std::move(name)) {
    (void)observatory_.apply_source(make_source(name_, authority));
  }

  void say(std::string_view link, const MetricKey& key, MetricPayload payload, Nanos offset) {
    (void)observatory_.submit_observation(make_observation(link, name_, key, std::move(payload),
                                                           position, kBaseInstant + offset,
                                                           kBaseInstant + offset));
    position.revision += 1U;
  }
  void oper(std::string_view link, OperStateValue value, Nanos offset) {
    say(link, oper_key(), OperStateReading{value}, offset);
  }
  void admin(std::string_view link, AdminStateValue value, Nanos offset) {
    say(link, admin_key(), AdminStateReading{value}, offset);
  }
  void counter(std::string_view link, const MetricKey& key, std::uint64_t raw, Nanos offset) {
    say(link, key, CounterReading{raw, CounterWidth::Bits64, false}, offset);
  }

  StreamPosition position{};

 private:
  Observatory& observatory_;
  std::string name_;
};

}  // namespace linkobs::contract
