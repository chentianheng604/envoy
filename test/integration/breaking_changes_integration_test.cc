#include <memory>
#include <string>

#include "envoy/registry/registry.h"
#include "envoy/runtime/extensible_runtime.h"

#include "source/common/runtime/breaking_changes.h"
#include "source/common/runtime/runtime_features.h"

#include "test/integration/http_integration.h"
#include "test/test_common/registry.h"
#include "test/test_common/utility.h"

#include "absl/flags/flag.h"
#include "gtest/gtest.h"

namespace Envoy {

using ::testing::HasSubstr;
using ::testing::Not;

class Http1BreakingChangesTest : public testing::TestWithParam<Network::Address::IpVersion>,
                                 public HttpIntegrationTest {
public:
  Http1BreakingChangesTest() : HttpIntegrationTest(Http::CodecType::HTTP1, GetParam()) {}

  void TearDown() override { absl::SetFlag(&FLAGS_breaking_change_observability_enabled, false); }
};

INSTANTIATE_TEST_SUITE_P(IpVersions, Http1BreakingChangesTest,
                         testing::ValuesIn(TestEnvironment::getIpVersionsForTest()),
                         TestUtility::ipTestParamsToString);

TEST_P(Http1BreakingChangesTest, TestEnabledBreakingChange) {
  config_helper_.addConfigModifier([](envoy::config::bootstrap::v3::Bootstrap& bootstrap) {
    bootstrap.set_enable_breaking_changes_observability(true);
  });
  useAccessLog("%FILTER_STATE(envoy.breaking_changes_tracker:PLAIN)%");
  config_helper_.prependFilter(R"EOF(
name: breaking-change-filter
typed_config:
  "@type": type.googleapis.com/test.integration.filters.BreakingChangeFilterConfig
)EOF");
  initialize();

  codec_client_ = makeHttpConnection(lookupPort("http"));
  default_request_headers_.addCopy("test_enabled_breaking_change", "true");
  auto response =
      sendRequestAndWaitForResponse(default_request_headers_, 0, default_response_headers_, 0);
  EXPECT_TRUE(response->complete());
  EXPECT_EQ("200", response->headers().getStatusValue());

  ASSERT_NE(upstream_request_, nullptr);
  EXPECT_TRUE(upstream_request_->headers()
                  .get(Http::LowerCaseString("test_enabled_breaking_change"))
                  .empty());

  const std::string log = waitForAccessLog(access_log_name_);
  EXPECT_THAT(log, HasSubstr("test_enabled_breaking_change"));
  EXPECT_THAT(log, Not(HasSubstr("test_disabled_breaking_change")));
}

TEST_P(Http1BreakingChangesTest, TestDisabledBreakingChange) {
  config_helper_.addConfigModifier([](envoy::config::bootstrap::v3::Bootstrap& bootstrap) {
    bootstrap.set_enable_breaking_changes_observability(true);
  });
  useAccessLog("%FILTER_STATE(envoy.breaking_changes_tracker:PLAIN)%");
  config_helper_.prependFilter(R"EOF(
name: breaking-change-filter
typed_config:
  "@type": type.googleapis.com/test.integration.filters.BreakingChangeFilterConfig
)EOF");
  initialize();

  codec_client_ = makeHttpConnection(lookupPort("http"));
  default_request_headers_.addCopy("test_disabled_breaking_change", "true");
  auto response =
      sendRequestAndWaitForResponse(default_request_headers_, 0, default_response_headers_, 0);
  EXPECT_TRUE(response->complete());
  EXPECT_EQ("200", response->headers().getStatusValue());

  ASSERT_NE(upstream_request_, nullptr);
  EXPECT_FALSE(upstream_request_->headers()
                   .get(Http::LowerCaseString("test_disabled_breaking_change"))
                   .empty());

  const std::string log = waitForAccessLog(access_log_name_);
  EXPECT_THAT(log, HasSubstr("test_disabled_breaking_change"));
  EXPECT_THAT(log, Not(HasSubstr("test_enabled_breaking_change")));
}

TEST_P(Http1BreakingChangesTest,
       TestDisabledBreakingChangeEnabledManuallyAndObservabilityDisabled) {
  config_helper_.addRuntimeOverride("envoy.reloadable_features.test_disabled_breaking_change",
                                    "true");
  useAccessLog("%FILTER_STATE(envoy.breaking_changes_tracker:PLAIN)%");
  config_helper_.prependFilter(R"EOF(
name: breaking-change-filter
typed_config:
  "@type": type.googleapis.com/test.integration.filters.BreakingChangeFilterConfig
)EOF");
  initialize();

  codec_client_ = makeHttpConnection(lookupPort("http"));
  default_request_headers_.addCopy("test_disabled_breaking_change", "true");
  auto response =
      sendRequestAndWaitForResponse(default_request_headers_, 0, default_response_headers_, 0);
  EXPECT_TRUE(response->complete());
  EXPECT_EQ("200", response->headers().getStatusValue());

  ASSERT_NE(upstream_request_, nullptr);
  // Header is removed as the breaking change is enabled.
  EXPECT_TRUE(upstream_request_->headers()
                  .get(Http::LowerCaseString("test_disabled_breaking_change"))
                  .empty());

  const std::string log = waitForAccessLog(access_log_name_);
  // Since observability is disabled, there is nothing in the access log.
  EXPECT_THAT(log, Not(HasSubstr("test_disabled_breaking_change")));
  EXPECT_THAT(log, Not(HasSubstr("test_enabled_breaking_change")));
}

TEST_P(Http1BreakingChangesTest, ObservabilityDisabled) {
  useAccessLog("%FILTER_STATE(envoy.breaking_changes_tracker:PLAIN)%");
  config_helper_.prependFilter(R"EOF(
name: breaking-change-filter
typed_config:
  "@type": type.googleapis.com/test.integration.filters.BreakingChangeFilterConfig
)EOF");
  initialize();

  codec_client_ = makeHttpConnection(lookupPort("http"));
  default_request_headers_.addCopy("test_enabled_breaking_change", "true");
  default_request_headers_.addCopy("test_disabled_breaking_change", "true");
  auto response =
      sendRequestAndWaitForResponse(default_request_headers_, 0, default_response_headers_, 0);
  EXPECT_TRUE(response->complete());
  EXPECT_EQ("200", response->headers().getStatusValue());

  const std::string log = waitForAccessLog(access_log_name_);
  EXPECT_THAT(log, Not(HasSubstr("test_enabled_breaking_change")));
  EXPECT_THAT(log, Not(HasSubstr("test_disabled_breaking_change")));
}

TEST_P(Http1BreakingChangesTest, ObservabilityEnabledInBootstrap) {
  config_helper_.addConfigModifier([](envoy::config::bootstrap::v3::Bootstrap& bootstrap) {
    bootstrap.set_enable_breaking_changes_observability(true);
  });
  useAccessLog("%FILTER_STATE(envoy.breaking_changes_tracker:PLAIN)%");
  config_helper_.prependFilter(R"EOF(
name: breaking-change-filter
typed_config:
  "@type": type.googleapis.com/test.integration.filters.BreakingChangeFilterConfig
)EOF");
  initialize();

  codec_client_ = makeHttpConnection(lookupPort("http"));
  default_request_headers_.addCopy("test_enabled_breaking_change", "true");
  default_request_headers_.addCopy("test_disabled_breaking_change", "true");
  auto response =
      sendRequestAndWaitForResponse(default_request_headers_, 0, default_response_headers_, 0);
  EXPECT_TRUE(response->complete());
  EXPECT_EQ("200", response->headers().getStatusValue());

  const std::string log = waitForAccessLog(access_log_name_);
  EXPECT_THAT(log, HasSubstr("test_enabled_breaking_change"));
  EXPECT_THAT(log, HasSubstr("test_disabled_breaking_change"));
}

// An extensible runtime provider that enables test_disabled_breaking_change only for the requests
// that carry the "enable-breaking-change" header. Every other feature keeps its runtime value.
class PerRequestTestProvider : public ExtensibleRuntime::Provider {
public:
  bool runtimeFeatureEnabled(absl::string_view feature) const override {
    return Runtime::runtimeFeatureEnabled(feature);
  }
  bool connectionRuntimeFeatureEnabled(absl::string_view feature,
                                       const StreamInfo::StreamInfo&) const override {
    return Runtime::runtimeFeatureEnabled(feature);
  }
  bool requestRuntimeFeatureEnabled(absl::string_view feature,
                                    const StreamInfo::StreamInfo& stream_info) const override {
    if (feature != "envoy.reloadable_features.test_disabled_breaking_change") {
      return Runtime::runtimeFeatureEnabled(feature);
    }
    const Http::RequestHeaderMap* headers = stream_info.getRequestHeaders();
    return headers != nullptr &&
           !headers->get(Http::LowerCaseString("enable-breaking-change")).empty();
  }
};

class PerRequestTestProviderFactory : public ExtensibleRuntime::ProviderFactory {
public:
  ExtensibleRuntime::ProviderPtr createProvider(const Protobuf::Message&) override {
    return std::make_unique<PerRequestTestProvider>();
  }
  ProtobufTypes::MessagePtr createEmptyConfigProto() override {
    return std::make_unique<Protobuf::Struct>();
  }
  std::string name() const override { return "envoy.extensible_runtime.per_request_test"; }
};

// With an extensible runtime provider configured, a request-level breaking change is evaluated for
// each request: the provider enables it for one request and leaves it disabled for the next.
TEST_P(Http1BreakingChangesTest, RequestBreakingChangeEvaluatedByExtensibleRuntimeProvider) {
  PerRequestTestProviderFactory factory;
  Registry::InjectFactory<ExtensibleRuntime::ProviderFactory> registered_factory(factory);

  config_helper_.addConfigModifier([](envoy::config::bootstrap::v3::Bootstrap& bootstrap) {
    auto* extensible_runtime = bootstrap.mutable_layered_runtime()->mutable_extensible_runtime();
    extensible_runtime->set_name("envoy.extensible_runtime.per_request_test");
    ASSERT_TRUE(extensible_runtime->mutable_typed_config()->PackFrom(Protobuf::Struct()));
  });
  config_helper_.prependFilter(R"EOF(
name: breaking-change-filter
typed_config:
  "@type": type.googleapis.com/test.integration.filters.BreakingChangeFilterConfig
)EOF");
  initialize();

  const Http::LowerCaseString breaking_change_header("test_disabled_breaking_change");
  codec_client_ = makeHttpConnection(lookupPort("http"));

  // The provider enables the breaking change for this request, so the filter removes the header.
  Http::TestRequestHeaderMapImpl enabled_request_headers(default_request_headers_);
  enabled_request_headers.addCopy("test_disabled_breaking_change", "true");
  enabled_request_headers.addCopy("enable-breaking-change", "true");
  auto response =
      sendRequestAndWaitForResponse(enabled_request_headers, 0, default_response_headers_, 0);
  EXPECT_TRUE(response->complete());
  EXPECT_EQ("200", response->headers().getStatusValue());
  ASSERT_NE(upstream_request_, nullptr);
  EXPECT_TRUE(upstream_request_->headers().get(breaking_change_header).empty());

  // The next request on the same connection does not ask for the breaking change, so the filter
  // keeps the header.
  Http::TestRequestHeaderMapImpl disabled_request_headers(default_request_headers_);
  disabled_request_headers.addCopy("test_disabled_breaking_change", "true");
  response =
      sendRequestAndWaitForResponse(disabled_request_headers, 0, default_response_headers_, 0);
  EXPECT_TRUE(response->complete());
  EXPECT_EQ("200", response->headers().getStatusValue());
  ASSERT_NE(upstream_request_, nullptr);
  EXPECT_FALSE(upstream_request_->headers().get(breaking_change_header).empty());
}

} // namespace Envoy
