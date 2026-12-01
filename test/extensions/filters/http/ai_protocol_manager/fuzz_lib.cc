#include "test/extensions/filters/http/ai_protocol_manager/fuzz_lib.h"

#include <algorithm>
#include <chrono>
#include <functional>
#include <utility>
#include <vector>

#include "source/common/buffer/buffer_impl.h"

#include "test/fuzz/utility.h"
#include "test/test_common/utility.h"

namespace Envoy {
namespace Extensions {
namespace HttpFilters {
namespace AiProtocolManager {
namespace {

using ::testing::_;
using ::testing::ReturnRef;

std::vector<absl::string_view> splitChunks(absl::string_view body, uint64_t seed, bool fragmented) {
  if (!fragmented) {
    return {};
  }
  std::vector<absl::string_view> chunks;
  size_t max_chunk_size = (seed & 1ULL) != 0 ? 7 : 97;
  uint64_t state = seed | 1;
  size_t offset = 0;
  while (offset < body.size()) {
    state = state * 6364136223846793005ULL + 1442695040888963407ULL;
    size_t chunk_size = std::min<size_t>(1 + (state >> 33) % max_chunk_size, body.size() - offset);
    chunks.push_back(body.substr(offset, chunk_size));
    offset += chunk_size;
  }
  return chunks;
}

} // namespace

FuzzRunner::FuzzRunner()
    : api_(Api::createApiForTest()), dispatcher_(api_->allocateDispatcher("fuzz")) {
  // MockStreamInfo defaults start_time_ to wall-clock now(). TranscoderFilter snapshots
  // decoder_callbacks_.streamInfo().startTime() at construction (during finalizeDecode()) and
  // emits it as OpenAI's "created" field, so pin it across runs.
  decoder_callbacks_.stream_info_.start_time_ = SystemTime(std::chrono::seconds(1700000000));
  ON_CALL(decoder_callbacks_, mostSpecificPerFilterConfig()).WillByDefault([this]() {
    return route_config_;
  });
  ON_CALL(decoder_callbacks_, bufferLimit()).WillByDefault([this]() {
    return decoder_buffer_limit_;
  });
  ON_CALL(decoder_callbacks_, dispatcher()).WillByDefault(ReturnRef(*dispatcher_));
  ON_CALL(decoder_callbacks_, addUpstreamWatermarkCallbacks(_))
      .WillByDefault([this](Http::UpstreamWatermarkCallbacks& callbacks) {
        upstream_watermark_callbacks_ = &callbacks;
      });
  ON_CALL(decoder_callbacks_, removeUpstreamWatermarkCallbacks(_))
      .WillByDefault(
          [this](Http::UpstreamWatermarkCallbacks&) { upstream_watermark_callbacks_ = nullptr; });
  // The filter chain is gone once the filter has been destroyed, so the hooks below check that the
  // filter no longer calls into it.
  ON_CALL(decoder_callbacks_, injectDecodedDataToFilterChain(_, _))
      .WillByDefault([this](Buffer::Instance& data, bool end_stream) {
        FUZZ_ASSERT(filter_ != nullptr);
        result_.body.append(data.toString());
        result_.end_stream = result_.end_stream || end_stream;
      });
  ON_CALL(decoder_callbacks_, sendLocalReply(_, _, _, _, _))
      .WillByDefault([this](Http::Code code, absl::string_view,
                            std::function<void(Http::ResponseHeaderMap&)>,
                            std::optional<Grpc::Status::GrpcStatus>, absl::string_view) {
        FUZZ_ASSERT(filter_ != nullptr);
        result_.local_reply_code = code;
        ++result_.local_reply_calls;
      });
  ON_CALL(decoder_callbacks_.stream_info_, setDynamicTypedMetadata(_, _))
      .WillByDefault([this](const std::string&, const Protobuf::Any& value) {
        FUZZ_ASSERT(value.UnpackTo(&result_.published_request_info.emplace()));
      });

  ON_CALL(encoder_callbacks_, mostSpecificPerFilterConfig()).WillByDefault([this]() {
    return route_config_;
  });
  ON_CALL(encoder_callbacks_, dispatcher()).WillByDefault(ReturnRef(*dispatcher_));
  ON_CALL(encoder_callbacks_, injectEncodedDataToFilterChain(_, _))
      .WillByDefault([this](Buffer::Instance& data, bool end_stream) {
        FUZZ_ASSERT(filter_ != nullptr);
        result_.body.append(data.toString());
        result_.end_stream = result_.end_stream || end_stream;
      });
  ON_CALL(encoder_callbacks_, sendLocalReply(_, _, _, _, _))
      .WillByDefault([this](Http::Code code, absl::string_view,
                            std::function<void(Http::ResponseHeaderMap&)>,
                            std::optional<Grpc::Status::GrpcStatus>, absl::string_view) {
        FUZZ_ASSERT(filter_ != nullptr);
        result_.local_reply_code = code;
        ++result_.local_reply_calls;
      });
  ON_CALL(encoder_callbacks_.stream_info_, setDynamicTypedMetadata(_, _))
      .WillByDefault([this](const std::string&, const Protobuf::Any& value) {
        FUZZ_ASSERT(value.UnpackTo(&result_.published_usage.emplace()));
      });
}

void FuzzRunner::createFilter(const RouteConfig& route_config,
                              const AiProtocolManagerProto& filter_proto,
                              const AiFilterFactories& ai_filter_factories,
                              uint32_t decoder_buffer_limit) {
  result_ = {};
  route_config_ = &route_config;
  decoder_buffer_limit_ = decoder_buffer_limit;
  upstream_write_buffer_full_ = false;
  downstream_write_buffer_full_ = false;
  decoder_callbacks_.stream_info_.filter_state_ =
      std::make_shared<StreamInfo::FilterStateImpl>(StreamInfo::FilterState::LifeSpan::FilterChain);

  filter_ = std::make_unique<AiProtocolManagerFilter>(std::make_shared<FilterConfig>(
      filter_proto, *stats_store_.rootScope(), ai_filter_factories, buffer_factory_));
  filter_->setDecoderFilterCallbacks(decoder_callbacks_);
  filter_->setEncoderFilterCallbacks(encoder_callbacks_);
}

void FuzzRunner::decodeHeaders(Http::TestRequestHeaderMapImpl headers) {
  result_.headers = std::move(headers);
  filter_->decodeHeaders(result_.headers, /*end_stream=*/false);
}

void FuzzRunner::decodeData(absl::string_view data, bool end_stream) {
  Buffer::OwnedImpl buffer(data);
  // A frame the filter does not hold goes on down the filter chain as it is.
  if (filter_->decodeData(buffer, end_stream) == Http::FilterDataStatus::Continue) {
    result_.body.append(buffer.toString());
    result_.end_stream = result_.end_stream || end_stream;
  }
}

void FuzzRunner::decodeBody(absl::string_view body, uint64_t seed, bool fragmented) {
  for (absl::string_view slice : splitChunks(body, seed, fragmented)) {
    decodeData(slice, /*end_stream=*/false);
    dispatcher_->run(Event::Dispatcher::RunType::Block);
  }
  decodeData(fragmented ? absl::string_view{} : body, /*end_stream=*/true);
  dispatcher_->run(Event::Dispatcher::RunType::Block);
}

void FuzzRunner::encodeHeaders(Http::TestResponseHeaderMapImpl headers) {
  result_ = {};
  filter_->encodeHeaders(headers, /*end_stream=*/false);
}

void FuzzRunner::encodeData(absl::string_view data, bool end_stream) {
  Buffer::OwnedImpl buffer(data);
  // A frame the filter does not hold goes on down the filter chain as it is.
  if (filter_->encodeData(buffer, end_stream) == Http::FilterDataStatus::Continue) {
    result_.body.append(buffer.toString());
    result_.end_stream = result_.end_stream || end_stream;
  }
}

void FuzzRunner::encodeBody(absl::string_view body, uint64_t seed, bool fragmented) {
  for (absl::string_view slice : splitChunks(body, seed, fragmented)) {
    encodeData(slice, /*end_stream=*/false);
    dispatcher_->run(Event::Dispatcher::RunType::Block);
  }
  encodeData(fragmented ? absl::string_view{} : body, /*end_stream=*/true);
  dispatcher_->run(Event::Dispatcher::RunType::Block);
}

void FuzzRunner::setUpstreamWriteBufferFull(bool full) {
  if (full == upstream_write_buffer_full_) {
    return;
  }
  upstream_write_buffer_full_ = full;
  if (upstream_watermark_callbacks_ == nullptr) {
    return;
  }
  if (full) {
    upstream_watermark_callbacks_->onAboveWriteBufferHighWatermark();
  } else {
    upstream_watermark_callbacks_->onBelowWriteBufferLowWatermark();
  }
}

void FuzzRunner::setDownstreamWriteBufferFull(bool full) {
  if (full == downstream_write_buffer_full_) {
    return;
  }
  downstream_write_buffer_full_ = full;
  for (Http::DownstreamWatermarkCallbacks* callbacks : decoder_callbacks_.callbacks_) {
    if (full) {
      callbacks->onAboveWriteBufferHighWatermark();
    } else {
      callbacks->onBelowWriteBufferLowWatermark();
    }
  }
}

void FuzzRunner::runEventLoopOnce() {
  // run(NonBlock) keeps iterating for as long as it finds work, so ask for the exit from inside
  // the iteration instead.
  dispatcher_->post([this]() { dispatcher_->exit(); });
  dispatcher_->run(Event::Dispatcher::RunType::RunUntilExit);
}

FuzzRunner::Result FuzzRunner::finish() {
  filter_->onDestroy();
  filter_.reset();
  // Whatever the stream left scheduled must be inert by now; run it here rather than during the
  // next stream.
  dispatcher_->run(Event::Dispatcher::RunType::Block);
  return std::move(result_);
}

void FuzzRunner::verifyEquivalent(const Result& fragmented, const Result& whole) {
  FUZZ_ASSERT(fragmented.local_reply_calls == whole.local_reply_calls);
  FUZZ_ASSERT(fragmented.local_reply_code == whole.local_reply_code);
  if (fragmented.local_reply_calls == 0) {
    FUZZ_ASSERT(fragmented.end_stream && whole.end_stream);
    FUZZ_ASSERT(fragmented.body == whole.body);
    FUZZ_ASSERT(fragmented.headers == whole.headers);
  }
  FUZZ_ASSERT(fragmented.published_request_info.has_value() ==
              whole.published_request_info.has_value());
  if (fragmented.published_request_info.has_value()) {
    FUZZ_ASSERT(
        TestUtility::protoEqual(*fragmented.published_request_info, *whole.published_request_info));
  }
  FUZZ_ASSERT(fragmented.published_usage.has_value() == whole.published_usage.has_value());
  if (fragmented.published_usage.has_value()) {
    FUZZ_ASSERT(TestUtility::protoEqual(*fragmented.published_usage, *whole.published_usage));
  }
}

} // namespace AiProtocolManager
} // namespace HttpFilters
} // namespace Extensions
} // namespace Envoy
