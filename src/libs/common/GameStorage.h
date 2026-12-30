#pragma once

#include <filesystem>
#include <optional>
#include <string>

#include "absl/status/status.h"
#include "absl/status/statusor.h"

namespace hm::game_storage {

// A game always means the recording/publication root, never its private state
// directory. These path helpers do no I/O and never read the former flat layout.
std::filesystem::path StateDirectory(const std::filesystem::path& game);
std::filesystem::path StatePath(const std::filesystem::path& game, const std::filesystem::path& relative);
// Rejects a game that is itself a private state directory, so a caller that
// resolved one and then passed it on cannot create a nested, unread copy. The
// inventory calls below reach this check too, and fail the same way.
absl::Status EnsureStateDirectory(const std::filesystem::path& game);

// Explicit work-root settings may resolve inside a game (including through a
// directory alias). Keep that work private too; external work remains external.
// Rejects a state-directory game for the same reason EnsureStateDirectory does.
absl::StatusOr<std::filesystem::path> ConfineWorkDirectory(
    const std::filesystem::path& game,
    const std::filesystem::path& requested);

// The role a refresh gives a game-relative path of private state that nobody
// registered, such as `_hockeymon/shifts/imported-a.json`: what the names along
// the path say and nothing of what is on disk. For a caller that is about to
// make a name there and has to know what the inventory will take it for.
std::string InventoryRole(const std::filesystem::path& relative);

// Inventory is descriptive, not deletion authority. Existing transaction
// journals and publication receipts remain authoritative. Refresh at operation
// boundaries, never on the playback/frame path. Symlink targets are not visited.
absl::Status RefreshManifest(const std::filesystem::path& game, const std::string& producer);
// Whether RefreshManifest would accept the game as it is on disk now: the same
// scan and the same limits, with nothing published. For a caller that changes
// private state provisionally and must be able to put it back without the
// inventory ever having described the provisional layout.
//
// With renamed_from and renamed_to, the entry of the first name directly under
// private state is inventoried under the second, with everything below it and
// with whatever the inventory already records for those paths: exactly what a
// refresh will find once the caller has made that rename. Both names existing
// is an error, and so is the first not existing.
absl::Status CheckManifest(
    const std::filesystem::path& game,
    const std::string& producer,
    const std::string& renamed_from = {},
    const std::string& renamed_to = {});
absl::Status RegisterPublished(
    const std::filesystem::path& game,
    const std::filesystem::path& path,
    const std::string& producer,
    const std::string& run_id = {});

// Explicitly record imported recordings/aliases without claiming ownership of
// their content or following linked targets. Ordinary preexisting recordings
// are not automatically adopted into this list.
absl::Status RegisterInput(
    const std::filesystem::path& game,
    const std::filesystem::path& path,
    const std::string& producer);

// The producer that registered the game-relative path as an input reference,
// when the inventory lists the path as one and it was a symbolic link then:
// what RegisterInput leaves for an imported alias. This reads the published
// inventory and nothing else; a game without one lists nothing. The answer is
// a record of who made the name, not a statement about where it leads now: a
// caller that is about to follow the link still inspects it.
absl::StatusOr<std::optional<std::string>> RegisteredInputLinkProducer(
    const std::filesystem::path& game,
    const std::filesystem::path& path);

} // namespace hm::game_storage
