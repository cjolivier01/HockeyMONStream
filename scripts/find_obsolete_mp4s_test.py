#!/usr/bin/env python3
"""Filesystem regression tests for Plex publication and obsolete-export cleanup."""
import json
import os
from pathlib import Path
import signal
import stat
import subprocess
import sys
import tempfile
import unittest

from find_obsolete_mp4s import (CONFIG_BASE_RE, CONFIG_EVENT_RE, MASK_RE, TELEMETRY_RE, VIDEO_RE, cleanup_targets,
                                export_label, find_obsolete_mp4s, generation_stem, remove_obsolete,
                                symlink_plex_programs)


class PlexLinksTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.home = Path(self.temp.name)
        self.root = self.home / 'Videos'
        self.root.mkdir()
        self.plex = self.home / 'Plex'
        self.plex.mkdir()

    def video(self, name):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.touch()
        return path

    def environment(self):
        """A terminal rich cannot be talked into dressing up by the ambient env."""
        env = {key: value for key, value in os.environ.items()
               if key not in ('FORCE_COLOR', 'TERM', 'COLORTERM', 'TTY_COMPATIBLE')}
        # A fixed width keeps the --clean table from folding its paths.
        return {**env, 'HOME': str(self.home), 'COLUMNS': '200', 'NO_COLOR': '1',
                # rich falls back to ASCII box characters without this.
                'PYTHONIOENCODING': 'utf-8'}

    def run_cli(self, *args, check=True, answers=''):
        script = Path(__file__).with_name('find_obsolete_mp4s.py')
        # A closed stdin keeps an unanswered prompt from hanging the suite.
        return subprocess.run([sys.executable, str(script), str(self.root), *args],
                              env=self.environment(),
                              input=answers, check=check, capture_output=True, text=True)

    def table_cells(self, output):
        """The --clean table's rows, without the box rich draws around them."""
        return [[cell.strip() for cell in line.split('│')[1:4]]
                for line in output.splitlines() if line.count('│') >= 4]

    def test_each_label_keeps_its_newest_generation_and_has_its_own_plex_link(self):
        # A label is a series of its own for cleanup. The newest run of each stays, with its telemetry and its
        # companions, whatever number another label has reached; an older run of the same label goes.
        older = self.video('game/game-program_8k_output-with-audio--first_trial-6.mp4')
        older_sidecar = self.video(str(older.relative_to(self.root)) + '.hstream-archive.json')
        first = self.video('game/game-program_8k_output-with-audio--first_trial-8.mp4')
        sidecar = self.video(str(first.relative_to(self.root)) + '.hstream-archive.json')
        current = self.video('game/game-program_8k_output-with-audio--camera_2-10.mp4')
        older_db = self.video('game/game_telemetry--first_trial-6.db')
        first_db = self.video('game/game_telemetry--first_trial-8.db')
        current_db = self.video('game/game_telemetry--camera_2-10.db')
        older_csv = self.video('game/tracking--first_trial-6.csv')
        first_csv = self.video('game/tracking--first_trial-8.csv')
        current_csv = self.video('game/tracking--camera_2-10.csv')
        source = self.video('game/GX010001.MP4')
        successors = {}
        self.assertEqual(set(find_obsolete_mp4s(self.root, successors)), {older, older_db, older_csv})
        self.assertEqual(successors, {older: first, older_db: first_db, older_csv: first_csv})
        symlink_plex_programs(self.root, self.plex)
        self.assertEqual({p.name: p.resolve() for p in self.plex.iterdir()},
                         {'game--first_trial.mp4': first, 'game--camera_2.mp4': current})
        result = self.run_cli('--dry-run')
        self.assertIn(str(older_sidecar.relative_to(self.root)), result.stderr)
        self.assertNotIn(str(sidecar.relative_to(self.root)), result.stderr)
        self.assertIn('removed 4 files\n', self.run_cli('--clean', '--force').stderr)
        self.assertFalse(any(path.exists() for path in (older, older_sidecar, older_db, older_csv)))
        self.assertTrue(all(path.is_file() for path in (
            first, sidecar, first_db, first_csv, current, current_db, current_csv, source)))
        self.assertIn('removed 0 files\n', self.run_cli('--clean', '--force').stderr)

    def test_planned_and_followed_runs_each_keep_their_newest(self):
        # A run that planned its camera publishes under the label `lookahead`, or `lookahead_label`, beside runs
        # that did not, all in the game's one series of numbers. The newest of each kind stays and gets a link.
        followed_old = self.video('game/game-program_8k_output-with-audio-33.mp4')
        planned_old = self.video('game/game-program_8k_output-with-audio--lookahead-32.mp4')
        planned = self.video('game/game-program_8k_output-with-audio--lookahead-35.mp4')
        followed = self.video('game/game-program_8k_output-with-audio-36.mp4')
        labelled = self.video('game/game-program_8k_output-with-audio--lookahead_trial_2-37.mp4')
        planned_old_db = self.video('game/game_telemetry--lookahead-32.db')
        planned_db = self.video('game/game_telemetry--lookahead-35.db')
        # The followed runs recorded telemetry once, before their newest archive: it is still their newest.
        followed_db = self.video('game/game_telemetry-33.db')
        successors = {}
        self.assertEqual(set(find_obsolete_mp4s(self.root, successors)), {followed_old, planned_old, planned_old_db})
        self.assertEqual(successors, {followed_old: followed, planned_old: planned, planned_old_db: planned_db})
        self.assertTrue(followed_db.is_file())
        # One dash before a word is no label, and neither are two words: such a file is none of the game's exports.
        dashed = self.video('game/game-program_8k_output-with-audio-lookahead-99.mp4')
        words = self.video('game/game-program_8k_output-with-audio--a-b-99.mp4')
        self.assertEqual(set(find_obsolete_mp4s(self.root)), {followed_old, planned_old, planned_old_db})
        expected = {'game.mp4': followed, 'game--lookahead.mp4': planned, 'game--lookahead_trial_2.mp4': labelled}
        self.assertEqual(symlink_plex_programs(self.root, self.plex), set(expected.values()))
        self.assertEqual({p.name: p.resolve() for p in self.plex.iterdir()}, expected)
        self.assertIn('removed 3 files\n', self.run_cli('--clean', '--force').stderr)
        self.assertTrue(all(path.is_file() for path in (
            planned, followed, labelled, planned_db, followed_db, dashed, words)))

    def test_a_label_stands_behind_two_dashes_in_every_kind_of_file(self):
        read = {name: ((match['label'] or ''), match['version']) if (match := VIDEO_RE.fullmatch(name)) else None
                for name in ('game-program_8k_output-with-audio-17.mp4',
                             'game-program_8k_output-with-audio--trial-17.mp4',
                             'game-program_8k_output-with-audio--2nd_try-17.mp4',
                             'game-program_8k_output-with-audio--12-17.mp4',
                             'game-program_8k_output-with-audio-trial-17.mp4',
                             'game-program_8k_output-with-audio-12-17.mp4',
                             'tracking_output--trial.mkv', 'tracking_output--123.mkv', 'tracking_output-123.mkv',
                             'tracking_output.mkv')}
        self.assertEqual(read, {
            'game-program_8k_output-with-audio-17.mp4': ('', '17'),
            'game-program_8k_output-with-audio--trial-17.mp4': ('--trial', '17'),
            'game-program_8k_output-with-audio--2nd_try-17.mp4': ('--2nd_try', '17'),
            # A label can be a number: the two dashes say that it is one.
            'game-program_8k_output-with-audio--12-17.mp4': ('--12', '17'),
            # One dash before a word, or before a second number, is no name of an export.
            'game-program_8k_output-with-audio-trial-17.mp4': None,
            'game-program_8k_output-with-audio-12-17.mp4': None,
            'tracking_output--trial.mkv': ('--trial', None),
            'tracking_output--123.mkv': ('--123', None),
            'tracking_output-123.mkv': ('', '123'),
            'tracking_output.mkv': ('', None)})
        # Every kind of file carries its label at the same place, and a label is its text as it is written.
        self.assertEqual({name: export_label(name) for name in (
            'tracking--trial-3.csv', 'hstream_telemetry--trial.json', 'hstream_replay--trial-3.jsonl',
            'game_telemetry--lookahead_trial-3.db', 'play_tracker_source--trial-3.yaml',
            'play_tracker_event--trial-3-12.yaml', 'rink_mask_0--trial-3.png', 'rink_mask_0--Trial-3.png',
            'tracking-3.csv', 'game_telemetry-3.db', 'a--b_telemetry-3.db', 'rink_mask_0-3.png')}, {
            'tracking--trial-3.csv': '--trial', 'hstream_telemetry--trial.json': '--trial',
            'hstream_replay--trial-3.jsonl': '--trial', 'game_telemetry--lookahead_trial-3.db': '--lookahead_trial',
            'play_tracker_source--trial-3.yaml': '--trial', 'play_tracker_event--trial-3-12.yaml': '--trial',
            'rink_mask_0--trial-3.png': '--trial', 'rink_mask_0--Trial-3.png': '--Trial',
            'tracking-3.csv': '', 'game_telemetry-3.db': '',
            # A game whose id holds two dashes keeps its id: this is its database, with no label.
            'a--b_telemetry-3.db': '', 'rink_mask_0-3.png': ''})
        self.assertEqual([name for name in (
            'tracking-trial-3.csv', 'hstream_telemetry-trial-3.db', 'hstream_replay-trial-3.jsonl',
            'game_telemetry-trial-3.db', 'rink_mask_0-trial-3.png', 'play_tracker_source-trial-3.yaml',
            'play_tracker_event-trial-3-1.yaml')
            if any(pattern.fullmatch(name)
                   for pattern in (TELEMETRY_RE, VIDEO_RE, MASK_RE, CONFIG_BASE_RE, CONFIG_EVENT_RE))], [])
        # So two labels that differ in a capital are two series: neither run supersedes the other.
        capital = self.video('game/game-program_8k_output-with-audio--Trial-3.mp4')
        small = self.video('game/game-program_8k_output-with-audio--trial-5.mp4')
        self.assertEqual(find_obsolete_mp4s(self.root), [])
        symlink_plex_programs(self.root, self.plex)
        self.assertEqual({p.name: p.resolve() for p in self.plex.iterdir()},
                         {'game--Trial.mp4': capital, 'game--trial.mp4': small})
        # A file's kind is its name without its label and its number, whatever the label.
        stems = {name: generation_stem(TELEMETRY_RE.fullmatch(name)) for name in (
            'game_telemetry-7.db', 'game_telemetry--lookahead-18.db', 'game_telemetry--lookahead_trial_2-21.db',
            'game_telemetry--trial-9.sqlite', 'a--b_telemetry-3.db', 'tracking--trial-3.csv',
            'hstream_telemetry--trial.json')}
        self.assertEqual(stems, {
            'game_telemetry-7.db': 'game_telemetry.db', 'game_telemetry--lookahead-18.db': 'game_telemetry.db',
            'game_telemetry--lookahead_trial_2-21.db': 'game_telemetry.db',
            'game_telemetry--trial-9.sqlite': 'game_telemetry.db',
            'a--b_telemetry-3.db': 'a--b_telemetry.db', 'tracking--trial-3.csv': 'tracking.csv',
            'hstream_telemetry--trial.json': 'hstream_telemetry.json'})

    def test_a_label_that_holds_a_stems_word_stays_its_runs_label(self):
        # `new telemetry` is a label, and its run's database is `game_telemetry--new_telemetry-17.db`: the stem
        # ends at the name's first `_telemetry`. Each file here is the newest of its label, so nothing goes.
        followed = self.video('game/game-program_8k_output-with-audio-5.mp4')
        followed_db = self.video('game/game_telemetry-5.db')
        labelled = self.video('game/game-program_8k_output-with-audio--new_telemetry-17.mp4')
        labelled_db = self.video('game/game_telemetry--new_telemetry-17.db')
        routed = self.video('game/game-program_8k_output-with-audio--x_tracking_output-18.mp4')
        self.assertEqual({name: export_label(name)
                          for name in (labelled.name, labelled_db.name, followed_db.name, routed.name)},
                         {labelled.name: '--new_telemetry', labelled_db.name: '--new_telemetry',
                          followed_db.name: '', routed.name: '--x_tracking_output'})
        self.assertEqual(find_obsolete_mp4s(self.root), [])
        # A newer run without a label supersedes the older one without a label, database and all, and leaves
        # the labelled runs alone; a newer labelled run does the same for its own.
        newer = self.video('game/game-program_8k_output-with-audio-20.mp4')
        newer_db = self.video('game/game_telemetry-20.db')
        again = self.video('game/game-program_8k_output-with-audio--new_telemetry-21.mp4')
        again_db = self.video('game/game_telemetry--new_telemetry-21.db')
        successors = {}
        self.assertEqual(set(find_obsolete_mp4s(self.root, successors)),
                         {followed, followed_db, labelled, labelled_db})
        self.assertEqual(successors, {followed: newer, followed_db: newer_db, labelled: again,
                                      labelled_db: again_db})

    def test_a_4k_copy_answers_to_the_newest_export_of_its_own_label(self):
        # The companion rule retires a 4K copy that a newer Program export has left behind. That export is one of
        # the copy's own label: a newer run under another label, or under none, leaves it alone.
        planned = self.video('game/program_8k_output--lookahead-5.mp4')
        planned_4k = self.video('game/program_4k_output--lookahead-5.mp4')
        self.video('game/program_8k_output-6.mp4')
        self.assertEqual(find_obsolete_mp4s(self.root), [])
        newer = self.video('game/program_8k_output--lookahead-7.mp4')
        successors = {}
        self.assertEqual(set(find_obsolete_mp4s(self.root, successors)), {planned, planned_4k})
        self.assertEqual(successors, {planned: newer, planned_4k: newer})

    def test_masks_and_configs_answer_to_the_telemetry_of_their_own_label(self):
        self.video('game/hstream_telemetry-9.db')
        canonical = self.video('game/rink_mask_0.png')
        unlabelled = self.video('game/rink_mask_0-4.png')
        unlabelled_config = self.video('game/play_tracker_source-4-1.yaml')
        # The labelled run's telemetry is at 3: what it left at 3 is current, whatever the unlabelled runs reached.
        self.video('game/tracking--trial-3.csv')
        kept = self.video('game/rink_mask_0--trial-3.png')
        kept_config = self.video('game/play_tracker_source--trial-3-1.yaml')
        older = self.video('game/rink_mask_0--trial-2.png')
        older_config = self.video('game/play_tracker_source--trial-2-1.yaml')
        # Another label's only mask is older than its telemetry, and the canonical mask stands in for it.
        self.video('game/tracking--other-5.csv')
        other = self.video('game/rink_mask_0--other-1.png')
        successors = {}
        self.assertEqual(set(find_obsolete_mp4s(self.root, successors)),
                         {unlabelled, unlabelled_config, older, older_config, other})
        self.assertEqual(successors, {unlabelled: canonical, older: kept, older_config: kept_config,
                                      other: canonical})
        self.assertTrue(canonical.is_file() and kept.is_file() and kept_config.is_file())

    def test_game_named_database_generations_and_legacy_recordings(self):
        legacy = self.video('game/hstream_telemetry-2.db')
        older = self.video('game/game_telemetry-3.db')
        current = self.video('game/game_telemetry-7.db')
        self.assertEqual(set(find_obsolete_mp4s(self.root)), {legacy, older})
        self.assertTrue(current.is_file())

    def test_role_names_in_labels_do_not_change_cleanup_or_plex_routing(self):
        old = self.video('game/game-program_8k_output-with-audio--foo_tracking_output-1.mp4')
        current = self.video('game/game-program_8k_output-with-audio--foo_tracking_output-2.mp4')
        other = self.video('game/game-program_8k_output-with-audio--foo_stitched_output-2.mp4')
        self.assertEqual(find_obsolete_mp4s(self.root), [old])
        symlink_plex_programs(self.root, self.plex)
        self.assertEqual((self.plex / 'game--foo_tracking_output.mp4').resolve(), current)
        self.assertEqual((self.plex / 'game--foo_stitched_output.mp4').resolve(), other)

    def test_each_label_and_unlabeled_group_uses_generation_then_format(self):
        self.video('game/program_4k_output-9.mp4')
        unlabeled = self.video('game/program_mobile_output-10.mp4')
        self.video('game/program_8k_output--trial-11.mp4')
        self.video('game/program_4k_output--trial-11.mp4')
        trial = self.video('game/program_4k_output-with-audio--trial-11.mp4')
        self.video('game/program_mobile_output-with-audio--trial-11.mp4')
        self.video('game/program_4k_output--older-1.mp4')
        older = self.video('game/program_8k_output--older-2.mp4')
        self.video('game/program_8k_output--123.mp4')
        numeric = self.video('game/program_8k_output--123-7.mp4')
        self.video('game/stitched_output--trial-99.mp4')
        self.video('game/program_8k_output--trial-100.mkv')
        expected = {'game.mp4': unlabeled, 'game--trial.mp4': trial,
                    'game--older.mp4': older, 'game--123.mp4': numeric}
        self.assertEqual(symlink_plex_programs(self.root, self.plex), set(expected.values()))
        self.assertEqual({p.name: p.resolve() for p in self.plex.iterdir()}, expected)

    def test_republishing_labels_keeps_other_groups_and_retires_old_aliases(self):
        old = self.video('game/program_8k_output--trial-1.mp4')
        other = self.video('game/program_8k_output--other-3.mp4')
        vanished = self.video('game/program_8k_output--vanished-4.mp4')
        # Migrate the former single-per-game link too.
        (self.plex / 'game.mp4').symlink_to(old)
        (self.plex / 'old-alias.mp4').symlink_to(old)
        symlink_plex_programs(self.root, self.plex)
        current = self.video('game/program_8k_output--trial-12.mp4')
        vanished.unlink()
        symlink_plex_programs(self.root, self.plex)
        self.assertEqual({p.name: p.resolve() for p in self.plex.iterdir()},
                         {'game--trial.mp4': current, 'game--other.mp4': other})

    def test_a_label_collision_preserves_all_links_and_blocks_cleanup(self):
        chosen = self.video('game/program_8k_output-3.mp4')
        labeled = self.video('game/program_8k_output--trial-4.mp4')
        alias = self.plex / 'old.mp4'
        alias.symlink_to(chosen)
        collision = self.plex / 'game--trial.mp4'
        collision.write_text('keep')
        failed = self.run_cli('--clean', '--force', '--symlink-plex', check=False)
        self.assertEqual(failed.returncode, 2)
        self.assertIn('cannot sweep games that were not published: game', failed.stderr)
        self.assertEqual({p.name for p in self.plex.iterdir()}, {'old.mp4', 'game--trial.mp4'})
        self.assertEqual(collision.read_text(), 'keep')
        self.assertTrue(chosen.is_file() and labeled.is_file())

    def test_dry_run_and_publication_detect_colliding_game_and_label_names(self):
        labeled = self.video('game/program_8k_output--trial-2.mp4')
        unlabeled = self.video('game--trial/program_8k_output-3.mp4')
        dry = self.run_cli('--dry-run', '--symlink-plex', check=False)
        self.assertEqual(dry.returncode, 2)
        self.assertIn('cannot sweep games that were not published: game--trial', dry.stderr)
        self.assertEqual(list(self.plex.iterdir()), [])
        live = self.run_cli('--clean', '--force', '--symlink-plex', check=False)
        self.assertEqual(live.returncode, 2)
        self.assertIn('cannot sweep games that were not published: game--trial', live.stderr)
        self.assertEqual({p.name: p.resolve() for p in self.plex.iterdir()}, {'game--trial.mp4': labeled})
        self.assertTrue(labeled.is_file() and unlabeled.is_file())

    def test_labeled_dry_run_and_cleanup_spare_every_published_group(self):
        old = self.video('game/program_8k_output--trial-1.mp4')
        trial = self.video('game/program_8k_output--trial-2.mp4')
        other = self.video('game/program_8k_output--other-3.mp4')
        unlabeled = self.video('game/program_8k_output-4.mp4')
        sidecars = [self.video(str(path.relative_to(self.root)) + '.hstream-archive.json')
                    for path in (trial, other, unlabeled)]
        trial.chmod(0o600)
        dry = self.run_cli('--dry-run', '--symlink-plex')
        self.assertEqual(list(self.plex.iterdir()), [])
        self.assertEqual(stat.S_IMODE(trial.stat().st_mode), 0o600)
        self.assertIn('would remove 1 file\n', dry.stderr)
        cleaned = self.run_cli('--clean', '--force', '--symlink-plex')
        self.assertIn('removed 1 file\n', cleaned.stderr)
        self.assertFalse(old.exists())
        self.assertTrue(all(path.is_file() for path in (trial, other, unlabeled, *sidecars)))
        self.assertEqual({p.resolve() for p in self.plex.iterdir()}, {trial, other, unlabeled})
        # A cleanup without publication keeps the newest of each label as well.
        self.assertEqual(find_obsolete_mp4s(self.root), [])

    def test_latest_generation_then_4k_and_shallow_scan(self):
        self.video('sharks/tracking_output-2.mp4')
        chosen = self.video('sharks/program_4k_output-2.mp4')
        self.video('sharks/stitched_output-99.mp4')
        self.video('sharks/tracking_output-100.mkv')
        self.video('season/chicago/tracking_output-5.mp4')
        self.video('tracking_output-1.mp4')
        symlink_plex_programs(self.root, self.plex)
        self.assertEqual(list(self.plex.iterdir()), [self.plex / 'sharks.mp4'])
        self.assertEqual((self.plex / 'sharks.mp4').resolve(), chosen)
        newer = self.video('sharks/program_8k_output-10.mp4')
        symlink_plex_programs(self.root, self.plex)
        self.assertEqual((self.plex / 'sharks.mp4').resolve(), newer)

    def test_relative_target_replaces_an_absolute_link(self):
        chosen = self.video('game/program_4k_output-1.mp4')
        chosen.chmod(0o600)
        link = self.plex / 'game.mp4'
        link.symlink_to(chosen)
        symlink_plex_programs(self.root, self.plex)
        target = link.readlink()
        self.assertFalse(target.is_absolute())
        self.assertEqual(target.parts[-3:], ('Videos', 'game', 'program_4k_output-1.mp4'))
        self.assertEqual(link.resolve(), chosen.resolve())
        self.assertEqual(stat.S_IMODE(chosen.stat().st_mode), 0o644)

    def test_remove_every_matching_link_including_dangling_and_relative(self):
        chosen = self.video('game/game-program-4k_output-with-audio-3.mp4')
        (self.plex / 'arbitrary-name.avi').symlink_to(chosen)
        (self.plex / 'dangling').symlink_to('../Videos/game/removed.mp4')
        (self.plex / 'nested').symlink_to('../Videos/game/nested/removed.mp4')
        (self.plex / 'directory').symlink_to(chosen.parent)
        (self.plex / 'unrelated').symlink_to('../Videos/game-other/old.mp4')
        (self.plex / 'regular').write_text('keep')
        symlink_plex_programs(self.root, self.plex)
        self.assertEqual({p.name for p in self.plex.iterdir()}, {'game.mp4', 'unrelated', 'regular'})
        self.assertEqual((self.plex / 'game.mp4').resolve(), chosen)

    def test_collision_preserves_files_and_old_links(self):
        chosen = self.video('game/tracking_output.mp4')
        old = self.plex / 'old'
        old.symlink_to(chosen)
        collision = self.plex / 'game.mp4'
        for kind in ('regular', 'unrelated_link', 'directory'):
            with self.subTest(kind=kind):
                if kind == 'regular':
                    collision.write_text('keep')
                elif kind == 'unrelated_link':
                    collision.symlink_to('/missing/unrelated.mp4')
                else:
                    collision.mkdir()
                symlink_plex_programs(self.root, self.plex)
                self.assertTrue(old.is_symlink())
                if kind == 'regular':
                    self.assertEqual(collision.read_text(), 'keep')
                elif kind == 'unrelated_link':
                    self.assertEqual(collision.readlink(), Path('/missing/unrelated.mp4'))
                if kind == 'directory':
                    collision.rmdir()
                else:
                    collision.unlink()

    def test_published_program_is_not_a_cleanup_candidate(self):
        chosen = self.video('game/program_4k_output-2.mp4')
        sidecar = self.video('game/program_4k_output-2.mp4.hstream-archive.json')
        self.video('game/stitched_output-3.mp4')
        ordinary = self.run_cli()
        self.assertIn(str(chosen.relative_to(self.root)), ordinary.stdout)
        published = self.run_cli('--symlink-plex', '--plex-dir', str(self.plex), '--clean', '--force')
        self.assertIn('removed 0 files', published.stderr)
        self.assertEqual((self.plex / 'game.mp4').resolve(), chosen)
        self.assertTrue(sidecar.is_file(), 'a published export must keep its origin')

    def test_cli_opt_in_default_override_and_missing_directory(self):
        chosen = self.video('game/tracking_output-2.mp4')
        obsolete = self.video('game/tracking_output-1.mp4')
        run = self.run_cli
        self.assertEqual(run().stdout, str(obsolete.relative_to(self.root)) + '\n')
        self.assertEqual(list(self.plex.iterdir()), [])
        self.assertEqual(run('--symlink-plex').stdout, str(obsolete.relative_to(self.root)) + '\n')
        self.assertEqual((self.plex / 'game.mp4').resolve(), chosen)
        other = self.home / 'Other'
        other.mkdir()
        run('--symlink-plex', '--plex-dir', '~/Other')
        self.assertEqual((other / 'game.mp4').resolve(), chosen)
        missing = self.home / 'missing'
        self.assertIn('Skipping Plex links', run('--symlink-plex', '--plex-dir', str(missing)).stderr)
        self.assertFalse(missing.exists())
        missing.touch()
        self.assertIn('Skipping Plex links', run('--symlink-plex', '--plex-dir', str(missing)).stderr)

    def test_shift_documents_and_player_videos_are_never_listed(self):
        # What hstream-shifts keeps in a game: lists, corrections, a roster, evidence and work files under
        # _hockeymon/shifts/, and each player's videos with their sidecars under shifts/, beside sheets and
        # sheets of stills. None of their names is an export's, a telemetry file's, a config's or a mask's,
        # in a game whose own name holds an export's words either, so no version of one is ever taken for
        # obsolete: an earlier video stays until its owner removes it.
        kept = [self.video(name) for name in (
            'game/_hockeymon/shifts/shifts-3.json',
            'game/_hockeymon/shifts/shifts-2.json',
            'game/_hockeymon/shifts/shifts--trial-8.json',
            'game/_hockeymon/shifts/imported-scoresheet.json',
            'game/_hockeymon/shifts/corrections.json',
            'game/_hockeymon/shifts/roster.json',
            'game/_hockeymon/shifts/shifts-3.evidence',
            'game/_hockeymon/shifts/shifts-2.evidence',
            'game/_hockeymon/shifts/.lock',
            'game/_hockeymon/shifts/work/export-abc123/video.mp4',
            'game/shifts/game-shifts-home-17-program_4k-3-v1.mp4',
            'game/shifts/game-shifts-home-17-program_4k-3-v1.mp4.hstream-shift-video.json',
            'game/shifts/game-shifts-home-17-program_4k-3-v2.mp4',
            'game/shifts/game-shifts-home-17-program_4k-3-v2.mp4.hstream-shift-video.json',
            'game/shifts/game-shifts-home-17-program_4k-2-v1.mp4',
            'game/shifts/game-shifts-home-17-program_4k-3-review-v1.mp4',
            'game/shifts/game-shifts-away-u1-tracking-v1.mp4',
            'game/shifts/game-shifts-home-07-stitched-44288-v12.mp4',
            'game/shifts/game-shifts-home-17-archive-v1.mp4',
            'game/shifts/game-sheet-shifts-3-v1.csv',
            'game/shifts/game-sheet-shifts-3-v2.csv',
            'game/shifts/game-sheet-imported-scoresheet-v1.csv',
            'game/shifts/game-sheet-shifts--trial-8-v1.csv',
            'game/shifts/game-shifts-home-17-program_4k-3-stills-v1.png',
            'game/shifts/game-shifts-home-17-program_4k-3-stills-v2.png',
            'a-tracking_output/shifts/a-tracking_output-shifts-home-17-program_4k-3-v1.mp4',
            'a-tracking_output/shifts/a-tracking_output-shifts-home-17-program_4k-3-v2.mp4',
            'b_telemetry-1/shifts/b_telemetry-1-shifts-home-17-program_4k-3-v1.mp4',
            'b_telemetry-1/shifts/b_telemetry-1-shifts-home-17-program_4k-3-v2.mp4',
            # A sheet as `hstream-shifts sheet` names one, GAME-sheet-LIST-vK.csv, in those games and in one
            # whose name is the first word of a telemetry table's, with the dash a label begins with.
            'a-tracking_output/shifts/a-tracking_output-sheet-shifts-3-v1.csv',
            'a-tracking_output/shifts/a-tracking_output-sheet-shifts-3-v2.csv',
            'b_telemetry-1/shifts/b_telemetry-1-sheet-shifts-3-v1.csv',
            'b_telemetry-1/shifts/b_telemetry-1-sheet-shifts-3-v2.csv',
            'tracking-/shifts/tracking--sheet-shifts-3-v1.csv',
            'tracking-/shifts/tracking--sheet-shifts-3-v2.csv',
            # A sheet of stills as `hstream-shifts stills` names one, GAME-shifts-SIDE-NUMBER-KIND[-N]-stills-vK.png:
            # of an archive without a number, of a player without one, and in those games.
            'game/shifts/game-shifts-away-u1-tracking-stills-v1.png',
            'game/shifts/game-shifts-home-07-stitched-44288-stills-v12.png',
            'game/shifts/game-shifts-home-17-archive-stills-v1.png',
            'a-tracking_output/shifts/a-tracking_output-shifts-home-17-program_4k-3-stills-v1.png',
            'a-tracking_output/shifts/a-tracking_output-shifts-home-17-program_4k-3-stills-v2.png',
            'b_telemetry-1/shifts/b_telemetry-1-shifts-home-17-program_4k-3-stills-v1.png',
            'b_telemetry-1/shifts/b_telemetry-1-shifts-home-17-program_4k-3-stills-v2.png',
            # And a picture a person named with `--out`, in a game's shifts and beside its recordings.
            'game/shifts/seventeen.png',
            'game/seventeen.png',
        )]
        for name in kept:
            for pattern in (VIDEO_RE, TELEMETRY_RE, CONFIG_BASE_RE, CONFIG_EVENT_RE, MASK_RE):
                self.assertIsNone(pattern.fullmatch(name.name), name.name)
        # Beside them, two runs' exports: the older run is what the sweep lists, and nothing else.
        older = [self.video(f'game/game-{kind}_output-with-audio-2.mp4') for kind in ('program_4k', 'stitched')]
        older.append(self.video('game/game_telemetry-2.db'))
        newer = [self.video(f'game/game-{kind}_output-with-audio-3.mp4') for kind in ('program_4k', 'stitched')]
        newer.append(self.video('game/game_telemetry-3.db'))
        self.assertEqual(sorted(self.run_cli().stdout.split()),
                         sorted(str(path.relative_to(self.root)) for path in older))
        self.assertEqual(self.run_cli('--dry-run').stdout, '')
        self.run_cli('--clean', '--force')
        for path in older:
            self.assertFalse(path.exists(), path)
        for path in kept + newer:
            self.assertTrue(path.is_file(), path)
        # And the pass that links a game's newest Program copy for a media library takes none of them.
        self.run_cli('--symlink-plex', '--plex-dir', str(self.plex))
        self.assertEqual(sorted(link.name for link in self.plex.iterdir()), ['game.mp4'])
        self.assertEqual((self.plex / 'game.mp4').resolve(), newer[0])

    def test_an_obsolete_archive_takes_its_origin_sidecar(self):
        self.video('game/program_4k_output-2.mp4')
        kept = self.video('game/program_4k_output-2.mp4.hstream-archive.json')
        self.video('game/program_4k_output-1.mp4')
        self.video('game/program_4k_output-1.mp4.hstream-archive.json')
        # The video is listed first: an interrupt there leaves an orphan the
        # sweep catches next run, where the reverse strands a live export.
        self.assertEqual(self.run_cli().stdout.split(),
                         ['game/program_4k_output-1.mp4',
                          'game/program_4k_output-1.mp4.hstream-archive.json'])
        self.assertTrue(kept.is_file())

    def test_the_newest_telemetry_survives_a_video_only_run(self):
        # The later run published video without DriveGPT, so its generation
        # runs ahead of every database and there is no newer one to keep.
        self.video('game/game-program_8k_output-with-audio-1.mp4')
        self.video('game/game-program_8k_output-with-audio-2.mp4')
        kept = self.video('game/game_telemetry-1.db')
        self.run_cli('--clean', '--force')
        self.assertTrue(kept.is_file(), 'a game must not be left with no telemetry at all')
        older = self.video('game/game_telemetry-0.db')
        self.run_cli('--clean', '--force')
        self.assertTrue(kept.is_file() and not older.exists(), 'superseded telemetry still goes')

    def test_a_file_named_only_like_a_sidecar_is_ignored(self):
        self.video('game/tracking_output-1.mp4')
        stray = self.video('game/.hstream-archive.json')
        self.run_cli('--clean', '--force')
        self.assertTrue(stray.is_file())

    def test_a_sidecar_whose_export_is_already_gone_is_swept(self):
        self.video('game/program_4k_output-2.mp4')
        orphan = self.video('game/program_4k_output-1.mp4.hstream-archive.json')
        self.video('game/notes.json')
        self.assertEqual(self.run_cli().stdout.split(), [str(orphan.relative_to(self.root))])
        self.run_cli('--clean', '--force')
        self.assertFalse(orphan.exists())

    def test_orphans_are_listed_in_order_with_everything_else(self):
        self.video('game/program_4k_output-2.mp4')
        self.video('game/program_4k_output-1.mp4.hstream-archive.json')
        self.video('game/tracking_output-2.mp4')
        self.video('game/tracking_output-1.mp4')
        # The orphan sorts before the obsolete video, not after everything.
        self.assertEqual(self.run_cli().stdout.split(),
                         ['game/program_4k_output-1.mp4.hstream-archive.json',
                          'game/tracking_output-1.mp4'])

    def test_an_export_on_a_detached_volume_keeps_its_sidecar(self):
        self.video('game/program_4k_output-2.mp4')
        offline = self.root / 'game/program_4k_output-3.mp4'
        offline.symlink_to(self.home / 'detached-volume/program_4k_output-3.mp4')
        sidecar = self.video('game/program_4k_output-3.mp4.hstream-archive.json')
        self.assertEqual(self.run_cli('--clean', '--force').stderr.splitlines()[-1], 'removed 0 files')
        self.assertTrue(sidecar.is_file(), 'an export that is away is not an export that is gone')
        self.assertTrue(offline.is_symlink())

    def test_a_missing_plex_destination_cannot_sweep(self):
        chosen = self.video('game/program_4k_output-3.mp4')
        sidecar = self.video('game/program_4k_output-3.mp4.hstream-archive.json')
        self.video('game/stitched_output-9.mp4')
        unmounted = self.home / 'nas/Plex'
        failed = self.run_cli('--clean', '--symlink-plex', '--plex-dir', str(unmounted), check=False)
        self.assertEqual(failed.returncode, 2)
        self.assertIn('--plex-dir is not an existing directory', failed.stderr)
        self.assertTrue(chosen.is_file() and sidecar.is_file())

    def test_clean_and_dry_run_cannot_be_combined(self):
        failed = self.run_cli('--clean', '--dry-run', check=False)
        self.assertEqual(failed.returncode, 2)
        self.assertIn('not allowed with argument', failed.stderr)

    def test_a_dry_run_previews_the_published_sweep_without_publishing(self):
        self.video('game/stitched_output-9.mp4')
        chosen = self.video('game/program_4k_output-3.mp4')
        chosen.chmod(0o600)
        self.video('game/program_4k_output-3.mp4.hstream-archive.json')
        # write_job_scripts only looks at directories holding a game config.
        self.video('game/_hockeymon/config.yaml')
        dry = self.run_cli('--dry-run', '--symlink-plex', '--plex-dir', str(self.plex), '--write-jobs')
        self.assertEqual(list(self.plex.iterdir()), [], 'a dry run must not rewrite the library')
        self.assertNotIn('job script', dry.stderr, 'a dry run must not write job scripts')
        self.assertNotIn('hstream-job', dry.stderr, 'a dry run must not run hstream-job')
        # What --clean --symlink-plex would really do, not what it would do
        # without the sparing that publication performs.
        self.assertIn('would remove 0 files', dry.stderr)
        self.assertTrue(chosen.is_file())
        self.assertEqual(stat.S_IMODE(chosen.stat().st_mode), 0o600)

    def test_a_game_plex_could_not_publish_cannot_be_swept(self):
        chosen = self.video('game/program_4k_output-3.mp4')
        sidecar = self.video('game/program_4k_output-3.mp4.hstream-archive.json')
        self.video('game/stitched_output-9.mp4')
        # Somebody dropped a real file where this game's link belongs, so
        # publication skips the game and spares nothing.
        (self.plex / 'game.mp4').touch()
        failed = self.run_cli('--clean', '--symlink-plex', '--plex-dir', str(self.plex), check=False)
        self.assertEqual(failed.returncode, 2)
        self.assertIn('cannot sweep games that were not published: game', failed.stderr)
        self.assertTrue(chosen.is_file() and sidecar.is_file())

    def test_a_video_that_cannot_be_removed_keeps_its_sidecar(self):
        self.video('game/tracking_output-2.mp4')
        obsolete = self.video('game/tracking_output-1.mp4')
        sidecar = self.video('game/tracking_output-1.mp4.hstream-archive.json')
        targets = cleanup_targets(self.root, set(), False)
        self.assertEqual(targets, [(obsolete, sidecar)])
        # Another process got there first, so the unlink raises and the pair
        # must not be split: the sidecar is the surviving export's origin.
        obsolete.unlink()
        self.assertEqual(remove_obsolete(targets, self.root, False, False), 1)
        self.assertTrue(sidecar.is_file(), 'a video that did not go keeps its origin')

    def test_a_plex_published_export_keeps_its_sidecar(self):
        # The stitched export carries the newest generation, so the 4K is an
        # obsolete companion by version, yet it is the only thing Plex links.
        self.video('game/stitched_output-9.mp4')
        chosen = self.video('game/program_4k_output-3.mp4')
        sidecar = self.video('game/program_4k_output-3.mp4.hstream-archive.json')
        self.run_cli('--clean', '--force', '--symlink-plex', '--plex-dir', str(self.plex))
        self.assertEqual((self.plex / 'game.mp4').resolve(), chosen)
        self.assertTrue(chosen.is_file() and sidecar.is_file())

    def test_dry_run_reports_on_stderr_what_clean_would_delete(self):
        current = self.video('game/tracking_output-2.mp4')
        obsolete = self.video('game/tracking_output-1.mp4')
        sidecar = self.video('game/tracking_output-1.mp4.hstream-archive.json')
        dry = self.run_cli('--dry-run')
        # Nothing on stdout: piping a dry run into rm must remove nothing.
        self.assertEqual(dry.stdout, '')
        self.assertIn('would remove game/tracking_output-1.mp4\n', dry.stderr)
        self.assertIn('would remove game/tracking_output-1.mp4.hstream-archive.json\n', dry.stderr)
        self.assertIn('would remove 2 files\n', dry.stderr)
        self.assertTrue(obsolete.is_file() and sidecar.is_file())
        cleaned = self.run_cli('--clean', '--force')
        self.assertIn('removed game/tracking_output-1.mp4\n', cleaned.stderr)
        self.assertIn('removed 2 files\n', cleaned.stderr)
        self.assertFalse(obsolete.exists() or sidecar.exists())
        self.assertTrue(current.is_file())
        self.assertIn('removed 0 files\n', self.run_cli('--clean', '--force').stderr)

    def test_a_symlink_named_like_an_older_export_is_left_alone(self):
        current = self.video('game/tracking_output-2.mp4')
        link = self.root / 'game/tracking_output-1.mp4'
        link.symlink_to(current)
        sidecar = self.video('game/tracking_output-1.mp4.hstream-archive.json')
        listed = self.run_cli()
        self.assertIn('Skipping symlink: game/tracking_output-1.mp4', listed.stderr)
        self.assertEqual(listed.stdout, '', 'a pipe into rm must not take the link either')
        self.run_cli('--clean', '--force')
        self.assertTrue(link.is_symlink() and current.is_file())
        self.assertTrue(sidecar.is_file(), 'a spared link must keep its sidecar')

    def test_a_failed_removal_is_reported_in_the_exit_code(self):
        self.video('game/tracking_output-2.mp4')
        self.video('game/tracking_output-1.mp4')
        game = self.root / 'game'
        game.chmod(0o500)
        self.addCleanup(game.chmod, 0o700)
        failed = self.run_cli('--clean', '--force', check=False)
        self.assertEqual(failed.returncode, 1)
        self.assertIn('Could not remove game/tracking_output-1.mp4', failed.stderr)

    def test_the_clean_table_pairs_each_file_with_what_supersedes_it(self):
        self.video('game/tracking_output-2.mp4')
        self.video('game/tracking_output-1.mp4')
        self.video('game/tracking_output-1.mp4.hstream-archive.json')
        self.video('game/program_4k_output-2.mp4')
        self.video('game/program_4k_output-1.mp4.hstream-archive.json')
        self.assertEqual(self.table_cells(self.run_cli('--clean').stderr), [
            ['1', 'game/program_4k_output-1.mp4.hstream-archive.json', '(export already gone)'],
            ['2', 'game/tracking_output-1.mp4', 'game/tracking_output-2.mp4'],
            ['3', 'game/tracking_output-1.mp4.hstream-archive.json',
             '(origin of game/tracking_output-1.mp4)'],
        ])

    def test_each_file_is_tabled_against_its_own_kind_before_the_generation(self):
        self.video('game/hstream_telemetry-7.db')
        self.video('game/tracking-7.csv')
        self.video('game/tracking-2.csv')
        self.video('game/camera-2.csv')
        # Nothing carries camera.csv forward, and naming whichever file holds
        # the generation would read as the readings having moved in there.
        self.assertEqual(self.table_cells(self.run_cli('--clean').stderr), [
            ['1', 'game/camera-2.csv', '(nothing of its kind survives)'],
            ['2', 'game/tracking-2.csv', 'game/tracking-7.csv'],
        ])

    def test_a_game_name_is_not_rich_markup(self):
        # Brackets are a style tag and an unbalanced pair aborts the render;
        # colons are an emoji. All three are legal in a directory name.
        for game in ('sharks [away]', 'ducks [/] sharks', 'a:vs:b'):
            self.video(f'{game}/tracking_output-2.mp4')
            self.video(f'{game}/tracking_output-1.mp4')
        rows = self.table_cells(self.run_cli('--clean').stderr)
        self.assertEqual([cells[1] for cells in rows],
                         ['a:vs:b/tracking_output-1.mp4',
                          'ducks [/] sharks/tracking_output-1.mp4',
                          'sharks [away]/tracking_output-1.mp4'])

    def test_the_column_never_names_a_file_the_same_sweep_takes(self):
        # The 4K is retired by its own newer generation, which the companion
        # rule then retires in favour of the stitched export.
        self.video('game/program_4k_output-1.mp4')
        self.video('game/program_4k_output-3.mp4')
        self.video('game/stitched_output-9.mp4')
        self.assertEqual(self.table_cells(self.run_cli('--clean').stderr), [
            ['1', 'game/program_4k_output-1.mp4', 'game/stitched_output-9.mp4'],
            ['2', 'game/program_4k_output-3.mp4', 'game/stitched_output-9.mp4'],
        ])

    def test_a_program_export_outranks_a_stitching_intermediate(self):
        self.video('game/program_4k_output-2.mp4')
        self.video('game/program_8k_output-9.mp4')
        self.video('game/stitched_output-9.mp4')
        # Both survivors are generation 9, and the companion rule is about
        # Program exports, so the one Plex publishes is the one to name.
        self.assertEqual(self.table_cells(self.run_cli('--clean').stderr),
                         [['1', 'game/program_4k_output-2.mp4', 'game/program_8k_output-9.mp4']])

    def test_a_config_event_is_paired_across_generations_not_sequences(self):
        self.video('game/hstream_telemetry-7.db')
        self.video('game/play_tracker_source-7-1.yaml')
        self.video('game/play_tracker_source-2-1.yaml')
        # The trailing -1 is the event sequence; the generation is the 2.
        self.assertEqual(self.table_cells(self.run_cli('--clean').stderr),
                         [['1', 'game/play_tracker_source-2-1.yaml',
                           'game/play_tracker_source-7-1.yaml']])

    def test_a_link_onto_a_doomed_export_is_not_a_successor(self):
        going = self.video('game/tracking_output-2.mp4')
        link = self.root / 'game/tracking_output-3.mp4'
        link.symlink_to(going.name)
        # Discovery came through the link, so the generation it carries is the
        # file below it. Naming the link would promise a dangling one.
        self.assertEqual(self.table_cells(self.run_cli('--clean').stderr),
                         [['1', 'game/tracking_output-2.mp4', '(nothing of its kind survives)']])

    def test_a_bare_config_artifact_pairs_across_generations(self):
        for generation in (5, 7):
            (self.root / f'game/hstream_telemetry-{generation}.json').parent.mkdir(
                parents=True, exist_ok=True)
            (self.root / f'game/hstream_telemetry-{generation}.json').write_text(json.dumps(
                {'config_provenance': {'source_artifact': f'play_tracker_source-{generation}.yaml'}}))
            self.video(f'game/play_tracker_source-{generation}.yaml')
        # The -5 suffix is this one's generation, not an event sequence, so it
        # belongs with play_tracker_source-7.yaml and not with a database.
        self.assertEqual(self.table_cells(self.run_cli('--clean').stderr), [
            ['1', 'game/hstream_telemetry-5.json', 'game/hstream_telemetry-7.json'],
            ['2', 'game/play_tracker_source-5.yaml', 'game/play_tracker_source-7.yaml'],
        ])

    def test_a_labelled_config_artifact_answers_to_the_manifest_of_its_own_label(self):
        (self.root / 'game').mkdir(parents=True)
        for label, generations in (('', (5, 9)), ('--trial', (6, 7))):
            for generation in generations:
                (self.root / f'game/hstream_telemetry{label}-{generation}.json').write_text(json.dumps(
                    {'config_provenance': {'source_artifact': f'play_tracker_source{label}-{generation}.yaml'}}))
                self.video(f'game/play_tracker_source{label}-{generation}.yaml')
        # Each -N is its run's generation, as its run's manifest says. The labelled run at 7 is the newest of its
        # label and keeps its config beside the unlabelled run at 9.
        self.assertEqual(self.table_cells(self.run_cli('--clean').stderr), [
            ['1', 'game/hstream_telemetry--trial-6.json', 'game/hstream_telemetry--trial-7.json'],
            ['2', 'game/hstream_telemetry-5.json', 'game/hstream_telemetry-9.json'],
            ['3', 'game/play_tracker_source--trial-6.yaml', 'game/play_tracker_source--trial-7.yaml'],
            ['4', 'game/play_tracker_source-5.yaml', 'game/play_tracker_source-9.yaml'],
        ])

    def test_the_4k_program_outranks_the_tracking_export_plex_passed_over(self):
        self.video('game/program-4k_output-2.mp4')
        chosen = self.video('game/program_4k_output-9.mp4')
        self.video('game/tracking_output-9.mp4')
        cleaned = self.run_cli('--clean', '--symlink-plex', '--plex-dir', str(self.plex), answers='n\n')
        # Whatever the table credits has to be what the library ends up with.
        self.assertEqual(self.table_cells(cleaned.stderr),
                         [['1', 'game/program-4k_output-2.mp4', 'game/program_4k_output-9.mp4']])
        self.assertEqual((self.plex / 'game.mp4').resolve(), chosen)

    def test_the_answer_is_about_the_sweep_and_not_about_publication(self):
        self.video('game/tracking_output-2.mp4')
        obsolete = self.video('game/tracking_output-1.mp4')
        refused = self.run_cli('--clean', '--quiet', '--symlink-plex', '--plex-dir', str(self.plex),
                               answers='n\n')
        self.assertIn('removed 0 files\n', refused.stderr)
        self.assertTrue(obsolete.is_file())
        # Publication was asked for by its own flag and runs either way. It
        # cannot be deferred past the question: deciding in one pass and
        # applying in a second makes the first a model of the second, and the
        # two disagree on a game whose stale link an earlier game reclaims.
        self.assertEqual([entry.name for entry in self.plex.iterdir()], ['game.mp4'])

    def test_a_stale_cross_named_link_does_not_block_the_sweep(self):
        self.video('a/tracking_output-1.mp4')
        self.video('b/program_4k_output-1.mp4')
        self.video('b/stitched_output-9.mp4')
        # Left behind by a renamed game: named for b, pointing into a.
        (self.plex / 'b.mp4').symlink_to(self.root / 'a/tracking_output-1.mp4')
        listed = self.run_cli('--symlink-plex', '--plex-dir', str(self.plex))
        # b's 4K is published, so it is not a candidate and must not be listed
        # as one by a run that is publishing it in the same breath.
        self.assertEqual(listed.stdout, '')
        self.assertEqual((self.plex / 'b.mp4').resolve(), self.root / 'b/program_4k_output-1.mp4')
        self.assertEqual((self.plex / 'a.mp4').resolve(), self.root / 'a/tracking_output-1.mp4')

    def test_an_interrupt_partway_through_the_unlinks_is_not_a_traceback(self):
        for generation in range(1, 400):
            self.video(f'game/tracking_output-{generation}.mp4')
        script = Path(__file__).with_name('find_obsolete_mp4s.py')
        with subprocess.Popen(
                [sys.executable, str(script), str(self.root), '--clean', '--quiet', '--force'],
                env=self.environment(), stdin=subprocess.DEVNULL,
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) as running:
            # Interrupt once the unlinks are underway, which is the only window
            # --force ever spends time in.
            removed = ''
            while removed.count('removed ') < 2:
                character = running.stderr.read(1)
                self.assertNotEqual(character, '', f'the sweep ended too soon: {removed!r}')
                removed += character
            running.send_signal(signal.SIGINT)
            self.assertIn('Stopped partway through.', removed + running.stderr.read())
            self.assertEqual(running.wait(), 130)

    def test_force_sweeps_without_rich_but_says_it_drew_no_table(self):
        self.video('game/tracking_output-2.mp4')
        obsolete = self.video('game/tracking_output-1.mp4')
        shadow = self.home / 'no-rich-force'
        shadow.mkdir()
        (shadow / 'rich.py').write_text('raise ImportError("no rich on this box")\n')
        script = Path(__file__).with_name('find_obsolete_mp4s.py')
        # --force waived the confirmation the table informs, so it has nothing
        # left to lose by going without one.
        forced = subprocess.run(
            [sys.executable, str(script), str(self.root), '--clean', '--force'],
            env={**self.environment(), 'PYTHONPATH': str(shadow)},
            input='', check=False, capture_output=True, text=True)
        self.assertEqual(forced.returncode, 0)
        self.assertIn('Skipping the table: no rich on this box', forced.stderr)
        self.assertIn('removed 1 file\n', forced.stderr)
        self.assertFalse(obsolete.exists())

    def test_a_box_without_rich_keeps_everything_but_the_table(self):
        self.video('game/tracking_output-2.mp4')
        obsolete = self.video('game/tracking_output-1.mp4')
        shadow = self.home / 'no-rich'
        shadow.mkdir()
        (shadow / 'rich.py').write_text('raise ImportError("no rich on this box")\n')
        env = {**self.environment(), 'PYTHONPATH': str(shadow)}

        def run(*args, **kwargs):
            script = Path(__file__).with_name('find_obsolete_mp4s.py')
            return subprocess.run([sys.executable, str(script), str(self.root), *args],
                                  env=env, input='', check=False, capture_output=True, text=True,
                                  **kwargs)

        # Only the table needs rich, so everything that draws none still runs.
        self.assertEqual(run().stdout, 'game/tracking_output-1.mp4\n')
        self.assertIn('would remove 1 file\n', run('--dry-run').stderr)
        # Asking to confirm against a table it cannot draw is the one refusal.
        refused = run('--clean')
        self.assertEqual(refused.returncode, 2)
        self.assertIn('--clean needs rich to draw its table', refused.stderr)
        self.assertTrue(obsolete.is_file())
        self.assertIn('removed 1 file\n', run('--clean', '--quiet', '--force').stderr)
        self.assertFalse(obsolete.exists())

    def test_the_canonical_mask_is_what_supersedes_a_versioned_one(self):
        self.video('game/hstream_telemetry-9.db')
        canonical = self.video('game/rink_mask_0.png')
        versioned = self.video('game/rink_mask_0-3.png')
        # It carries no generation and is never retired, which is exactly what
        # makes it the thing the retired ones are replaced by.
        cleaned = self.run_cli('--clean', answers='y\n')
        self.assertEqual(self.table_cells(cleaned.stderr),
                         [['1', 'game/rink_mask_0-3.png', 'game/rink_mask_0.png']])
        self.assertFalse(versioned.exists())
        self.assertTrue(canonical.is_file())

    def test_every_removal_record_begins_a_line_of_its_own(self):
        for generation in (1, 2, 3):
            self.video(f'game/tracking_output-{generation}.mp4')
        # A pipe echoes no Return, so the first record used to land on the end
        # of the last question and vanish from `grep '^removed '`.
        removed = [line for line in self.run_cli('--clean', answers='y\ny\n').stderr.splitlines()
                   if line.startswith('removed ')]
        self.assertEqual(removed, ['removed game/tracking_output-1.mp4',
                                   'removed game/tracking_output-2.mp4',
                                   'removed 2 files'])

    def test_a_byte_that_will_not_decode_stops_the_sweep_safely(self):
        for generation in range(1, 6):
            self.video(f'game/tracking_output-{generation}.mp4')
        script = Path(__file__).with_name('find_obsolete_mp4s.py')
        # input() decodes a whole buffered read at once, so the y before the
        # bad byte goes with it. Nothing is deleted on an answer nobody can
        # read, which is the half that matters.
        stopped = subprocess.run(
            [sys.executable, str(script), str(self.root), '--clean', '--quiet'],
            env=self.environment(), input=b'y\n\xff\ny\n', check=False, capture_output=True)
        self.assertEqual(stopped.returncode, 0)
        self.assertNotIn(b'Traceback', stopped.stderr)
        self.assertIn(b'No answer: leaving the rest in place.', stopped.stderr)
        self.assertIn(b'removed 0 files\n', stopped.stderr)
        self.assertEqual(len(list((self.root / 'game').iterdir())), 5)

    def test_an_interrupted_dry_run_does_not_claim_it_deleted_anything(self):
        for generation in range(1, 4000):
            self.video(f'game/tracking_output-{generation}.mp4')
        script = Path(__file__).with_name('find_obsolete_mp4s.py')
        with subprocess.Popen(
                [sys.executable, str(script), str(self.root), '--dry-run'],
                env=self.environment(), stdin=subprocess.DEVNULL,
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) as running:
            reported = ''
            while reported.count('would remove ') < 2:
                character = running.stderr.read(1)
                self.assertNotEqual(character, '', f'the run ended too soon: {reported[-200:]!r}')
                reported += character
            running.send_signal(signal.SIGINT)
            rest = reported + running.stderr.read()
            self.assertEqual(running.wait(), 130)
        # A dry run unlinks nothing, so it was never partway through anything.
        self.assertNotIn('Stopped partway through.', rest)
        self.assertIn('Stopped.', rest)
        self.assertEqual(len(list((self.root / 'game').iterdir())), 3999)

    def test_a_closed_stdin_stops_the_questions_instead_of_crashing(self):
        for generation in range(1, 5):
            self.video(f'game/tracking_output-{generation}.mp4')
        script = Path(__file__).with_name('find_obsolete_mp4s.py')
        # 0<&- is a closed descriptor, not the empty one /dev/null gives.
        closed = subprocess.run(
            ['/bin/sh', '-c', 'exec 0<&-; exec "$@"', 'sh',
             sys.executable, str(script), str(self.root), '--clean', '--quiet'],
            check=False, capture_output=True, text=True, env=self.environment())
        self.assertEqual(closed.returncode, 0)
        self.assertNotIn('Traceback', closed.stderr)
        self.assertIn('No answer: leaving the rest in place.', closed.stderr)
        # One dead question, not one per file.
        self.assertEqual(closed.stderr.count('[y/N]'), 1)
        self.assertIn('removed 0 files\n', closed.stderr)

    def test_an_unanswered_clean_deletes_nothing(self):
        self.video('game/tracking_output-2.mp4')
        obsolete = self.video('game/tracking_output-1.mp4')
        # stdin is closed, and EOF is not consent.
        self.assertIn('removed 0 files\n', self.run_cli('--clean').stderr)
        self.assertTrue(obsolete.is_file())

    def test_clean_deletes_only_the_files_confirmed_one_by_one(self):
        self.video('game/stitched_output-2.mp4')
        declined = self.video('game/stitched_output-1.mp4')
        self.video('game/tracking_output-2.mp4')
        approved = self.video('game/tracking_output-1.mp4')
        sidecar = self.video('game/tracking_output-1.mp4.hstream-archive.json')
        cleaned = self.run_cli('--clean', answers='n\ny\n')
        self.assertIn('Delete game/stitched_output-1.mp4? [y/N]', cleaned.stderr)
        # One answer takes the export and the origin that cannot outlive it.
        self.assertIn('Delete game/tracking_output-1.mp4 and '
                      'game/tracking_output-1.mp4.hstream-archive.json? [y/N]', cleaned.stderr)
        self.assertIn('removed 2 files\n', cleaned.stderr)
        self.assertTrue(declined.is_file())
        self.assertFalse(approved.exists() or sidecar.exists())

    def test_all_takes_one_answer_for_the_whole_sweep(self):
        kept = self.video('game/tracking_output-2.mp4')
        self.video('game/tracking_output-1.mp4')
        self.video('game/tracking_output-1.mp4.hstream-archive.json')
        refused = self.run_cli('--clean', '--all', answers='n\n')
        self.assertIn('Delete all 2 files?', refused.stderr)
        self.assertIn('removed 0 files\n', refused.stderr)
        swept = self.run_cli('--clean', '--all', answers='y\n')
        self.assertIn('removed 2 files\n', swept.stderr)
        self.assertEqual([path.name for path in (self.root / 'game').iterdir()], [kept.name])

    def test_quiet_withholds_the_table_but_not_the_question(self):
        self.video('game/tracking_output-2.mp4')
        obsolete = self.video('game/tracking_output-1.mp4')
        cleaned = self.run_cli('--clean', '--quiet', answers='y\n')
        self.assertNotIn('Obsolete files to delete', cleaned.stderr)
        self.assertIn('Delete game/tracking_output-1.mp4? [y/N]', cleaned.stderr)
        self.assertFalse(obsolete.exists())
        self.video('game/tracking_output-3.mp4')
        forced = self.run_cli('--clean', '-q', '--force')
        self.assertNotIn('Obsolete files to delete', forced.stderr)
        self.assertIn('removed game/tracking_output-2.mp4\n', forced.stderr)

    def test_force_prints_the_table_without_asking(self):
        self.video('game/tracking_output-2.mp4')
        obsolete = self.video('game/tracking_output-1.mp4')
        forced = self.run_cli('--clean', '--force')
        self.assertIn('Obsolete files to delete', forced.stderr)
        self.assertNotIn('[y/N]', forced.stderr)
        self.assertFalse(obsolete.exists())

    def test_an_interrupted_confirmation_deletes_nothing(self):
        kept = self.video('game/tracking_output-2.mp4')
        obsolete = self.video('game/tracking_output-1.mp4')
        script = Path(__file__).with_name('find_obsolete_mp4s.py')
        # Nothing is ever written to stdin, so the sweep waits at the prompt.
        with subprocess.Popen(
                [sys.executable, str(script), str(self.root), '--clean', '--quiet'],
                env=self.environment(),
                stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                text=True) as running:
            # Read up to the question before interrupting, rather than race it.
            asked = ''
            while '[y/N]' not in asked:
                character = running.stderr.read(1)
                self.assertNotEqual(character, '', f'the sweep ended without asking: {asked!r}')
                asked += character
            running.send_signal(signal.SIGINT)
            self.assertIn('Stopped before deleting anything.', asked + running.stderr.read())
            self.assertEqual(running.wait(), 130)
        self.assertTrue(obsolete.is_file() and kept.is_file())

    def test_the_confirmation_flags_only_apply_to_clean(self):
        for flag in ('--all', '--force', '--quiet'):
            failed = self.run_cli(flag, check=False)
            self.assertEqual(failed.returncode, 2)
            self.assertIn(f'{flag} only applies to --clean', failed.stderr)
        # A dry run only reports, so it never reaches a prompt to skip either.
        self.assertEqual(self.run_cli('--dry-run', '--force', check=False).returncode, 2)
        # One answer or none: --all has nothing left to collapse under --force.
        refused = self.run_cli('--clean', '--all', '--force', check=False)
        self.assertEqual(refused.returncode, 2)
        self.assertIn('not allowed with argument', refused.stderr)

    def test_a_mistyped_root_is_an_error_not_an_empty_sweep(self):
        self.root = self.home / 'Vidoes'
        failed = self.run_cli('--clean', check=False)
        self.assertEqual(failed.returncode, 2)
        self.assertIn('not a directory', failed.stderr)


if __name__ == '__main__':
    unittest.main()
