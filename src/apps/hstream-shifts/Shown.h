#pragma once

#include <optional>
#include <string>

#include "hstream/src/libs/shifts/ShiftShown.h"

// What `list` and `correct` share is the library's (ShiftShown.h): a game's list as a person is shown it, never
// without the game's corrections applied, the settings both read, and the words both say of a player. The
// commands keep the names they call these by, and the tool says on the standard error what a read of the
// settings refuses.
namespace hm::shifts_tool {

using shifts::Counted;
using shifts::NewestVideo;
using shifts::OpenShownList;
using shifts::PlayerName;
using shifts::PlayerWords;
using shifts::ShiftSettings;
using shifts::ShownList;
using shifts::TimesOf;
using shifts::VideoStates;
using shifts::VideoStateWord;
using Times = shifts::ShownTimes;
using Unnamed = shifts::UnnamedTime;

// nullopt where a key is missing or is not what it has to be, with that said for the command on the standard
// error: the command then ends with the status of a configuration. A command that writes nothing into the
// game does not ask for the patience.
std::optional<ShiftSettings> ReadShiftSettings(const std::string& command, bool writes);

} // namespace hm::shifts_tool
