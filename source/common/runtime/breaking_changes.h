#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "envoy/runtime/extensible_runtime.h"
#include "envoy/stream_info/filter_state.h"

#include "source/common/runtime/breaking_changes_flags.h"
#include "source/common/runtime/extensible_runtime.h"

#include "absl/flags/declare.h"
#include "absl/flags/flag.h"
#include "absl/strings/string_view.h"

ABSL_DECLARE_FLAG(bool, breaking_change_observability_enabled);

#define OBSERVED_REQUEST_BREAKING_CHANGE(name, filter_state)                                       \
  do {                                                                                             \
    if (::Envoy::Runtime::BreakingChangesTracker::IsEnabled()) {                                   \
      ::Envoy::Runtime::BreakingChangesTracker::fromFilterState(                                   \
          filter_state, StreamInfo::FilterState::LifeSpan::Request)                                \
          .name = 1;                                                                               \
    }                                                                                              \
  } while (false)

#define FEATURE_TRACKER(name) uint64_t name : 1 {0};

#define DECLARE_BREAKING_CHANGE(name) ABSL_DECLARE_FLAG(bool, envoy_reloadable_features_##name);

// Declare all breaking changes flags, so they can be accessed directly for efficiency.
ALL_BREAKING_CHANGES(DECLARE_BREAKING_CHANGE, DECLARE_BREAKING_CHANGE)

// Evaluate whether a breaking change is enabled, without connection or request context.
#define BREAKING_CHANGE_ENABLED(name)                                                              \
  ::Envoy::Runtime::breakingChangeEnabled("envoy.reloadable_features." #name,                      \
                                          FLAGS_envoy_reloadable_features_##name)

// Evaluate whether a request-level breaking change is enabled for the request that stream_info
// belongs to.
#define REQUEST_BREAKING_CHANGE_ENABLED(name, stream_info)                                         \
  ::Envoy::Runtime::requestBreakingChangeEnabled(                                                  \
      "envoy.reloadable_features." #name, FLAGS_envoy_reloadable_features_##name, stream_info)

namespace Envoy {
namespace Runtime {

// The functions below back the BREAKING_CHANGE_ENABLED macros. When an ExtensibleRuntime::Provider
// is configured, the breaking change is evaluated through it, like any other runtime feature.
// Otherwise the flag is read directly, without a lookup by name.

inline bool breakingChangeEnabled(absl::string_view feature, const absl::Flag<bool>& flag) {
  const ExtensibleRuntime::Provider* provider = ExtensibleRuntime::ProviderSingleton::getExisting();
  if (provider != nullptr) {
    return provider->runtimeFeatureEnabled(feature);
  }
  return absl::GetFlag(flag);
}

inline bool requestBreakingChangeEnabled(absl::string_view feature, const absl::Flag<bool>& flag,
                                         const StreamInfo::StreamInfo& stream_info) {
  const ExtensibleRuntime::Provider* provider = ExtensibleRuntime::ProviderSingleton::getExisting();
  if (provider != nullptr) {
    return provider->requestRuntimeFeatureEnabled(feature, stream_info);
  }
  return absl::GetFlag(flag);
}

constexpr absl::string_view BreakingChangesTrackerDataName = "envoy.breaking_changes_tracker";

/**
 * Filter state object that tracks occurrences of breaking changes encountered during request or
 * stream processing.
 *
 * Each breaking change defined in ALL_BREAKING_CHANGES is tracked as a single-bit flag. When
 * breaking change observability is enabled, occurrences are recorded via the
 * OBSERVED_REQUEST_BREAKING_CHANGE macro and can be serialized into access logs via
 * %FILTER_STATE(envoy.breaking_changes_tracker:PLAIN)%.
 */
class BreakingChangesTracker : public StreamInfo::FilterState::Object {
public:
  BreakingChangesTracker() = default;

  static bool IsEnabled() { return absl::GetFlag(FLAGS_breaking_change_observability_enabled); }

  static BreakingChangesTracker&
  fromFilterState(const StreamInfo::FilterStateSharedPtr& filter_state,
                  StreamInfo::FilterState::LifeSpan life_span);

  std::optional<std::string> serializeAsString() const override;

  // Flags tracking breaking changes.
  ALL_BREAKING_CHANGES(FEATURE_TRACKER, FEATURE_TRACKER)
};

} // namespace Runtime
} // namespace Envoy
