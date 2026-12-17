#pragma once

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "yaml-cpp/node/node.h"

namespace hm::assets {

namespace internal {
absl::Status fsync_asset_parent_directory(const std::filesystem::path& target);
std::string github_token(std::chrono::milliseconds cli_timeout = std::chrono::seconds(5));
} // namespace internal

struct AssetSpec {
  std::string name;
  std::string url;
  std::string sha256;
  std::filesystem::path target;
  std::filesystem::path declaring_config;
  bool on_demand{false};
  // Binary-package inclusion is fail-closed and requires an explicit true in
  // the asset declaration.
  bool redistributable{false};
};

struct Limits {
  size_t maximum_configs{128};
  size_t maximum_assets{128};
  size_t maximum_recursion_depth{16};
  size_t maximum_asset_bytes{1024ULL * 1024 * 1024};
  size_t maximum_total_bytes{4ULL * 1024 * 1024 * 1024};
};

class AssetManager {
 public:
  using ConfigTransform = std::function<void(YAML::Node)>;

  static absl::StatusOr<std::vector<AssetSpec>> Discover(
      const std::vector<std::filesystem::path>& configs,
      const Limits& limits = {});
  // Applies a runtime-mode transform before collecting enabled child configs.
  // Direct assets in each visited config remain available to the transformed
  // graph, while assets reachable only through disabled sections are omitted.
  static absl::StatusOr<std::vector<AssetSpec>> Discover(
      const std::vector<std::filesystem::path>& configs,
      const ConfigTransform& transform,
      const Limits& limits = {});
  // Discover direct declarations in an immutable document snapshot. The
  // caller supplies its captured absolute origin; this never reopens that
  // YAML or follows child config files. Relative asset paths use its directory.
  static absl::StatusOr<std::vector<AssetSpec>> DeclaredAssets(
      const YAML::Node& document,
      const std::filesystem::path& origin,
      const Limits& limits = {});
  // Returns only assets whose declarations permit redistribution in a binary
  // package. Runtime discovery still retains non-redistributable assets so
  // they can be downloaded into the user's cache on demand.
  static absl::StatusOr<std::vector<AssetSpec>> DiscoverPackageAssets(
      const std::vector<std::filesystem::path>& configs,
      const Limits& limits = {});
  static absl::Status Ensure(const std::vector<std::filesystem::path>& configs, const Limits& limits = {});
  static absl::Status Ensure(
      const std::vector<std::filesystem::path>& configs,
      const ConfigTransform& transform,
      const Limits& limits = {});
  // Ensures startup-required assets while leaving on-demand assets deferred.
  static absl::Status EnsureRequired(const std::vector<std::filesystem::path>& configs, const Limits& limits = {});
  static absl::Status EnsureRequired(
      const std::vector<std::filesystem::path>& configs,
      const ConfigTransform& transform,
      const Limits& limits = {},
      const std::function<bool()>& cancelled = {});
  // Ensures explicitly selected assets, including assets marked on-demand,
  // and returns the exact declarations whose targets were verified. Conflicting
  // declarations with the same requested name are rejected.
  static absl::StatusOr<std::vector<AssetSpec>> EnsureNamed(
      const std::vector<std::filesystem::path>& configs,
      const std::vector<std::string>& names,
      const Limits& limits = {});
  // Ensures or verifies one selected asset at the exact path a caller will
  // consume. A declaration target may be downloaded; an alternate target
  // (such as a packaged model) must already exist and match the declaration's
  // SHA-256. The returned spec contains the exact verified target.
  static absl::StatusOr<AssetSpec> EnsureNamedAtPath(
      const std::vector<std::filesystem::path>& configs,
      const std::string& name,
      const std::filesystem::path& target,
      const Limits& limits = {},
      const std::function<bool()>& cancelled = {});
  static absl::StatusOr<AssetSpec> EnsureNamedAtPath(
      const std::vector<std::filesystem::path>& configs,
      const ConfigTransform& transform,
      const std::string& name,
      const std::filesystem::path& target,
      const Limits& limits = {},
      const std::function<bool()>& cancelled = {});
  // Ensures a trusted, caller-selected absolute cache target. URL and digest
  // remain mandatory; limits, symlink checks and atomic publication still apply.
  // Cancellation also interrupts lock waiting and the HTTPS transfer.
  static absl::Status EnsureAsset(
      const AssetSpec& spec,
      const Limits& limits = {},
      const std::function<bool()>& cancelled = {});
  // Resolves a shared cache directory alias, then ensures its target is inside
  // the approved asset roots. Only the parent is resolved: the asset itself
  // may not be a symlink. Callers must consume the returned verified target,
  // not the original alias. EnsureAsset's digest, limits and cancellation apply.
  static absl::StatusOr<AssetSpec> EnsureCacheAsset(
      const AssetSpec& spec,
      const Limits& limits = {},
      const std::function<bool()>& cancelled = {});
  // Verifies a cached file with the same canonical target rules, without fetching it.
  static absl::StatusOr<AssetSpec> VerifyCacheAsset(const AssetSpec& spec, const std::function<bool()>& cancelled = {});
  static absl::Status Verify(const std::vector<std::filesystem::path>& configs, const Limits& limits = {});
  static absl::Status VerifyPackageAssets(const std::vector<std::filesystem::path>& configs, const Limits& limits = {});
  static absl::StatusOr<std::string> Sha256(
      const std::filesystem::path& path,
      const std::function<bool()>& cancelled = {});
  static absl::StatusOr<std::string> Sha256Bytes(std::string_view contents);
};

} // namespace hm::assets
