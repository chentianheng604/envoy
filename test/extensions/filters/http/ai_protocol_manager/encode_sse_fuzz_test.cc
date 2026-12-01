#include <memory>
#include <utility>

#include "envoy/extensions/http/ai_filters/transcoder/v3/transcoder.pb.h"

#include "source/extensions/filters/http/ai_protocol_manager/transcoding_engine.h"
#include "source/extensions/http/ai_filters/transcoder/filter.h"

#include "test/extensions/filters/http/ai_protocol_manager/fuzz.pb.h"
#include "test/extensions/filters/http/ai_protocol_manager/fuzz_lib.h"
#include "test/fuzz/fuzz_runner.h"

#include "absl/strings/string_view.h"

namespace Envoy {
namespace Extensions {
namespace HttpFilters {
namespace AiProtocolManager {
namespace {

using AiFilters::Transcoder::TranscoderFilter;
using AiFilters::Transcoder::TranscoderFilterConfig;
using EncodeSseFuzzInput =
    envoy::extensions::filters::http::ai_protocol_manager::EncodeSseFuzzInput;
using LifecycleEvent = envoy::extensions::filters::http::ai_protocol_manager::LifecycleEvent;
using TranscoderProto = envoy::extensions::http::ai_filters::transcoder::v3::Transcoder;

AiFilterFactories createAiFilterFactories(Stats::Scope& scope) {
  TranscoderProto from_ir_proto;
  from_ir_proto.set_response_handling(TranscoderProto::FROM_IR);
  auto from_ir_config = std::make_shared<TranscoderFilterConfig>(
      from_ir_proto, std::move(*TranscodingEngine::createDefault()), scope);

  TranscoderProto to_ir_proto;
  to_ir_proto.set_response_handling(TranscoderProto::TO_IR);
  auto to_ir_config = std::make_shared<TranscoderFilterConfig>(
      to_ir_proto, std::move(*TranscodingEngine::createDefault()), scope);

  return AiFilterFactories{
      [from_ir_config](const AiFilterContext& ctx) {
        return std::make_shared<TranscoderFilter>(from_ir_config, ctx);
      },
      [to_ir_config](const AiFilterContext& ctx) {
        return std::make_shared<TranscoderFilter>(to_ir_config, ctx);
      },
  };
}

// Creates the filter and delivers a fixed request and the response headers. Every run of an input
// starts here.
FuzzRunner& setUp(const RouteConfig& route_config, const EncodeSseFuzzInput& input) {
  static FuzzRunner runner;
  static const AiFilterFactories ai_filter_factories = createAiFilterFactories(runner.scope());

  AiProtocolManagerProto filter_proto;
  filter_proto.mutable_request_handling();
  auto* limits = filter_proto.mutable_response_handling()->mutable_token_usage()->mutable_limits();
  limits->mutable_max_sse_event_size()->set_value(1 + (input.max_sse_event_size() % 4096));
  limits->mutable_max_parsed_sse_events()->set_value(1 + (input.max_parsed_sse_events() % 16));

  runner.createFilter(route_config, filter_proto, ai_filter_factories);
  runner.decodeHeaders({{":method", "POST"},
                        {":path", "/v1/chat/completions"},
                        {"content-type", "application/json"}});
  runner.decodeBody(R"({"model":"gpt-4"})");
  runner.encodeHeaders({{":status", "200"}, {"content-type", "text/event-stream"}});
  return runner;
}

FuzzRunner::Result run(const RouteConfig& route_config, const EncodeSseFuzzInput& input,
                       bool fragmented) {
  FuzzRunner& runner = setUp(route_config, input);
  runner.encodeBody(input.body(), input.fragmentation_seed(), fragmented);
  return runner.finish();
}

// Plays the fuzzed lifecycle events over the response body, then resets the stream.
void runLifecycle(const RouteConfig& route_config, const EncodeSseFuzzInput& input) {
  FuzzRunner& runner = setUp(route_config, input);
  absl::string_view body = input.body();
  bool end_stream = false;
  for (const LifecycleEvent& event : input.lifecycle_events()) {
    switch (event.event_case()) {
    case LifecycleEvent::kDataSize: {
      if (end_stream) {
        break;
      }
      const absl::string_view data = body.substr(0, event.data_size());
      body.remove_prefix(data.size());
      end_stream = body.empty();
      runner.encodeData(data, end_stream);
      break;
    }
    case LifecycleEvent::kWriteBufferFull:
      runner.setDownstreamWriteBufferFull(event.write_buffer_full());
      break;
    case LifecycleEvent::kRunEventLoop:
      runner.runEventLoopOnce();
      break;
    case LifecycleEvent::EVENT_NOT_SET:
      break;
    }
  }
  runner.finish();
}

DEFINE_PROTO_FUZZER(const EncodeSseFuzzInput& input) {
  if (input.body().size() > kMaxInputSize) {
    return;
  }

  PerRouteProto route_proto;
  route_proto.mutable_request()->set_llm_protocol(input.request_protocol());
  route_proto.mutable_response()->set_llm_protocol(input.response_protocol());
  auto route_config = std::move(*RouteConfig::create(route_proto));

  FuzzRunner::Result fragmented = run(*route_config, input, /*fragmented=*/true);
  FuzzRunner::Result whole = run(*route_config, input, /*fragmented=*/false);
  FuzzRunner::verifyEquivalent(fragmented, whole);

  runLifecycle(*route_config, input);
}

} // namespace
} // namespace AiProtocolManager
} // namespace HttpFilters
} // namespace Extensions
} // namespace Envoy
