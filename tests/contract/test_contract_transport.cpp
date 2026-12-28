// Contract cases: every request gets an answer, and the answer says what happened.

#include <thread>

#include "contract/contract_support.hpp"

#include "linkobs/transport/client.hpp"
#include "linkobs/transport/server.hpp"

namespace {

using namespace linkobs::contract;

/// A server on a loopback port of its own, stopped and joined at the end.
class Served {
 public:
  explicit Served(Observatory& observatory, std::size_t max_payload = 1024U * 1024U)
      : server_(observatory, options_for(max_payload)), listening_(server_.listen()) {
    if (listening_.ok()) {
      thread_ = std::thread([this]() { (void)server_.serve(); });
    }
  }
  ~Served() {
    server_.request_stop();
    if (thread_.joinable()) {
      thread_.join();
    }
  }
  Served(const Served&) = delete;
  Served& operator=(const Served&) = delete;

  [[nodiscard]] bool listening() const { return listening_.ok(); }
  [[nodiscard]] Status connect(TransportClient& client) {
    return client.connect("127.0.0.1", server_.bound_port());
  }

 private:
  [[nodiscard]] static ServerOptions options_for(std::size_t max_payload) {
    ServerOptions options{};
    options.host = "127.0.0.1";
    options.port = 0U;
    options.max_payload_bytes = max_payload;
    options.persist_on_close = false;
    return options;
  }

  TransportServer server_;
  Status listening_;
  std::thread thread_{};
};

[[nodiscard]] std::string declarations(int links) {
  std::string text = "v=1 kind=source name=wire authority=primary provenance=real\n";
  for (int index = 0; index < links; ++index) {
    text += "v=1 kind=link name=wire-" + to_dec(static_cast<std::uint64_t>(index)) +
            " link-kind=physical linkgen=gen-1 provenance=real\n";
  }
  return text;
}

[[nodiscard]] std::string observations(int count) {
  std::string text;
  for (int index = 0; index < count; ++index) {
    text += "v=1 kind=observation link=wire-0 metric=oper-state source=wire incarnation=boot-1 "
            "epoch=cfg-1 generation=gen-1 revision=" +
            to_dec(static_cast<std::uint64_t>(index) + 1U) +
            " observed-at=1700000000000000000 received-at=1700000000000000000 value=up\n";
  }
  return text;
}

LO_TEST(transport, an_acknowledgement_counts_the_records) {
  Rig rig{};
  Served served{*rig};
  LO_REQUIRE(served.listening());
  TransportClient client{};
  LO_REQUIRE(served.connect(client).ok());
  std::string response;
  LO_CHECK(client.push_records(declarations(1) + observations(3), response).ok());
  LO_CHECK_EQ(response, std::string{"records=3 rejected=0"});
}

LO_TEST(transport, a_push_above_the_batch_bound_is_refused_aloud) {
  RuntimeConfig config = make_config();
  config.policy.limits.max_records_per_batch = 4U;
  Rig rig{std::move(config)};
  Served served{*rig};
  LO_REQUIRE(served.listening());
  TransportClient client{};
  LO_REQUIRE(served.connect(client).ok());
  std::string response;
  LO_CHECK_EQ(client.push_records(declarations(1) + observations(3), response).code(),
              StatusCode::Rejected);
  LO_CHECK(client.push_records(declarations(1) + observations(2), response).ok());
}

LO_TEST(transport, an_answer_that_does_not_fit_is_answered_with_the_reason) {
  Rig rig{};
  Served served{*rig, 700U};
  LO_REQUIRE(served.listening());
  TransportClient client{};
  LO_REQUIRE(served.connect(client).ok());
  Batch batch = parse_batch(declarations(20), rig->config().policy).batch;
  LO_REQUIRE(rig->apply_batch(batch).ok());
  LO_REQUIRE(
      rig->apply_batch(parse_batch(observations(1), rig->config().policy).batch).ok());
  for (int index = 1; index < 20; ++index) {
    (void)rig->submit_observation(make_oper("wire-" + to_dec(static_cast<std::uint64_t>(index)),
                                            "wire",
                                            StreamPosition{"boot-1", "cfg-1", "gen-1",
                                                           static_cast<std::uint64_t>(index) + 1U},
                                            OperStateValue::Up, kBaseInstant, kBaseInstant));
  }
  std::string response;
  LO_CHECK_EQ(client.query_state("", response).code(), StatusCode::Rejected);
  LO_CHECK(client.ping(response).ok());
}

LO_TEST(transport, a_response_has_its_own_bound) {
  Rig rig{};
  LO_REQUIRE(rig->apply_batch(parse_batch(declarations(2), rig->config().policy).batch).ok());
  Served served{*rig};
  LO_REQUIRE(served.listening());
  ClientOptions options{};
  options.max_payload_bytes = 64U;
  TransportClient client{options};
  LO_REQUIRE(served.connect(client).ok());
  std::string response;
  const Status queried = client.query_state("wire-1", response);
  LO_CHECK_MSG(queried.ok(), queried.to_string());
  LO_CHECK(response.size() > 64U);
}

LO_TEST(transport, a_failed_exchange_ends_the_connection) {
  Rig rig{};
  LO_REQUIRE(rig->apply_batch(parse_batch(declarations(2), rig->config().policy).batch).ok());
  Served served{*rig};
  LO_REQUIRE(served.listening());
  ClientOptions options{};
  options.max_payload_bytes = 64U;
  options.max_response_bytes = 64U;
  TransportClient client{options};
  LO_REQUIRE(served.connect(client).ok());
  std::string response;
  LO_CHECK(!client.query_state("wire-1", response).ok());
  LO_CHECK_EQ(client.ping(response).code(), StatusCode::Cancelled);
  LO_REQUIRE(served.connect(client).ok());
  LO_CHECK(client.ping(response).ok());
}

LO_TEST(transport, the_policy_bounds_the_server) {
  Rig rig{};
  ServerOptions options{};
  options.max_connections = rig->config().policy.limits.max_transport_connections + 1U;
  TransportServer many{*rig, options};
  LO_CHECK_EQ(many.listen().code(), StatusCode::OutOfRange);
  options.max_connections = 1U;
  options.max_payload_bytes = rig->config().policy.limits.max_transport_payload_bytes + 1U;
  TransportServer large{*rig, options};
  LO_CHECK_EQ(large.listen().code(), StatusCode::OutOfRange);
}

}  // namespace
