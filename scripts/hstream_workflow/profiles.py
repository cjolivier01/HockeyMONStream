"""Operator-owned resource profiles and frozen runtime preflight."""

import os
from pathlib import Path

from .files import file_digest, private_directory, read_json
from .schema import identifier, positive, require, validate_profile

DEFAULT_FIELDS = {
    "max_parallel",
    "poll_interval_ms",
    "command_timeout_seconds",
    "shutdown_timeout_seconds",
    "observer_timeout_seconds",
}


def combine_profiles(label, alternatives, *, gres=None):
    """Publish one choice while retaining each qualified Slurm/runtime binding."""
    import copy

    profile = copy.deepcopy(alternatives[0])
    profile["label"] = label
    if gres is not None:
        profile["resources"]["gres"] = gres
    profile["resources"]["nodes"] = sorted(
        node for item in alternatives for node in item["resources"]["nodes"]
    )
    profile["qualified_nodes"] = {
        node: copy.deepcopy(evidence)
        for item in alternatives for node, evidence in item["qualified_nodes"].items()
    }
    profile["capabilities"] = [
        kind for kind in profile["capabilities"]
        if all(kind in item["capabilities"] for item in alternatives)
    ]
    profile["alternatives"] = copy.deepcopy(alternatives)
    return validate_profile(profile)


def concrete_profiles(profile):
    return profile.get("alternatives", [profile])


def choose_profile(profile, reservations, history):
    """Balance outstanding stages per computer, then rotate completed work."""
    from .schema import digest

    def load(item):
        identity = digest(item)
        computers = len(item["resources"]["nodes"])
        return (
            sum(row["profile_digest"] == identity for row in reservations) / computers,
            history.count(identity) / computers,
        )

    return min(concrete_profiles(profile), key=load)


def controller_files():
    package = Path(__file__).resolve().parent
    return [package.parent / "hstream-workflow", *sorted(package.glob("*.py"))]


def load_config(registry):
    root = private_directory(registry)
    return validate_config(read_json(root / "config.json"))


def validate_config(config):
    require(isinstance(config, dict), "Invalid workflow registry configuration")
    required = {
        "schema",
        "defaults",
        "profiles",
        "allowed_game_roots",
        "observer_registry",
        "admission_profile",
    }
    require(
        set(config) == required and config["schema"] == 1,
        "Invalid workflow registry configuration",
    )
    defaults = config["defaults"]
    require(
        isinstance(defaults, dict) and set(defaults) == DEFAULT_FIELDS,
        "Workflow defaults must be explicitly resolved from the baseline",
    )
    for key, value in defaults.items():
        positive(value, key)
    require(
        isinstance(config["profiles"], dict) and config["profiles"],
        "Install at least one qualified resource profile",
    )
    pools = {}
    for key, profile in config["profiles"].items():
        identifier(key, "profile ID")
        validate_profile(profile)
        # Aliases cannot grant larger independent counters for the same pool.
        signature = (
            profile["limits"],
            profile["executor"],
            profile["resources"]["devices"],
        )
        require(
            profile["pool"] not in pools or pools[profile["pool"]] == signature,
            "Profiles sharing a pool must share limits and device inventory",
        )
        pools[profile["pool"]] = signature
    admission = config["profiles"].get(config["admission_profile"])
    require(
        admission is not None
        and admission["executor"] == "local"
        and admission["resources"]["gpus"] == 0,
        "Admission requires an explicitly configured local CPU profile",
    )
    roots = config["allowed_game_roots"]
    require(
        isinstance(roots, list) and roots, "Explicit allowed game roots are required"
    )
    for path in roots:
        require(
            isinstance(path, str) and Path(path).is_absolute(),
            "Invalid allowed game root",
        )
    observer = config["observer_registry"]
    require(
        observer is None or isinstance(observer, str) and Path(observer).is_absolute(),
        "Invalid observer registry",
    )
    return config


def validate_game(config, game):
    game = Path(game).resolve(strict=True)
    require(game.is_dir(), "Game directory is unavailable")
    require(
        any(
            game.is_relative_to(Path(root).resolve(strict=True))
            for root in config["allowed_game_roots"]
        ),
        "Game is outside approved workflow roots",
    )
    return game


def preflight_runtime(profile, verified=None):
    validate_profile(profile)
    if "alternatives" in profile:
        for alternative in profile["alternatives"]:
            preflight_runtime(alternative, verified)
        return
    if profile["runtime"].get("installation") == "deployed":
        require(
            os.access(profile["task_command"][0], os.X_OK),
            "HStream is not installed in the configured deployment folder",
        )
        return
    for path, expected in profile["runtime"]["files"].items():
        if verified is not None and (path, expected) in verified:
            continue
        # Runtime binaries can be large, but must still be bounded. This is a
        # protocol safety bound, not an application configuration default.
        actual = file_digest(path, 8 * 1024**3)
        require(
            actual["sha256"] == expected,
            "The frozen native deployment changed: " + path,
        )
        if verified is not None:
            verified.add((path, expected))
    require(
        os.access(profile["task_command"][0], os.X_OK),
        "Native task executable is not executable",
    )
