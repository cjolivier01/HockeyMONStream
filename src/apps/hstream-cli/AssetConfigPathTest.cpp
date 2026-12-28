// The file a configuration names for one of its assets (AssetConfigPath.h): the home directory in its three
// spellings, alone and before a path; a launch that has no home; and a name that is not absolute, which
// starts from the configuration's directory. The answer is normalised by its text alone.
#include "AssetConfigPath.h"

#include <cstdlib>
#include <iostream>
#include <string>

namespace {

int failures = 0;

void expect(const std::string& raw, const std::string& base, const std::string& wanted, const std::string& what) {
  const std::string got = hm::pipeline_internal::resolve_asset_config_path(raw, base).string();
  if (got == wanted)
    return;
  ++failures;
  std::cerr << "FAILED: " << what << ": " << raw << " from " << base << " is " << got << ", wanted " << wanted << '\n';
}

} // namespace

int main() {
  const std::string base = "/games/one/configs";

  setenv("HOME", "/home/someone", 1);
  // The home directory by itself, in each spelling.
  expect("$HOME", base, "/home/someone", "the variable alone");
  expect("${HOME}", base, "/home/someone", "the variable in braces alone");
  expect("~", base, "/home/someone", "the tilde alone");
  // Before a path. What follows the spelling is taken whole: six, eight and two characters are left out.
  expect("$HOME/models/a.yaml", base, "/home/someone/models/a.yaml", "the variable before a path");
  expect("${HOME}/models/a.yaml", base, "/home/someone/models/a.yaml", "the variable in braces before a path");
  expect("~/models/a.yaml", base, "/home/someone/models/a.yaml", "the tilde before a path");
  // A name that only begins like one of them is a name: it starts from the configuration's directory.
  expect("$HOMEWORK/a.yaml", base, "/games/one/configs/$HOMEWORK/a.yaml", "a longer variable's name");
  expect("${HOME}s/a.yaml", base, "/games/one/configs/${HOME}s/a.yaml", "braces with more behind them");
  expect("~someone/a.yaml", base, "/games/one/configs/~someone/a.yaml", "another account's tilde");
  expect("a/$HOME/b.yaml", base, "/games/one/configs/a/$HOME/b.yaml", "the variable inside a name");
  // An absolute name stays, and a relative one starts from the configuration's directory.
  expect("/opt/models/a.yaml", base, "/opt/models/a.yaml", "an absolute name");
  expect("a.yaml", base, "/games/one/configs/a.yaml", "a file's name");
  expect("models/a.yaml", base, "/games/one/configs/models/a.yaml", "a relative name");
  // Normalised by the text: no file is looked at.
  expect("../models/./a.yaml", base, "/games/one/models/a.yaml", "a name that goes up");
  expect("/opt/x/../models//a.yaml", base, "/opt/models/a.yaml", "an absolute name that goes up");
  expect("~/x/../a.yaml", base, "/home/someone/a.yaml", "a home name that goes up");
  expect("a.yaml", "relative/dir", "relative/dir/a.yaml", "a directory that is not absolute stays so");

  // A home that is itself relative is a name from the configuration's directory.
  setenv("HOME", "home/of/a/test", 1);
  expect("~/a.yaml", base, "/games/one/configs/home/of/a/test/a.yaml", "a home that is not absolute");
  expect("$HOME", base, "/games/one/configs/home/of/a/test", "a home that is not absolute, alone");

  // Without a home, or with an empty one, each spelling is a name like any other.
  for (const bool unset : {true, false}) {
    if (unset)
      unsetenv("HOME");
    else
      setenv("HOME", "", 1);
    const std::string which = unset ? "no home" : "an empty home";
    expect("$HOME", base, "/games/one/configs/$HOME", which + ": the variable alone");
    expect("${HOME}", base, "/games/one/configs/${HOME}", which + ": the variable in braces alone");
    expect("~", base, "/games/one/configs/~", which + ": the tilde alone");
    expect("$HOME/a.yaml", base, "/games/one/configs/$HOME/a.yaml", which + ": the variable before a path");
    expect("${HOME}/a.yaml", base, "/games/one/configs/${HOME}/a.yaml", which + ": braces before a path");
    expect("~/a.yaml", base, "/games/one/configs/~/a.yaml", which + ": the tilde before a path");
    expect("/opt/a.yaml", base, "/opt/a.yaml", which + ": an absolute name");
  }

  if (failures) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "the file a configuration names for an asset: ok\n";
  return 0;
}
