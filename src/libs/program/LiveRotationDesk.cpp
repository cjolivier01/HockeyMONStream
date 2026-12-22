// The desktop's side of a rotation during Play, for tests that drive a
// runner without the desktop: the calls `LiveRotationConfigOwner` makes, in
// this process, which is then the authorization's owner for as long as it
// runs. The desktop also owns the game while its runner plays, and the runner
// is given its claim. With `--claim` this process claims the game, says
// `claimed TOKEN`, which a runner and another desk take as
// HSTREAM_GAME_OPERATION_GAME and HSTREAM_GAME_OPERATION_TOKEN, and releases
// the claim when its input ends. One command a line on stdin, one answer a
// line on stdout:
//
//   authorize DEGREES ID   -> authorized ID changed=0|1 epoch=TEXT
//                             unauthorized epoch=TEXT   (nothing had to be authorized)
//   commit ID              -> committed ID
//   rollback ID            -> rolled-back ID restored=ID|none
//   supersede DEGREES ID   -> superseded ID epoch=TEXT
//
// TEXT is the value the desktop gives the stitcher's `stitched-output-epoch`.
// Any failure answers `failed STATUS`.
//
// `supersede` is not the desktop's call. The desktop authorizes under the
// stitching artifacts' lock, which the stitcher holds while it makes a mask,
// so its next authorization lands before that work or after it. This writes
// the next authorization under the settings' lock alone, in the middle of
// that work: the mask's publication is then refused as superseded, which is
// how a test reaches the stitcher's state of dropping pairs until it is
// given the newer epoch.
#include <cstdio>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>

#include <yaml-cpp/yaml.h>

#include "absl/status/statusor.h"

#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/LiveOutputEpoch.h"
#include "hstream/src/libs/stitching/LiveStitchingGeneration.h"

namespace {
// The pending authorization of a rotation by `degrees`, written beside whatever
// the stitcher is doing. The output's name is the saved one's with the angle
// replaced: the saved name gives the calibration and the canvas.
absl::StatusOr<hm::stitching::LiveStitchedOutputAuthorization> Supersede(
    const std::string& game,
    double degrees,
    const std::string& id) {
  const auto lock = hm::stitching::GameConfigTransactionLock::Acquire(game);
  if (!lock.ok())
    return lock.status();
  try {
    auto saved = YAML::LoadFile(hm::game_storage::StatePath(game, "config.yaml").string());
    const auto output = saved["rink"]["stitched_output_generation"].as<std::string>();
    constexpr std::string_view header = "hstream-stitched-output-v1\nhugin-bytes:";
    const auto digits = output.find('\n', header.size());
    if (output.compare(0, header.size(), header) != 0 || digits == std::string::npos)
      return absl::InvalidArgumentError("The saved output's name is not one this tool reads");
    const auto bytes = std::stoul(output.substr(header.size(), digits - header.size()));
    const auto size = output.find("\noutput-size:", digits + 1 + bytes);
    unsigned width = 0, height = 0;
    if (size == std::string::npos || std::sscanf(output.c_str() + size, "\noutput-size:%ux%u", &width, &height) != 2)
      return absl::InvalidArgumentError("The saved output's name has no size");
    const auto turned =
        hm::stitching::stitched_output_generation_id(output.substr(digits + 1, bytes), degrees, width, height);
    const auto owner = hm::stitching::current_live_stitched_output_owner_process();
    if (!turned.ok() || !owner.ok())
      return turned.ok() ? owner.status() : turned.status();
    saved["rink"]["stitched_output_pending_generation"] = *turned;
    saved["rink"]["stitched_output_pending_authorization_id"] = id;
    saved["rink"]["stitched_output_pending_owner_process"] = *owner;
    const auto published = hm::stitching::publish_game_config(game, YAML::Dump(saved) + "\n");
    if (!published.ok())
      return published;
    return hm::stitching::LiveStitchedOutputAuthorization{*turned, id, true, "0,0,0,0,0,0,0,0"};
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(error.what());
  }
}
} // namespace

int main(int argc, char** argv) {
  const bool claim = argc == 3 && std::string(argv[2]) == "--claim";
  if (argc != 2 && !claim) {
    std::cerr << "usage: live_rotation_desk GAME_DIRECTORY [--claim]\n";
    return 2;
  }
  const std::string game = argv[1];
  std::map<std::string, hm::stitching::LiveStitchedOutputAuthorization> issued;
  const auto failed = [](const absl::Status& status) {
    std::string text = status.ToString();
    for (char& c : text)
      if (c == '\n')
        c = ' ';
    std::cout << "failed " << text << std::endl;
  };
  hm::game_operation::Owner owner;
  if (claim) {
    auto admission = hm::game_operation::Mutation(game);
    const auto token = hm::game_operation::NewToken();
    if (!admission.ok() || !token.ok()) {
      failed(admission.ok() ? token.status() : admission.status());
      return 1;
    }
    owner = hm::game_operation::LocalOwner("pipeline", *token, *token);
    const auto claimed = (*admission)->Claim(owner);
    if (!claimed.ok()) {
      failed(claimed);
      return 1;
    }
    hm::game_operation::RegisterAuthorization(game, owner.token);
    std::cout << "claimed " << owner.token << std::endl;
  }
  for (std::string line; std::getline(std::cin, line);) {
    std::istringstream words(line);
    std::string command, id;
    double degrees = 0;
    words >> command;
    if (command == "authorize" && words >> degrees >> id) {
      const auto authorization = hm::stitching::authorize_live_stitched_output_rotation(game, degrees, id);
      if (!authorization.ok()) {
        failed(authorization.status());
        continue;
      }
      // The desktop names an authorization and its scoreboard value only where it was given one.
      hm::stitching::LiveOutputEpoch epoch{degrees, {}, {}};
      if (*authorization) {
        issued[id] = *authorization;
        epoch.authorization_id = authorization->authorization_id;
        epoch.scoreboard_property_value = authorization->scoreboard_property_value;
        std::cout << "authorized " << id << " changed=" << authorization->invalidate_scoreboard;
      } else {
        std::cout << "unauthorized";
      }
      std::cout << " epoch=" << hm::stitching::serialize_live_output_epoch(epoch) << std::endl;
    } else if (command == "commit" && words >> id && issued.count(id)) {
      const auto status = hm::stitching::commit_live_stitched_output_rotation(game, issued[id].pending_generation, id);
      if (status.ok())
        std::cout << "committed " << id << std::endl;
      else
        failed(status);
    } else if (command == "rollback" && words >> id && issued.count(id)) {
      const auto restored =
          hm::stitching::rollback_live_stitched_output_rotation(game, issued[id].pending_generation, id);
      if (!restored.ok()) {
        failed(restored.status());
        continue;
      }
      if (restored->has_value())
        issued[(*restored)->authorization_id] = **restored;
      std::cout << "rolled-back " << id
                << " restored=" << (restored->has_value() ? (*restored)->authorization_id : std::string("none"))
                << std::endl;
    } else if (command == "supersede" && words >> degrees >> id) {
      const auto authorization = Supersede(game, degrees, id);
      if (!authorization.ok()) {
        failed(authorization.status());
        continue;
      }
      issued[id] = *authorization;
      std::cout << "superseded " << id << " epoch="
                << hm::stitching::serialize_live_output_epoch(
                       {degrees, authorization->authorization_id, authorization->scoreboard_property_value})
                << std::endl;
    } else {
      std::cout << "failed unknown command or authorization: " << line << std::endl;
    }
  }
  if (claim) {
    // Nothing of this process's is left running: the test ended its runner before this.
    auto admission = hm::game_operation::Mutation(game);
    const auto current = admission.ok() ? (*admission)->Read() : admission.status();
    const auto released = !current.ok() ? current.status()
        : !*current                     ? absl::OkStatus()
                                        : (*admission)->Release(owner.token, (**current).revision, true);
    hm::game_operation::ForgetAuthorization(game, owner.token);
    if (!released.ok()) {
      failed(released);
      return 1;
    }
  }
  return 0;
}
