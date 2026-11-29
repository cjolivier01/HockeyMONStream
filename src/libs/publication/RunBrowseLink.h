#pragma once

#include <filesystem>

namespace hm::publication {
// Best-effort maintenance of the human-facing runs/latest shortcut. The caller
// has already created or removed the exact workspace using its run receipt.
void UpdateRunBrowseLink(const std::filesystem::path& work, bool removed);
} // namespace hm::publication
