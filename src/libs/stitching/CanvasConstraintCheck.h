#pragma once

#include <sys/stat.h>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <istream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"

namespace hm::game_operation {
struct Asking;
}

namespace hm::stitching {

inline constexpr char kPanoramaCropMaskArtifact[] = "panorama_crop_mask.png";
inline constexpr char kEmptyCropRemap[] = "hstream-panorama-empty-remap-v1";

class GameConfigTransactionLock;

class CanvasConstraintArtifactLock {
 public:
  ~CanvasConstraintArtifactLock();
  CanvasConstraintArtifactLock(const CanvasConstraintArtifactLock&) = delete;
  CanvasConstraintArtifactLock& operator=(const CanvasConstraintArtifactLock&) = delete;

 private:
  friend absl::StatusOr<struct LightweightCanvasConstraintCheck> try_lock_canvas_constraint_check(
      const std::filesystem::path& game_dir,
      size_t max_output_width);
  friend absl::StatusOr<std::unique_ptr<CanvasConstraintArtifactLock>> try_lock_canvas_constraint_artifacts(
      const std::filesystem::path& game_dir,
      hm::game_operation::Asking* asking);
  friend absl::StatusOr<std::unique_ptr<CanvasConstraintArtifactLock>> lock_canvas_constraint_artifacts(
      const std::filesystem::path& game_dir);
  friend absl::StatusOr<std::unique_ptr<CanvasConstraintArtifactLock>> try_lock_canvas_constraint_snapshot(
      const std::filesystem::path& game_dir,
      bool* recovery_required);
  explicit CanvasConstraintArtifactLock(int descriptor);
  int descriptor_{-1};
  std::unique_ptr<GameConfigTransactionLock> snapshot_config_;
};

struct LightweightCanvasConstraintCheck {
  std::unique_ptr<CanvasConstraintArtifactLock> artifact_lock;
  bool artifacts_compatible{false};
  bool requires_regeneration{false};
};

struct CanvasConstraintCompatibility {
  bool artifacts_compatible{false};
  bool requires_regeneration{false};
};

inline constexpr char kStitchCanvasProvenanceArtifact[] = "stitching_canvas_provenance";
inline constexpr char kStitchGenerationArtifact[] = "stitching_generation_id";

// Camera PNGs can occupy any representable file size. Other artifacts have format-specific bounds.
uint64_t maximum_stitch_artifact_bytes(std::string_view name);

// Read or seek within one pinned regular file and verify its identity after the callback.
absl::Status with_regular_file_stream(
    const std::filesystem::path& path,
    const std::function<absl::Status(std::istream&, uint64_t)>& read);

// Identity checks must fetch current NFS attributes, including after fsync.
// These preserve stat/fstat/lstat follow semantics and errno on failure.
int fresh_stitch_fstat(int descriptor, struct stat* metadata);
int fresh_stitch_stat(const char* path, struct stat* metadata);
int fresh_stitch_lstat(const char* path, struct stat* metadata);

// Returns the effective runtime canvas limit. The legacy Jetson default is
// opt-in via HSTREAM_ENABLE_JETSON_CANVAS_LIMIT. Malformed environment overrides
// are ignored consistently by generation and validation paths.
std::optional<size_t> live_stitch_max_canvas_dimension();

// Compares the published canvas provenance with the requested width and live dimension limit.
// Playback still verifies the dimensions and contents of the mapping artifacts under its lock.
absl::StatusOr<bool> saved_canvas_matches_limits(const std::filesystem::path& game, size_t max_output_width);

// Shared by the lightweight checker and Hugin publication so crash recovery
// and the accepted transaction manifests cannot diverge.
const std::vector<std::string>& required_stitch_artifact_names();
const std::vector<std::string>& stitch_artifact_names();
// Verifies the parser-facing generation artifacts through bounded, no-follow,
// nonblocking descriptors. The caller must hold the artifact lock.
// Flat private snapshots use their explicit artifact directory.
absl::Status validate_stitch_generation_artifact_bounds_at_directory(const std::filesystem::path& directory);
absl::Status validate_stitch_generation_artifact_bounds_locked(const std::filesystem::path& game_dir);
// Bounds the parser-facing placement TIFFs and an optional seam before legacy
// seam repair. The caller must hold the artifact lock.
absl::Status validate_stitch_seam_repair_artifact_bounds_locked(const std::filesystem::path& game_dir);
absl::Status recover_stitch_transactions_locked(const std::filesystem::path& game_dir);
absl::Status fsync_stitch_path(const std::filesystem::path& path, bool directory = false);
absl::Status clone_or_copy_stitch_rollback_file(
    const std::filesystem::path& source,
    const std::filesystem::path& destination);
absl::Status write_stitch_transaction_file(const std::filesystem::path& path, const std::string& contents);
absl::Status publish_stitch_file_atomically(const std::filesystem::path& path, const std::string& contents);

class PreparedStitchGenerationPublication {
 public:
  ~PreparedStitchGenerationPublication();
  // Abandon publication and release every file pin before rollback removes staged artifacts.
  void Reset();
  PreparedStitchGenerationPublication(PreparedStitchGenerationPublication&& other) noexcept;
  PreparedStitchGenerationPublication& operator=(PreparedStitchGenerationPublication&& other) noexcept;
  PreparedStitchGenerationPublication(const PreparedStitchGenerationPublication&) = delete;
  PreparedStitchGenerationPublication& operator=(const PreparedStitchGenerationPublication&) = delete;

  // The logical id and content fingerprint the published sidecar will carry. Empty after Reset().
  std::string generation_id() const;
  std::string fingerprint() const;

 private:
  struct Impl;
  explicit PreparedStitchGenerationPublication(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;

  friend absl::StatusOr<PreparedStitchGenerationPublication> prepare_stitch_generation_publication(
      const std::filesystem::path& staging,
      const std::filesystem::path& game_dir);
  friend absl::Status rebind_published_stitch_generation_artifact(
      const PreparedStitchGenerationPublication& prepared,
      const std::filesystem::path& game_dir);
  friend absl::Status validate_prepared_stitch_generation_artifact(
      const PreparedStitchGenerationPublication& prepared,
      const std::filesystem::path& staging,
      const std::string& name);
  friend absl::Status record_published_stitch_generation_artifact(
      PreparedStitchGenerationPublication& prepared,
      const std::filesystem::path& game_dir,
      const std::string& name);
};

absl::StatusOr<PreparedStitchGenerationPublication> prepare_stitch_generation_publication(
    const std::filesystem::path& staging,
    const std::filesystem::path& game_dir);
absl::Status rebind_published_stitch_generation_artifact(
    const PreparedStitchGenerationPublication& prepared,
    const std::filesystem::path& game_dir);
absl::Status validate_prepared_stitch_generation_artifact(
    const PreparedStitchGenerationPublication& prepared,
    const std::filesystem::path& staging,
    const std::string& name);
absl::Status record_published_stitch_generation_artifact(
    PreparedStitchGenerationPublication& prepared,
    const std::filesystem::path& game_dir,
    const std::string& name);
absl::Status rebind_stitch_generation_artifact(
    const std::filesystem::path& transaction,
    const std::filesystem::path& game_dir);

// Reviews one stable artifact generation. The caller must hold the Hugin
// artifact lock for the complete call.
absl::StatusOr<CanvasConstraintCompatibility> check_canvas_constraint_locked(
    const std::filesystem::path& game_dir,
    size_t max_output_width);

// Performs the same provenance and artifact-layout checks without decoding
// the seam payload. Intended for interactive preflight only; pipeline startup
// must use check_canvas_constraint_locked for authoritative validation.
absl::StatusOr<CanvasConstraintCompatibility> check_canvas_constraint_metadata_locked(
    const std::filesystem::path& game_dir,
    size_t max_output_width);

// Attempts the artifact lock and performs transaction recovery without
// inspecting mapping payloads. This lets callers defer TIFF/PNG I/O until they
// have confirmed that the effective width changed. With `asking`, a request
// that is refused because its lock is held, the artifacts' or one of the three
// the recovery takes, is made again as it says; the locks already taken are
// kept meanwhile.
absl::StatusOr<std::unique_ptr<CanvasConstraintArtifactLock>> try_lock_canvas_constraint_artifacts(
    const std::filesystem::path& game_dir,
    hm::game_operation::Asking* asking = nullptr);

// Optional preview readers hold artifact/config/rink locks without recovery.
// Returns no lock when a writer or possible journal prevents an advisory read;
// never decodes images or reads rollback payloads. Writers/startup retain the
// recovering APIs above. The returned lock owns all three publication locks.
// recovery_required distinguishes a journal check that needs a recovering reader from contention.
absl::StatusOr<std::unique_ptr<CanvasConstraintArtifactLock>> try_lock_canvas_constraint_snapshot(
    const std::filesystem::path& game_dir,
    bool* recovery_required = nullptr);

// Acquires the same artifact lock while waiting for an active Hugin producer.
// Live config transactions use this before taking GameConfigTransactionLock.
absl::StatusOr<std::unique_ptr<CanvasConstraintArtifactLock>> lock_canvas_constraint_artifacts(
    const std::filesystem::path& game_dir);

// Returns the exact identity embedded in stitched-output generations. The
// caller must hold the stitching artifact lock for the complete call.
absl::StatusOr<std::string> stitch_artifact_generation_id_locked(const std::filesystem::path& game_dir);

// Resolve the same generation under a read-only snapshot lock, including for
// legacy bindings. Never upgrades a sidecar or publishes a new identity.
// Optionally returns the verified fingerprint from that same generation resolution.
absl::StatusOr<std::string> inspect_stitch_artifact_generation_id_locked(
    const std::filesystem::path& game_dir,
    const std::function<bool()>& cancelled = {},
    std::string* content_fingerprint = nullptr);

struct StitchArtifactContentIdentity {
  std::string generation_id;
  std::string fingerprint;
};

// Resolves a stable artifact set by content without updating its generation
// sidecar or syncing files. Returns FailedPrecondition for legacy or
// content-mismatched sidecars. Takes a literal flat artifact directory; for a
// game, pass game_storage::StateDirectory(game).
absl::StatusOr<StitchArtifactContentIdentity> stitch_artifact_content_identity_locked(
    const std::filesystem::path& artifact_directory);

// True when the directory holds a version-3 generation identity, the kind
// that records a fingerprint of the contents. For such a directory a
// FailedPrecondition from the call above means that the contents read are not
// the ones recorded; for any other it means that nothing comparable is
// recorded. Takes a literal flat artifact directory.
bool stitch_generation_identity_records_contents(const std::filesystem::path& artifact_directory);

// The generation's logical id and content fingerprint from one pass over its
// artifacts, for a caller that needs both under the artifact lock. The values
// are those of stitch_artifact_generation_id_locked followed by
// stitch_artifact_content_identity_locked, which read every artifact twice on
// a filesystem with untrusted metadata. A legacy or mismatched sidecar is
// resolved through stitch_artifact_generation_id_locked first, as that pair
// did. Unlike that pair, this call writes no sidecar for a generation that
// has none and does not rebind one whose bindings moved while its contents
// stayed; the next generation query does both. Takes the game root.
absl::StatusOr<StitchArtifactContentIdentity> stitch_artifact_identity_locked(const std::filesystem::path& game_dir);

// The logical id and fingerprint a version-3 sidecar names, when the bindings it
// recorded are the artifacts' bindings now: each artifact still the inode, size
// and timestamps it was published with. No value for a missing or older
// sidecar, and for one whose bindings have moved. Reads no artifact content,
// so it says what was published, not what the files hold now: a caller on a
// filesystem with untrusted metadata still has to hash them. The caller must
// hold the artifact lock. Takes the game root.
absl::StatusOr<std::optional<StitchArtifactContentIdentity>> stitch_artifact_bound_identity_locked(
    const std::filesystem::path& game_dir);

// How many times this process has read a whole generation to fingerprint it.
// Tests only.
uint64_t stitch_artifact_fingerprint_passes_for_testing();

// Resolves a current version-3 identity from its sidecar and bindings, falling
// back to full validation/upgrading for older identities or changed bindings.
// Loaders still call stitch_artifact_generation_id_locked under the artifact lock.
absl::StatusOr<std::string> stitch_artifact_preflight_generation_id_locked(const std::filesystem::path& game_dir);

// Optional readers resolve only metadata-bound identities (or legacy stat IDs
// without a sidecar). Declines upgrades/changed bindings without hashing mapping
// payloads or publishing identity updates. Caller holds the artifact lock.
absl::StatusOr<std::string> stitch_artifact_snapshot_generation_id_locked(const std::filesystem::path& game_dir);

// Returns inode/timestamp bindings for the complete mapping generation. Use
// this around pathname-based validation to detect non-cooperating writers.
absl::StatusOr<std::string> stitch_artifact_binding_revision_locked(const std::filesystem::path& game_dir);

// Returns a cheap revision of the generation sidecar and current artifact
// bindings. This does not replace content validation; it only lets one startup
// reuse a generation that it has already validated under the artifact lock.
absl::StatusOr<std::string> stitch_artifact_revision_locked(const std::filesystem::path& game_dir);

// Reports whether inode/timestamp bindings are reliable enough for advisory
// metadata snapshot reuse. Content validation does not depend on this result.
bool stitch_artifact_metadata_is_reliable(const std::filesystem::path& game_dir);

// True for a directory on a filesystem whose metadata cannot stand in for
// file content: NFS, SMB, FUSE, FAT and exFAT, or one that cannot be asked.
// This is the filesystem half of the answer above, for a literal directory
// and without the test override.
bool stitch_filesystem_class_has_unreliable_metadata(const std::filesystem::path& directory);

// Attempts the artifact lock without waiting. A missing lock means another
// generation owns the artifacts, so callers must fail closed without blocking
// an interactive UI.
absl::StatusOr<LightweightCanvasConstraintCheck> try_lock_canvas_constraint_check(
    const std::filesystem::path& game_dir,
    size_t max_output_width);

} // namespace hm::stitching
