"""Upgrade real small .debs in a private, unprivileged dpkg installation."""

import copy
import json
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from install_scoreboard_layouts import merge_profile


SCRIPTS = Path(__file__).absolute().parent
HOOKS = SCRIPTS.parent / "packaging/scoreboard"
# dpkg installs nothing unless ldconfig and start-stop-daemon are on PATH. They are in the system
# administration directories, which the PATH tools/bazel starts Bazel with leaves out.
DPKG_ENVIRONMENT = dict(os.environ, PATH=os.pathsep.join([os.environ.get("PATH", os.defpath), "/usr/sbin", "/sbin"]))
FIXTURE = {
    "name": "Test Arena",
    "schema": "hstream-scoreboard-layout-v1",
    "size": [160, 80],
    "fields": {"period": {"number": {"digits": [[2, 4, 10, 15]]}}},
}


def sample(name, **positions):
    profile = copy.deepcopy(FIXTURE)
    profile["name"] = name
    for key, x in positions.items():
        profile["fields"][key] = {"number": {"digits": [[x, 4, 10, 15]]}}
    return profile


class LayoutInstallTest(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.tmp = Path(d.name)
        self.root = self.tmp / "root"
        admin = self.root / "var/lib/dpkg"
        admin.mkdir(parents=True)
        (admin / "status").touch()
        self.active = self.root / "opt/hstream/configs/scoreboard-layouts"

    def package(self, version, layouts, *, legacy=False):
        tree = self.tmp / str(version)
        control = tree / "DEBIAN"
        control.mkdir(parents=True)
        (control / "control").write_text(
            f"Package: hstream\nVersion: {version}\nArchitecture: all\n"
            "Maintainer: Test <test@example.invalid>\nDescription: test arena layouts\n"
        )
        prefix = tree / "opt/hstream"
        directory = prefix / "configs/scoreboard-layouts"
        if not legacy:
            scripts = prefix / "scripts"
            scripts.mkdir(parents=True)
            for name in ("scoreboard_layout_catalog.py", "install_scoreboard_layouts.py"):
                shutil.copyfile(SCRIPTS / name, scripts / name)
        directory.mkdir(parents=True)
        for name, profile in layouts.items():
            contents = profile if isinstance(profile, bytes) else json.dumps(profile).encode()
            (directory / (name + ".json")).write_bytes(contents)
        if not legacy:
            subprocess.run(["sh", HOOKS / "stage.sh", tree], check=True)
        deb = tree.with_suffix(".deb")
        subprocess.run(["dpkg-deb", "--root-owner-group", "--build", tree, deb], check=True, capture_output=True)
        return deb

    def dpkg(self, *args):
        result = subprocess.run(
            ["dpkg", f"--root={self.root}", "--force-not-root", "--force-script-chrootless", *args],
            stdin=subprocess.DEVNULL, capture_output=True, text=True, env=DPKG_ENVIRONMENT,
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return result.stderr

    def install(self, package):
        self.dpkg("--install", package)

    def test_registration_upgrade_keeps_local_fields_and_conflicting_radius(self):
        base = sample("Arena", home_score=10, away_score=80)
        local = sample("Arena", home_score=14, away_score=80)
        incoming = {**base, "clock_registration_radius": 18}
        updated, conflicts = merge_profile(base, local, incoming)
        self.assertEqual(updated, {**local, "clock_registration_radius": 18})
        self.assertEqual(conflicts, [])
        custom = {**local, "clock_registration_radius": 7}
        updated, conflicts = merge_profile(base, custom, incoming)
        self.assertEqual(updated, custom)
        self.assertEqual(conflicts, ["clock_registration_radius"])

    def test_upgrade_keeps_each_field_with_its_dead_segments(self):
        # A field is taken whole from one side, so its digits and their dead segments stay together.
        def clock(x, dead=None):
            digits = [[x, 4, 10, 15], [x + 14, 4, 10, 15], [x + 26, 4, 10, 15]]
            fmt = {"digits": digits, "dots": [[x + 11, 6, 2, 2], [x + 11, 12, 2, 2]]}
            if dead is not None:
                fmt["dead_segments"] = dead
            return {"m:ss": fmt}

        def arena(home, away):
            return {**sample("Arena"), "fields": {"home_penalty_1_clock": home, "away_penalty_1_clock": away}}

        base = arena(clock(20), clock(90))
        # The package names dead segments on a row the administrator left alone: the row follows it.
        local = arena(clock(20), clock(92))
        incoming = arena(clock(20, ["f", "g", "a"]), clock(90))
        updated, conflicts = merge_profile(base, local, incoming)
        self.assertEqual(updated, arena(clock(20, ["f", "g", "a"]), clock(92)))
        self.assertEqual(conflicts, [])
        # The administrator's row keeps its boxes and its own dead segments, and takes the other row.
        local = arena(clock(22, ["", "b", ""]), clock(90))
        incoming = arena(clock(20), clock(94, ["e", "", ""]))
        updated, conflicts = merge_profile(base, local, incoming)
        self.assertEqual(updated, arena(clock(22, ["", "b", ""]), clock(94, ["e", "", ""])))
        self.assertEqual(conflicts, [])
        # Both changed one row: the local row stays as it is, without the package's dead segments.
        local = arena(clock(22), clock(90))
        incoming = arena(clock(20, ["f", "g", "a"]), clock(90))
        updated, conflicts = merge_profile(base, local, incoming)
        self.assertEqual(updated, local)
        self.assertEqual(conflicts, ["home_penalty_1_clock"])
        # What is merged is validated: dead segments that leave a numeral dark are refused.
        with self.assertRaisesRegex(ValueError, "Dead segments leave a numeral with no working segment"):
            merge_profile(base, base, arena(clock(20, ["bc", "", ""]), clock(90)))

    def test_fresh_package_publishes_all_shipped_profiles(self):
        source = SCRIPTS.parent / "configs/scoreboard-layouts"
        layouts = {p.stem: p.read_bytes() for p in source.glob("*.json")}
        self.assertLessEqual(
            {
                "all-seasons-red",
                "blaine-super-rink-1",
                "city-national",
                "dublin-iceland",
                "eagles",
                "sharks-ice",
                "sharks-ice-fremont",
                "vallco",
            },
            layouts.keys(),
        )
        self.install(self.package(1, layouts))
        self.assertEqual({p.stem: p.read_bytes() for p in self.active.glob("*.json")}, layouts)

    def test_installs_and_upgrades(self):
        base = sample("Test Arena", home_score=4, away_score=55)
        self.install(self.package(1, {key: base for key in ("changed", "clean", "deleted", "retired")}, legacy=True))
        changed = self.active / "changed.json"
        changed.write_bytes(b"locally changed old file, unknown ancestor\n")
        changed.chmod(0o640)
        (self.active / "deleted.json").unlink()
        # The old package may retire this name at the same time as the transition.
        (self.active / "retired.json").write_bytes(b"custom retired file")
        (self.active / "other.json").write_bytes(b"unrelated venue")
        # A private catalog is never the destination of the package.
        home = self.root / "home/test/.config/hstream-ui"
        home.mkdir(parents=True)
        catalog = home / "scoreboard-layouts.json"
        catalog.write_bytes(b"account catalog")

        current = sample("Test Arena", home_score=12, away_score=64)
        self.install(self.package(2, {key: current for key in ("changed", "clean", "deleted", "vallco", "remove")}))
        self.assertEqual(changed.read_bytes(), b"locally changed old file, unknown ancestor\n")
        self.assertEqual(changed.stat().st_mode & 0o777, 0o640)
        self.assertEqual(json.loads((self.active / "clean.json").read_bytes()), current)
        self.assertEqual((self.active / "retired.json").read_bytes(), b"custom retired file")
        self.assertFalse((self.active / "deleted.json").exists())

        local = sample("Test Arena", home_score=15, away_score=64, home_shots=26)
        del local["fields"]["period"]
        clean = self.active / "clean.json"
        clean.write_text(json.dumps(local))
        clean.chmod(0o640)
        os.utime(clean, (1000, 1000))
        os.setxattr(clean, "user.layout-test", b"local")
        (self.active / "vallco.json").unlink()
        updated = sample("Renamed arena", home_score=19, away_score=89, away_shots=102)
        target = self.package(3, {key: updated for key in ("changed", "clean", "vallco", "new", "deleted")})
        self.install(target)
        expected = sample("Renamed arena", home_score=15, away_score=89, home_shots=26, away_shots=102)
        del expected["fields"]["period"]
        self.assertEqual(json.loads(clean.read_bytes()), expected)
        self.assertEqual(clean.stat().st_mode & 0o777, 0o640)
        self.assertGreater(clean.stat().st_mtime, 1000)
        self.assertEqual(os.getxattr(clean, "user.layout-test"), b"local")
        self.assertEqual(changed.read_bytes(), b"locally changed old file, unknown ancestor\n")
        self.assertEqual(json.loads((self.active / "new.json").read_bytes()), updated)
        self.assertEqual((self.active / "other.json").read_bytes(), b"unrelated venue")
        self.assertEqual(catalog.read_bytes(), b"account catalog")
        for missing in ("deleted", "vallco", "remove"):
            self.assertFalse((self.active / (missing + ".json")).exists())
        before = clean.stat()
        self.install(target)
        self.assertEqual((clean.stat().st_ino, clean.stat().st_mtime_ns), (before.st_ino, before.st_mtime_ns))
        self.assertEqual(json.loads(clean.read_bytes()), expected)
        self.dpkg("--purge", "hstream")
        self.assertFalse((self.active / "new.json").exists())
        self.assertEqual(json.loads(clean.read_bytes()), expected)
        self.assertEqual((self.active / "other.json").read_bytes(), b"unrelated venue")
        self.assertEqual(catalog.read_bytes(), b"account catalog")

    def test_legacy_replacement_between_unpack_and_configure_survives_retries(self):
        self.install(self.package(1, {"arena": FIXTURE}, legacy=True))
        live = self.active / "arena.json"
        live.write_bytes(b"edited before unpack")
        target = self.package(2, {"arena": sample("Updated")})
        self.dpkg("--unpack", target)
        self.active.mkdir(parents=True, exist_ok=True)
        live.write_bytes(b"installed after unpack")
        live_before = live.stat()

        state = self.root / "var/lib/hstream/scoreboard-layouts"
        recovery = state / "legacy-recovery"
        recovery.mkdir(mode=0o700)
        (recovery / "arena.json").write_bytes(b"previous recovery")
        recovered = recovery / "arena.json.1"
        # Interrupt the first configure after linking the backup but before
        # recording the new ancestor and clearing the migration snapshot.
        blocked = state / "base/arena.json"
        blocked.mkdir(parents=True)
        with self.assertRaisesRegex(AssertionError, "IsADirectoryError"):
            self.dpkg("--configure", "hstream")
        self.assertEqual(recovered.read_bytes(), b"edited before unpack")
        self.assertEqual(live.read_bytes(), b"installed after unpack")
        blocked.rmdir()
        self.assertIn(str(recovered), self.dpkg("--configure", "hstream"))
        self.install(target)
        self.assertEqual(live.read_bytes(), b"installed after unpack")
        self.assertEqual((live.stat().st_ino, live.stat().st_mtime_ns), (live_before.st_ino, live_before.st_mtime_ns))
        self.assertEqual(recovery.stat().st_mode & 0o777, 0o700)
        self.assertEqual(
            {p.name: p.read_bytes() for p in recovery.iterdir()},
            {"arena.json": b"previous recovery", "arena.json.1": b"edited before unpack"},
        )
        self.assertFalse((state / "legacy").exists())
        self.dpkg("--purge", "hstream")
        self.assertEqual(recovered.read_bytes(), b"edited before unpack")
        self.assertEqual(live.read_bytes(), b"installed after unpack")

    def test_legacy_install_without_checksums_preserves_bytes(self):
        self.install(self.package(1, {"arena": FIXTURE}, legacy=True))
        (self.root / "var/lib/dpkg/info/hstream.md5sums").unlink()
        arena = self.active / "arena.json"
        original = arena.read_bytes()
        self.install(self.package(2, {"arena": sample("Updated")}))
        self.assertEqual(arena.read_bytes(), original)

    def test_fresh_install_collision_and_symlink(self):
        self.active.mkdir(parents=True)
        existing = self.active / "vallco.json"
        existing.write_bytes(b"private venue\n")
        (self.active / "link.json").symlink_to("elsewhere.json")
        self.install(self.package(1, {"vallco": FIXTURE, "link": FIXTURE}))
        self.assertEqual(existing.read_bytes(), b"private venue\n")
        self.assertEqual(os.readlink(self.active / "link.json"), "elsewhere.json")
        self.assertFalse((self.active / "elsewhere.json").exists())

    def test_configure_does_not_follow_active_directory_symlink(self):
        private = self.tmp / "elsewhere"
        private.mkdir()
        self.active.parent.mkdir(parents=True)
        self.active.symlink_to(private, target_is_directory=True)
        with self.assertRaisesRegex(AssertionError, "symlinked or untrusted directory"):
            self.install(self.package(1, {"arena": FIXTURE}))
        self.assertEqual(list(private.iterdir()), [])

    def test_reference_resize_local_geometry_stays_together(self):
        base = sample("Test", home_score=4, away_score=60)
        local = sample("Test", home_score=5, away_score=60)
        updated = sample("Updated", home_score=8, away_score=120)
        updated["size"] = [320, 160]
        profile, conflicts = merge_profile(base, local, updated)
        self.assertEqual(profile, {**local, "name": "Updated"})
        self.assertEqual(conflicts, ["size/fields"])


if __name__ == "__main__":
    unittest.main()
