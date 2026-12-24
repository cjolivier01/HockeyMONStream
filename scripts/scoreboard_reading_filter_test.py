"""Replay recorded reads through the reading filter and check each of its rules on a few reads.

src/libs/scoreboard/ReadingFilterTest.cpp holds the same cases for the native filter.
"""

import json
import unittest
from pathlib import Path

from scoreboard_reading_filter import ReadingFilter

VECTORS = Path(__file__).absolute().parent.parent / "src/libs/scoreboard/testdata/reading_filter"
# The recorded sequences, by name: a file that is missing fails the test.
VECTOR_NAMES = [
    "camera-shake.json",
    "dead-segments-carried.json",
    "dead-segments-first-sight.json",
    "dead-segments-running.json",
    "period-end.json",
    "tenths-begin.json",
    "tenths-eights.json",
    "tenths-late-reads.json",
    "tenths-restart-high.json",
    "tenths-restart.json",
    "tenths-running.json",
    "tenths-set-back.json",
    "tenths-shake.json",
    "tenths-stop.json",
    "two-penalties.json",
    "whole-seconds-shake.json",
    "whole-seconds-slow-change.json",
    "whole-seconds.json",
]
MS = 1_000_000
TENTH = 100 * MS
INT64_MAX = 2**63 - 1
INT64_MIN = -(2**63)


class One:
    """A filter with one field, taking times in milliseconds plus nanoseconds after origin."""

    def __init__(self, clock, origin=0):
        self.name = "game_clock" if clock else "home_score"
        self.origin = origin
        self.filter = ReadingFilter({self.name: clock})

    def at(self, ms, ns=0):
        return self.origin + ms * MS + ns

    def read(self, ms, text, ns=0):
        """A read that is not registered, as every read of a layout that does not register."""
        self.filter.push(self.at(ms, ns), {self.name: text}, (0, 0), False)

    def registered(self, ms, text, offset, ns=0):
        """A read that found the game clock's lamps at this offset."""
        self.filter.push(self.at(ms, ns), {self.name: text}, offset, True)

    def miss(self, ms, ns=0):
        """A read that gave no value."""
        self.filter.push(self.at(ms, ns), {}, (0, 0), False)

    def between(self, ms, texts, ns=0):
        """A read that leaves the field between these texts."""
        self.filter.push(self.at(ms, ns), {self.name: tuple(texts)}, (0, 0), False)

    def reads(self, *reads):
        """Reads as (ms, text) or (ms, text, ns). A text of None is a miss."""
        for ms, text, *ns in reads:
            if text is None:
                self.miss(ms, *ns)
            else:
                self.read(ms, text, *ns)
        return self

    def shown(self, ms, ns=0):
        return self.filter.publish(self.at(ms, ns))[self.name]


def clock(*reads, origin=0):
    return One(True, origin).reads(*reads)


def number(*reads):
    return One(False).reads(*reads)


def tenths(zero_ms, ms):
    """What a clock that reaches 0.0 at zero_ms shows at ms, in tenths."""
    n = (zero_ms * MS - 1 - ms * MS) // TENTH
    return f"{n // 10}.{n % 10}"


def standing(text, last_ms):
    """14 reads of one value, 16 ms apart up to last_ms: there the clock is found stopped."""
    return tuple((last_ms - 16 * (13 - i), text) for i in range(14))


# 10.0, 9.9 and 9.8 each last read where a clock that reaches 0.0 at 10,000 ms leaves them, and a first
# read of 9.7. The line runs 8 ms behind those reads: it shows 9.7 until 308 ms and 9.6 until 408 ms.
RUNNING = ((0, "10.0"), (100, "9.9"), (200, "9.8"), (210, "9.7"))
# 1:00 confirmed, then 59.9. The line starts from the last read of 1:00 and shows 59.9 until 208 ms.
FROM_A_MINUTE = ((0, "1:00"), (100, "1:00"), (150, "59.9"))


class ReadingFilterTest(unittest.TestCase):
    def test_recorded_reads(self):
        paths = sorted(VECTORS.glob("*.json"))
        self.assertEqual([path.name for path in paths], VECTOR_NAMES, VECTORS)
        for path in paths:
            document = json.loads(path.read_text())
            self.assertEqual(
                document["columns"], ["time_ns", "raw", "offset", "registered", "read", "published"], path.name
            )
            names = document["fields"]
            f = ReadingFilter(dict(zip(names, document["clock"], strict=True)))
            self.assertTrue(document["frames"], path.name)
            for time, raw, offset, registered, read, published in document["frames"]:
                with self.subTest(vector=path.name, time=time):
                    self.assertEqual(f.wants(time), bool(read))
                    if read:
                        f.push(time, dict(zip(names, raw, strict=True)), offset, bool(registered))
                    self.assertEqual(f.publish(time), dict(zip(names, published, strict=True)))

    def test_first_read_is_published_as_read(self):
        f = ReadingFilter({"home_score": False, "period": False, "game_clock": True})
        f.push(5000 * MS, {"home_score": "3", "game_clock": "12:34"}, (0, 0), False)
        self.assertEqual(f.publish(5000 * MS), {"home_score": "3", "period": None, "game_clock": "12:34"})
        # Only the first read. The period it did not give waits for an equal read like any later value.
        f.push(5100 * MS, {"home_score": "3", "period": "2", "game_clock": "12:34"}, (0, 0), False)
        self.assertIsNone(f.publish(5100 * MS)["period"])
        f.push(5200 * MS, {"home_score": "3", "period": "2", "game_clock": "12:34"}, (0, 0), False)
        self.assertEqual(f.publish(5200 * MS)["period"], "2")

        # For 260 ms, a number as long as a clock, also in tenths and wherever the board is.
        for is_clock, text in ((False, "3"), (True, "12:34"), (True, "19.8")):
            field = One(is_clock)
            field.registered(0, text, (9, -9))
            self.assertEqual(field.shown(0), text)
            self.assertEqual(field.shown(260), text)
            self.assertIsNone(field.shown(260, 1), text)

    def test_ghost_between_two_values_is_never_published(self):
        # 7 changing to 6 shows 8 for a few frames.
        for is_clock, reads, expected in (
            (True, ("15:57", "15:57", "15:58", "15:56", "15:56"), ["15:57", "15:57", "15:57", "15:56", "15:56"]),
            (False, ("2", "2", "8", "3", "3"), ["2", "2", "2", "2", "3"]),
        ):
            field = One(is_clock)
            shown = []
            for i, text in enumerate(reads):
                field.read(100 * i, text)
                shown.append(field.shown(100 * i))
            self.assertEqual(shown, expected)

    def test_number_is_confirmed_by_an_equal_read_95_to_260_ms_earlier(self):
        for gap_ns, confirmed in ((95 * MS - 1, False), (95 * MS, True), (260 * MS, True), (260 * MS + 1, False)):
            score = One(False)
            score.miss(0)
            score.read(1000, "6")
            score.read(1000, "6", gap_ns)
            self.assertEqual(score.shown(1000, gap_ns), "6" if confirmed else None, gap_ns)

        # By any read in that window, not only the one before.
        self.assertEqual(number((0, "5"), (100, "6"), (200, "7"), (300, "6")).shown(300), "6")

    def test_number_is_published_1000_ms_after_its_newest_confirmation(self):
        score = number((0, "5"), (100, "6"), (200, "6"))
        self.assertEqual(score.shown(1200), "6")
        self.assertIsNone(score.shown(1200, 1))
        score.read(300, "6")
        self.assertEqual(score.shown(1300), "6")
        self.assertIsNone(score.shown(1300, 1))

    def test_whole_seconds_are_confirmed_by_the_same_value_or_one_second_more(self):
        for is_clock, first, second, expected in (
            (True, "15:57", "15:56", "15:56"),
            (True, "15:57", "15:55", "15:57"),
            (True, "15:57", "15:58", "15:57"),
            (True, "16:00", "15:59", "15:59"),
            (False, "7", "6", "7"),
        ):
            field = One(is_clock)
            field.read(0, first)
            field.read(100, second)
            self.assertEqual(field.shown(100), expected, (first, second))

        # By a read 95 to 460 ms earlier: a digit can take two reads to change.
        for gap_ns, confirmed in ((95 * MS - 1, False), (95 * MS, True), (460 * MS, True), (460 * MS + 1, False)):
            for first in ("15:57", "15:56"):
                field = One(True)
                field.miss(0)
                field.read(1000, first)
                field.read(1000, "15:56", gap_ns)
                self.assertEqual(field.shown(1000, gap_ns), "15:56" if confirmed else None, (gap_ns, first))

        # 6.0 is ten tenths above 0:05 and is not the second before it.
        self.assertEqual(clock((0, "0:09"), (100, "6.0"), (200, "0:05")).shown(200), "0:09")
        # The same time in another text is another value: 01:00 does not confirm 1:00.
        self.assertEqual(clock((0, "12:34"), (100, "01:00"), (200, "1:00")).shown(200), "12:34")

        # Published for 260 ms after its newest confirmation.
        field = clock((0, "12:34"), (100, "12:34"))
        self.assertEqual(field.shown(360), "12:34")
        self.assertIsNone(field.shown(360, 1))
        field.read(200, "12:33")
        self.assertEqual(field.shown(460), "12:33")
        self.assertIsNone(field.shown(460, 1))

    def test_read_of_a_moving_board_counts_only_for_what_it_repeats(self):
        # The value the field's reads confirmed: the read at 200 ms confirms it anew.
        score = One(False)
        score.registered(0, "6", (0, 0))
        score.registered(100, "6", (0, 0))
        score.registered(200, "6", (5, 0))
        self.assertEqual(score.shown(1200), "6")
        self.assertIsNone(score.shown(1200, 1))

        # On a clock in whole seconds the second after it too, and no other value.
        for text, at_200, at_460 in (
            ("12:34", "12:34", "12:34"),
            ("12:33", "12:33", "12:33"),
            ("12:32", "12:34", None),
            ("12:35", "12:34", None),
        ):
            field = One(True)
            field.registered(0, "12:34", (0, 0))
            field.registered(100, "12:34", (0, 0))
            field.registered(200, text, (5, 0))
            self.assertEqual(field.shown(200), at_200, text)
            self.assertEqual(field.shown(460), at_460, text)
            # The board has stopped by 300 ms. A read there needs the one at 200 ms to confirm it.
            field.registered(300, text, (5, 0))
            self.assertEqual(field.shown(300), at_200, text)
        # A number has no value after it.
        score = One(False)
        score.registered(0, "6", (0, 0))
        score.registered(100, "6", (0, 0))
        score.registered(200, "5", (5, 0))
        score.registered(300, "5", (5, 0))
        self.assertEqual(score.shown(300), "6")

        # Only a value two reads confirmed: the first read after a reset is published, and not confirmed.
        score = One(False)
        score.registered(0, "6", (0, 0))
        score.registered(100, "6", (5, 0))
        self.assertEqual(score.shown(260), "6")
        self.assertIsNone(score.shown(260, 1))

        # Confirmed at most 460 ms before. The board keeps moving, read without a value, until 500 ms. The
        # read at 660 ms is of a board that has stopped, and needs the one at 560 ms to confirm it.
        for ns, expected in ((0, "6"), (1, None)):
            score = One(False)
            score.registered(0, "6", (0, 0))
            score.registered(100, "6", (0, 0))
            for ms, offset in ((200, (5, 0)), (300, (0, 0)), (400, (5, 0)), (500, (0, 0))):
                score.registered(ms, None, offset)
            score.registered(560, "6", (5, 0), ns)
            score.registered(660, "6", (5, 0), ns)
            self.assertEqual(score.shown(1500, ns), expected, ns)

        # Never tenths. 59.0 right after a confirmed 0:59 starts the tenths when the board is still.
        for offset, expected in (((0, 0), "59.0"), ((5, 0), "0:59")):
            field = One(True)
            field.registered(0, "0:59", (0, 0))
            field.registered(100, "0:59", (0, 0))
            field.registered(105, "59.0", offset)
            self.assertEqual(field.shown(105), expected, offset)
        # Nor against a clock held in tenths: 0:36 is 36.0, and two reads of it would end the tenths.
        for offset, expected in (((0, 0), "0:36"), ((5, 0), "36.0")):
            field = One(True)
            for ms, text in standing("36.0", 300):
                field.registered(ms, text, (0, 0))
            field.registered(400, "0:36", (0, 0))
            field.registered(500, "0:36", offset)
            self.assertEqual(field.shown(500), expected, offset)

        # A read that did not find the clock's lamps says nothing about a moving board and repeats nothing.
        score = One(False)
        score.registered(0, "6", (5, 0))
        score.registered(100, "6", (5, 0))
        score.read(200, "6")
        self.assertEqual(score.shown(1100), "6")
        self.assertIsNone(score.shown(1100, 1))

        # Everything else such a read shows counts for nothing.
        for offset, kept in (
            ((4, 0), False),
            ((3, 0), True),
            ((0, 4), False),
            ((0, -4), False),
            ((-4, 0), False),
            ((3, -3), True),
            ((-3, 3), True),
        ):
            score = One(False)
            score.registered(0, "5", (0, 0))
            score.registered(100, "6", (0, 0))
            score.registered(200, "6", offset)
            self.assertEqual(score.shown(200), "6" if kept else "5", offset)

        # Against every registered read of the last 120 ms: 4 pixels from the one at 0 ms, 2 from the one
        # before.
        for ns, expected in ((0, "6"), (1, "7")):
            score = One(False)
            score.registered(0, "6", (0, 0))
            score.registered(25, "7", (2, 0))
            score.registered(120, "7", (4, 0), ns)
            self.assertEqual(score.shown(120, ns), expected, ns)
        # The newest of them too: at 50 ms the board is back where the read at 0 ms found it, and 4 pixels
        # from where the read at 25 ms did. Neither read of 6 before the one at 150 ms counts.
        score = One(False)
        for ms, text, offset in ((0, "5", (0, 0)), (25, "6", (4, 0)), (50, "6", (0, 0)), (150, "6", (0, 0))):
            score.registered(ms, text, offset)
        self.assertEqual(score.shown(150), "5")

        # With none in the last 120 ms, against the registered read before it, and no older one: the board
        # moved to (9, 9) by 100 ms and the read at 250 ms finds it there still.
        score = One(False)
        for ms, text, offset in ((0, "5", (0, 0)), (100, "6", (9, 9)), (250, "6", (9, 9)), (350, "6", (9, 9))):
            score.registered(ms, text, offset)
        self.assertEqual(score.shown(350), "6")
        # If that read is at most 260 ms old.
        for ns, expected in ((0, "5"), (1, "6")):
            score = One(False)
            score.registered(0, "5", (0, 0))
            score.registered(100, "5", (0, 0))
            score.registered(360, "6", (9, 9), ns)
            score.registered(460, "6", (9, 9), ns)
            self.assertEqual(score.shown(460, ns), expected, ns)

        # The next read is compared with the discarded one: the board has stopped where it is now.
        score = One(False)
        score.registered(0, "5", (0, 0))
        for ms, expected in ((100, "5"), (200, "5"), (300, "6")):
            score.registered(ms, "6", (5, 0))
            self.assertEqual(score.shown(ms), expected, ms)

    def test_read_with_alternatives_counts_only_for_what_it_repeats(self):
        # A penalty clock whose last digit shows 1 and 7 alike: 1:58 is confirmed, and the read after it is
        # 1:51 or 1:57. It counts for 1:57, the second after 1:58, and the reads after that for the 1:57
        # they repeat.
        field = clock((0, "1:58"), (100, "1:58"))
        field.between(200, ("1:51", "1:57"))
        self.assertEqual(field.shown(200), "1:57")
        # The clock stands at 1:57 for a minute: every read repeats it, and it stays published.
        for ms in range(300, 60300, 100):
            field.between(ms, ("1:51", "1:57"))
            self.assertEqual(field.shown(ms), "1:57", ms)
        self.assertEqual(field.shown(60460), "1:57")
        self.assertIsNone(field.shown(60460, 1))
        # The plain 1:56 follows the 1:57 those reads counted for.
        field.read(60300, "1:56")
        self.assertEqual(field.shown(60300), "1:56")
        # The same texts in another order, one of them twice, and as a list are the same alternatives.
        for texts in (("1:57", "1:51"), ("1:51", "1:57", "1:57"), ["1:51", "1:57"]):
            field = clock((0, "1:58"), (100, "1:58"))
            field.filter.push(field.at(200), {field.name: texts}, (0, 0), False)
            self.assertEqual(field.shown(200), "1:57", texts)

        # Which alternative a read counts for, after 1:58 was confirmed at 100 ms, and what is published
        # 261 ms after that confirmation.
        for texts, at_200, at_361 in (
            # The confirmed value itself.
            (("1:52", "1:58"), "1:58", "1:58"),
            # None repeats: the read counts for nothing, and 1:58 runs out 260 ms after its confirmation.
            (("1:51", "1:56"), "1:58", None),
            (("1:59", "2:58"), "1:58", None),
            # More than one repeats, the value and the second after it: nothing says which.
            (("1:57", "1:58"), "1:58", None),
            (("1:51", "1:57", "1:58"), "1:58", None),
            # No texts at all.
            ((), "1:58", None),
            # One text that repeats is a read of it, and one that does not counts for nothing.
            (("1:57",), "1:57", "1:57"),
            (("1:51",), "1:58", None),
        ):
            field = clock((0, "1:58"), (100, "1:58"))
            field.between(200, texts)
            self.assertEqual(field.shown(200), at_200, texts)
            self.assertEqual(field.shown(361), at_361, texts)

        # A read that counts for nothing is a read without a value: the 1:51 a later plain read gives is not
        # confirmed by the reads before it that were left between 1:51 and 1:57.
        field = One(True)
        for ms in (0, 100, 200):
            field.between(ms, ("1:51", "1:57"))
        field.read(300, "1:51")
        self.assertIsNone(field.shown(300))
        field.read(400, "1:51")
        self.assertEqual(field.shown(400), "1:51")

        # It starts nothing: not as the first read after a reset, which a plain read would be published as,
        # and not however often it repeats itself.
        field = One(True)
        for ms in range(0, 2100, 100):
            field.between(ms, ("1:51", "1:57"))
            self.assertIsNone(field.shown(ms), ms)
        # The value a first read published was not confirmed, and alternatives do not repeat it.
        first = clock((0, "1:57"))
        first.between(100, ("1:51", "1:57"))
        self.assertEqual(first.shown(260), "1:57")
        self.assertIsNone(first.shown(260, 1))

        # The value was confirmed at most 460 ms before.
        for ns, expected in ((0, "1:57"), (1, None)):
            field = clock((0, "1:58"), (100, "1:58"))
            field.between(560, ("1:51", "1:57"), ns)
            self.assertEqual(field.shown(560, ns), expected, ns)

        # A lone text that does not repeat counts for nothing however often it comes: two plain reads of
        # 1:51 would confirm each other.
        field = clock((0, "1:58"), (100, "1:58"))
        field.between(200, ("1:51",))
        field.between(300, ("1:51",))
        self.assertEqual(field.shown(300), "1:58")
        self.assertIsNone(field.shown(361))

        # A number takes nothing from alternatives, the number its reads confirmed neither. After player 5,
        # the 85 of a tens digit without its middle bar reads 5 or 85: the 5 runs out a second after its
        # last plain read, however long the 85 stands.
        player = number((0, "5"), (100, "5"))
        for ms in range(200, 3100, 100):
            player.between(ms, ("5", "85"))
        self.assertEqual(player.shown(1100), "5")
        self.assertIsNone(player.shown(1100, 1))
        self.assertIsNone(player.shown(3000))
        other = number((0, "7"), (100, "7"))
        other.between(200, ("6", "8"))
        self.assertEqual(other.shown(1100), "7")
        self.assertIsNone(other.shown(1100, 1))

        # A clock's alternative with more digits than the confirmed text repeats nothing: its first digit
        # was unlit and has lit as a numeral that shows like 0. 85:23 after 5:23 reads 05:23 or 85:23, and
        # 05:22 or 85:22 a second later.
        field = clock((0, "5:23"), (100, "5:23"))
        for ms in range(200, 1200, 100):
            field.between(ms, ("05:23", "85:23"))
        self.assertEqual(field.shown(360), "5:23")
        self.assertIsNone(field.shown(361))
        moved_on = clock((0, "5:23"), (100, "5:23"))
        moved_on.between(200, ("05:22", "85:22"))
        self.assertIsNone(moved_on.shown(361))
        # With as many digits or fewer it repeats: 10:00, then 9:59 or 9:53 with the first digit unlit.
        fewer = clock((0, "10:00"), (100, "10:00"))
        fewer.between(200, ("9:53", "9:59"))
        self.assertEqual(fewer.shown(200), "9:59")

        # Never in tenths: a clock that stands at 35.1 is not kept by reads left between 35.1 and 35.7, and
        # they end its run of equal reads like reads without a value.
        field = clock(*standing("35.1", 300))
        self.assertEqual(field.shown(300), "35.1")
        for ms in (316, 332, 348):
            field.between(ms, ("35.1", "35.7"))
        self.assertEqual(field.shown(800), "35.1")
        self.assertIsNone(field.shown(801))
        broken = clock(*((15 * i, "36.0") for i in range(7)))
        broken.between(100, ("36.0", "36.6"))
        broken.reads(*((110 + 15 * i, "36.0") for i in range(7)))
        self.assertIsNone(broken.shown(300))
        # Nor against a clock held in tenths: 0:31 or 0:37 after a standing 37.0 counts for nothing.
        field = clock(*standing("37.0", 300))
        field.between(400, ("0:31", "0:37"))
        field.between(500, ("0:31", "0:37"))
        self.assertEqual(field.shown(500), "37.0")

        # A read of a moving board with alternatives counts for the one it repeats when it found the lamps,
        # like a plain read of that value, and for nothing when it did not find them while the board is
        # elsewhere.
        name = "home_penalty_1_clock"
        moving = ReadingFilter({name: True})
        moving.push(0, {name: "1:58"}, (0, 0), True)
        moving.push(100 * MS, {name: "1:58"}, (0, 0), True)
        moving.push(200 * MS, {name: ("1:51", "1:57")}, (5, 0), True)
        self.assertEqual(moving.publish(200 * MS)[name], "1:57")
        elsewhere = ReadingFilter({name: True})
        elsewhere.push(0, {name: "1:58"}, (9, 0), True)
        elsewhere.push(100 * MS, {name: "1:58"}, (9, 0), True)
        elsewhere.push(200 * MS, {name: ("1:51", "1:57")}, (0, 0), False)
        self.assertEqual(elsewhere.publish(200 * MS)[name], "1:58")
        self.assertIsNone(elsewhere.publish(361 * MS)[name])

        # Each field by its own alternatives, and a name the filter does not have is ignored.
        f = ReadingFilter({"home_penalty_1_clock": True, "away_penalty_1_clock": True})
        first = {"home_penalty_1_clock": "1:58", "away_penalty_1_clock": "0:42"}
        f.push(0, first, (0, 0), False)
        f.push(100 * MS, first, (0, 0), False)
        between = {"home_penalty_1_clock": ("1:51", "1:57"), "away_penalty_1_clock": ("0:41", "0:47")}
        f.push(200 * MS, {**between, "period": ("1", "7")}, (0, 0), False)
        self.assertEqual(f.publish(200 * MS), {"home_penalty_1_clock": "1:57", "away_penalty_1_clock": "0:41"})

    def test_unregistered_read_is_discarded_when_the_board_is_elsewhere(self):
        # Never registered: every read counts, whatever offset comes with it.
        f = ReadingFilter({"home_score": False})
        for ms, text, offset in ((0, "5", (9, 9)), (100, "6", (0, 0)), (200, "6", (-9, 4))):
            f.push(ms * MS, {"home_score": text}, offset, False)
        self.assertEqual(f.publish(200 * MS)["home_score"], "6")
        # Nor does that offset say where the read was taken: 9 pixels from the layout's own position, the
        # board is elsewhere for a read that is not registered, whatever offset comes with it.
        f = ReadingFilter({"home_score": False})
        f.push(0, {"home_score": "5"}, (9, 0), True)
        for ms in (100, 200):
            f.push(ms * MS, {"home_score": "6"}, (9, 0), False)
        self.assertEqual(f.publish(200 * MS)["home_score"], "5")

        # Registered within 3 pixels of the layout's own position, or further.
        for offset, kept in (((3, 0), True), ((4, 0), False), ((0, -4), False), ((-3, 3), True), ((-4, 0), False)):
            score = One(False)
            score.registered(0, "5", offset)
            score.read(100, "6")
            score.read(200, "6")
            self.assertEqual(score.shown(200), "6" if kept else "5", offset)

        # By the newest registered read, however old, until a newer one puts the board near its place.
        score = One(False)
        score.registered(0, "5", (9, 0))
        score.read(5000, "6")
        score.read(5100, "6")
        self.assertIsNone(score.shown(5100))
        score.registered(5200, "6", (1, 0))
        score.read(5300, "6")
        self.assertEqual(score.shown(5300), "6")

        # A registered read that is discarded still says where the board is.
        score = One(False)
        score.registered(0, "5", (0, 0))
        score.registered(100, "6", (9, 0))
        score.read(200, "6")
        score.read(300, "6")
        self.assertIsNone(score.shown(300))

        # A read that is not registered says nothing about where the board is: the registered reads either
        # side of it are compared with each other.
        score = One(False)
        score.registered(0, "5", (9, 0))
        score.read(100, "6")
        score.registered(200, "6", (9, 0))
        score.registered(300, "6", (9, 0))
        self.assertEqual(score.shown(300), "6")

        # A discarded read counts as a read without a value: 14 reads of a standing clock with one between
        # them are not 14 in a row.
        for between, expected in ((False, "36.0"), (True, None)):
            field = One(True)
            field.registered(0, "36.0", (9, 0))
            for i in range(1, 14):
                if between and i == 7:
                    field.read(16 * i - 8, "36.0")
                field.registered(16 * i, "36.0", (9, 0))
            self.assertEqual(field.shown(300), expected, between)

    def test_tenths_run_once_three_values_agree(self):
        field = One(True)
        for ms in range(10, 800, 20):
            field.read(ms, tenths(20000, ms))
            # The first read stands for 260 ms. The fourth value shows where three ran out.
            expected = "19.9" if ms <= 270 else None if ms < 310 else tenths(20000, ms)
            self.assertEqual(field.shown(ms), expected, ms)
        # Between reads the line counts on.
        self.assertEqual(field.shown(897), "19.1")
        self.assertEqual(field.shown(898), "19.1")
        self.assertEqual(field.shown(898, 1), "19.0")

        # Two values are not enough.
        self.assertIsNone(clock((0, "10.0"), (100, "9.9"), (200, "9.8")).shown(300))
        self.assertEqual(clock((0, "10.0"), (100, "9.9"), (200, "9.8"), (300, "9.7")).shown(300), "9.7")

        # Different values: two spells of 10.0 and one of 9.9 that ran out within 40 ms are two.
        self.assertIsNone(
            clock((0, "10.0"), (10, "10.5"), (20, "10.0"), (100, "9.9"), (120, "9.9"), (200, "9.8")).shown(300)
        )

        # Nor are more than three too many: the minute read between them only ends the first line.
        again = clock(*RUNNING[:3], (300, "9.7"), (310, "9.6"), (320, "0:09"), (420, "0:09"), (430, "9.5"))
        self.assertEqual(again.shown(430), "9.5")

        # Within 40 ms, and the clock runs through the latest of them, 8 ms on.
        for ns, expected in ((0, "9.7"), (1, None)):
            field = clock((0, "10.0"), (120, "9.9"), (240, "9.8", ns), (300, "9.7"))
            self.assertEqual(field.shown(300), expected, ns)
        field = clock((0, "10.0"), (120, "9.9"), (240, "9.8"), (300, "9.7"))
        self.assertEqual(field.shown(348), "9.7")
        self.assertEqual(field.shown(348, 1), "9.6")

        # From the reads of the last 700 ms.
        for ns, expected in ((0, "9.3"), (1, None)):
            field = clock((0, "10.0"), (100, "9.9"), (200, "9.8"), (700, "9.3", ns))
            self.assertEqual(field.shown(700, ns), expected, ns)

    def test_spell_ends_at_its_last_read(self):
        # The last read of 10.0, not the first, agrees with 9.9 and 9.8.
        self.assertEqual(clock((0, "10.0"), (41, "10.0"), (141, "9.9"), (241, "9.8"), (300, "9.7")).shown(300), "9.7")
        # A read without a value does not end a spell: 10.0 ran out at 80 ms, where nothing agrees.
        late = ((80, "10.0"), (100, "9.9"), (200, "9.8"), (300, "9.7"))
        self.assertIsNone(clock((0, "10.0"), *late).shown(300))
        self.assertIsNone(clock((0, "10.0"), (20, None), *late).shown(300))
        # Another value does: the spell that ended at 0 ms agrees.
        self.assertEqual(clock((0, "10.0"), (20, "10.5"), *late).shown(300), "9.7")
        # A value that is being read has not run out.
        self.assertIsNone(clock((0, "10.0"), (100, "9.9"), (200, "9.8"), (300, "10.0")).shown(300))

    def test_late_end_is_left_out(self):
        # Ghosts of 10.0, 9.9 and 9.8 agree on a line that reaches 0.0 at 10,250 ms. 9.7 and 9.6 were read
        # before that line reaches them.
        ghosts = ((250, "10.0"), (310, "9.7"), (350, "9.9"), (410, "9.6"), (450, "9.8"), (510, "9.5"))
        self.assertIsNone(clock((0, None), *ghosts).shown(510))
        # Reads of one other value below the line leave it in.
        ghosts = ((250, "10.0"), (310, "9.7"), (350, "9.9"), (410, "9.7"), (450, "9.8"), (510, "9.7"))
        self.assertEqual(clock((0, None), *ghosts).shown(510), "9.7")
        # A value's own earlier reads are not below its line. 35.9 and 35.8 were read before the clock was set
        # to 36.0 and stood, and each ran out again after it started: the two agree on a line 92 ms earlier.
        before = ((0, "35.9"), (10, "35.8"))
        field = clock(*before, *standing("36.0", 308), (316, "35.9"), (330, "35.8"), (416, "35.8"), (420, "35.7"))
        self.assertEqual(field.shown(430), "35.7")
        # Below the line taken 25 ms later: 9.7 until 433 ms.
        for ns, expected in ((0, None), (1, "9.7")):
            field = clock((0, None), (250, "10.0"), (350, "9.9"), (433, "9.7", ns), (450, "9.8"), (500, "9.6"))
            self.assertEqual(field.shown(500), expected, ns)

    def test_earliest_of_equal_sets_is_the_line(self):
        # 10.0, 9.9 and 9.8 ran out within 40 ms, and so did 9.9, 9.8 and 9.7, 30 ms later.
        field = clock((0, "10.0"), (100, "9.9"), (130, "9.9"), (200, "9.8"), (240, "9.8"), (300, "9.7"), (370, "9.7"))
        field.read(380, "9.6")
        self.assertEqual(field.shown(448), "9.6")
        self.assertEqual(field.shown(448, 1), "9.5")
        # A set of more values is not an equal one. 10.0, 9.9 and 9.8 ran out within 20 ms, and 9.9, 9.8, 9.7
        # and 9.6 within 40 ms, 30 ms later: the four are the line.
        field = clock((0, "10.0"), (110, "9.9"), (220, "9.8"), (345, "9.7"), (450, "9.6"))
        self.assertEqual(field.shown(528, 1), "9.4")
        field.read(460, "9.5")
        self.assertEqual(field.shown(558), "9.5")
        self.assertEqual(field.shown(558, 1), "9.4")

    def test_line_up_to_25_ms_earlier_keeps_the_one_in_use(self):
        # 59.9 and 59.8 ran out 25 ms before the line from 1:00 says, or 1 ns more.
        for ns, expected in ((0, "59.8"), (-1, "59.7")):
            field = clock(*FROM_A_MINUTE, (175, "59.9", ns), (275, "59.8", ns), (300, "59.7"))
            self.assertEqual(field.shown(305), expected, ns)

    def test_two_values_replace_a_line_started_from_one_only_when_earlier(self):
        # Two values on a line 60 ms later.
        field = clock(*FROM_A_MINUTE, (260, "59.9"), (360, "59.8"), (400, "59.7"))
        self.assertEqual(field.shown(410), "59.6")
        # A line that two values agreed on is not replaced by two others, whether it was taken up or kept.
        for ns in (-1, 0):
            field = clock(*FROM_A_MINUTE, (175, "59.9", ns), (275, "59.8", ns), (300, "59.7"), (400, "59.6"))
            field.read(410, "59.5")
            self.assertEqual(field.shown(420), "59.6", ns)
        # Two values that agree on exactly its end leave it a line started from one: 59.7 and 59.6, which
        # ran out 50 ms sooner, replace it.
        field = clock(*FROM_A_MINUTE, (200, "59.9"), (300, "59.8"), (350, "59.7"), (450, "59.6"))
        self.assertEqual(field.shown(460), "59.6")
        field.read(460, "59.5")
        self.assertEqual(field.shown(460), "59.5")
        # A line that three values started is not one started from one: 9.6 and 9.4 agree on an earlier
        # line and do not replace it.
        field = clock((0, None), (150, "9.9"), (210, "9.8"), (310, "9.7"), (330, "9.6"), (530, "9.4"))
        self.assertEqual(field.shown(530), "9.5")

    def test_three_values_replace_the_line_in_use(self):
        # Ghosts put the line 60 ms late. 9.7, 9.6 and 9.5 run out earlier.
        field = clock((60, "10.0"), (160, "9.9"), (260, "9.8"), (270, "9.7"))
        self.assertEqual(field.shown(270), "9.7")
        field.reads((300, "9.7"), (400, "9.6"), (500, "9.5"))
        self.assertEqual(field.shown(500), "9.5")
        field.read(510, "9.4")
        self.assertEqual(field.shown(510), "9.4")

    def test_later_line_waits_until_both_show_the_same_value(self):
        # 59.9, 59.8 and 59.7 ran out 60 ms after the line in use says. At 520 ms that line shows 59.5
        # and the later one 59.6 again.
        field = clock(*FROM_A_MINUTE, (260, "59.9"), (360, "59.8"), (460, "59.7"), (520, "59.6"))
        self.assertEqual(field.shown(520), "59.5")
        # The line in use lasts 500 ms from the read that waited.
        self.assertEqual(field.shown(1020), "59.0")
        self.assertIsNone(field.shown(1020, 1))
        # At 580 ms both show 59.5, and the later one goes on showing it.
        field.read(580, "59.5")
        self.assertEqual(field.shown(610), "59.5")
        self.assertEqual(field.shown(668), "59.5")
        self.assertEqual(field.shown(668, 1), "59.4")

        # A whole tenth later it is taken at once.
        for ns, expected in ((0, "59.6"), (1, "59.5")):
            field = clock((0, "1:00"), (100, "1:00", ns), (150, "59.9"), (300, "59.9"), (400, "59.8"), (500, "59.7"))
            field.read(510, "59.6")
            self.assertEqual(field.shown(510), expected, ns)

    def test_clock_stops_when_it_shows_a_value_a_tenth_after_the_line_left_it(self):
        field = clock(*RUNNING, (300, "9.7"), (408, "9.7"))
        self.assertEqual(field.shown(408), "9.7")
        self.assertEqual(field.shown(908), "9.7")
        self.assertIsNone(field.shown(908, 1))
        # Not 1 ns sooner.
        self.assertEqual(clock(*RUNNING, (300, "9.7"), (408, "9.7", -1)).shown(408, -1), "9.6")
        # In one run of reads: a read without a value between them begins another.
        self.assertEqual(clock(*RUNNING, (300, "9.7"), (350, None), (408, "9.7")).shown(408), "9.6")
        # That began before the line left: 9.6 at 408 ms, and not 1 ns later.
        for ns, expected in ((0, "9.6"), (1, "9.5")):
            self.assertEqual(clock(*RUNNING, (408, "9.6", ns), (508, "9.6")).shown(508), expected, ns)

    def test_clock_stops_when_14_reads_in_a_row_agree_over_200_ms(self):
        # Published at 300 ms, after the first read's 260 ms, only by the model.
        first = tuple((15 * i, "36.0") for i in range(13))
        self.assertEqual(clock(*first, (200, "36.0")).shown(300), "36.0")
        self.assertIsNone(clock(*first, (200, "36.0", -1)).shown(300))
        self.assertIsNone(clock(*((20 * i, "36.0") for i in range(13))).shown(300))
        # Another value or a read without one among them begins the count again.
        for between in ("36.1", None):
            reads = (*first[:7], (100, between), *((110 + 15 * i, "36.0") for i in range(7)))
            self.assertIsNone(clock(*reads).shown(300), between)

        # A stopped clock stays stopped while its value is read, for 500 ms after each such read.
        field = clock(*standing("36.0", 1000))
        self.assertEqual(field.shown(1000), "36.0")
        self.assertEqual(field.shown(1500), "36.0")
        self.assertIsNone(field.shown(1500, 1))
        field.reads((1100, None), (1500, "36.0"))
        self.assertEqual(field.shown(2000), "36.0")
        self.assertIsNone(field.shown(2000, 1))
        # Once the model is forgotten, one read of that value does not find the clock stopped.
        self.assertIsNone(clock(*standing("36.0", 1000), (1100, None), (1500, "36.0", 1)).shown(1500, 1))

        # 14 reads stop a clock whose line left their value before they began: the clock was set to 20.0.
        self.assertEqual(clock(*RUNNING, *standing("20.0", 500)).shown(500), "20.0")
        self.assertEqual(clock(*RUNNING, *standing("20.0", 500)[:13]).shown(484), "9.5")

    def test_value_ending_in_8_needs_a_longer_run_to_stop(self):
        # The 8 that becomes a 7 and the 7 that becomes a 6 still look like an 8, so 9.8 goes on
        # being read while the clock runs. The line shows 9.8 until 308 ms.
        eight = ((0, "10.1"), (100, "10.0"), (200, "9.9"), (210, "9.8"))
        # A tenth after the line left it, where any other value stops the clock, it runs on.
        self.assertEqual(clock(*eight, (300, "9.8"), (408, "9.8")).shown(408, 1), "9.6")
        # Two tenths and 40 ms after, it has stopped; not 1 ns sooner.
        self.assertEqual(clock(*eight, (300, "9.8"), (408, "9.8"), (548, "9.8", -1)).shown(548, -1), "9.5")
        self.assertEqual(clock(*eight, (300, "9.8"), (408, "9.8"), (548, "9.8")).shown(548), "9.8")
        # Without a line 14 reads have to agree over 440 ms, where 200 ms is enough for another value.
        first = tuple((34 * i, "36.8") for i in range(13))
        self.assertEqual(clock(*first, (440, "36.8")).shown(500), "36.8")
        self.assertIsNone(clock(*first, (440, "36.8", -1)).shown(500))
        self.assertIsNone(clock(*((15 * i, "36.8") for i in range(13)), (200, "36.8")).shown(300))

    def test_values_that_ran_out_before_a_stop_start_no_line(self):
        # 10.0, 9.9 and 9.8 still agree on the line the clock left when it stopped at 9.7.
        field = clock(*RUNNING, (300, "9.7"), (408, "9.7"), (420, "9.1"))
        self.assertEqual(field.shown(420), "9.7")
        # Before the newest read that found it stopped: ghosts of 36.3, 36.2 and 36.1 between the reads of a
        # clock that stands at 36.0 agree on a line, and each was followed by a read of 36.0.
        ghosts = ((1010, "36.3"), (1020, "36.0"), (1110, "36.2"), (1120, "36.0"), (1210, "36.1"), (1220, "36.0"))
        field = clock(*standing("36.0", 1000), *ghosts, (1230, "36.5"))
        self.assertEqual(field.shown(1330), "36.0")
        # The read that found the clock stopped is not before it: 36.0 ran out there. With 35.9 and 35.8,
        # which ran out 30 ms sooner, it is three values on the line that started from it. The two alone
        # would put the line 30 ms earlier, where it has left 35.8.
        field = clock(*standing("36.0", 1000), (1010, "35.9"), (1070, "35.9"), (1170, "35.8"), (1180, "35.7"))
        self.assertEqual(field.shown(1180), "35.8")

    def test_stopped_clock_starts_from_its_last_read(self):
        stopped = standing("36.0", 1000)
        # One tenth lower: the line through the last read of 36.0 shows 35.9 until 1108 ms.
        field = clock(*stopped, (1020, "35.9"))
        self.assertEqual(field.shown(1020), "35.9")
        self.assertEqual(field.shown(1108), "35.9")
        self.assertEqual(field.shown(1108, 1), "35.8")
        # Two tenths lower: 35.8 had begun by 1050 ms, so the line is the latest that shows it there.
        field = clock(*stopped, (1050, "35.8"))
        self.assertEqual(field.shown(1050), "35.8")
        self.assertEqual(field.shown(1149, MS - 1), "35.8")
        self.assertEqual(field.shown(1150), "35.7")
        # Not above the line: 36.1, and 35.9 once the line has left it.
        self.assertEqual(clock(*stopped, (1020, "36.1")).shown(1020), "36.0")
        self.assertEqual(clock(*stopped, (1108, "35.9")).shown(1108), "35.9")
        self.assertEqual(clock(*stopped, (1108, "35.9", 1)).shown(1108, 1), "36.0")
        # Nor past its end: the line from a clock that stands at 0.1 ends at 1108 ms, and 0.0 is above it
        # 1 ns later.
        self.assertEqual(clock(*standing("0.1", 1000), (1108, "0.0")).shown(1108), "0.0")
        self.assertEqual(clock(*standing("0.1", 1000), (1108, "0.0", 1)).shown(1108, 1), "0.1")
        # Not more than two tenths below it: 35.7 at 1008 ms would have begun over 200 ms too soon.
        self.assertEqual(clock(*stopped, (1008, "35.7")).shown(1008), "36.0")
        self.assertEqual(clock(*stopped, (1008, "35.7", 1)).shown(1008, 1), "35.7")
        # From the last read of the value, also after the read that found the clock stopped.
        field = clock(*stopped, (1100, "36.0"), (1120, "35.9"))
        self.assertEqual(field.shown(1208), "35.9")
        self.assertEqual(field.shown(1208, 1), "35.8")
        # Of the value in tenths: a read of 0:05 is not one of a clock that stands at 5.0.
        field = clock(*standing("5.0", 1000), (1050, "0:05"), (1060, "4.9"))
        self.assertEqual(field.shown(1108), "4.9")
        self.assertEqual(field.shown(1108, 1), "4.8")

    def test_whole_seconds_start_the_tenths(self):
        field = clock(*FROM_A_MINUTE)
        self.assertEqual(field.shown(150), "59.9")
        self.assertEqual(field.shown(208), "59.9")
        self.assertEqual(field.shown(208, 1), "59.8")
        # From the last read of 1:00.
        field = clock((0, "1:00"), (100, "1:00"), (200, "1:00"), (250, "59.9"))
        self.assertEqual(field.shown(308), "59.9")
        self.assertEqual(field.shown(308, 1), "59.8")
        # Only once they are confirmed: a first read is not.
        self.assertEqual(clock((0, "1:00"), (50, "59.9")).shown(50), "1:00")
        # And read in the last 700 ms.
        for ns, expected in ((0, "59.3"), (1, None)):
            self.assertEqual(clock((0, "1:00"), (100, "1:00"), (800, "59.3", ns)).shown(800, ns), expected, ns)
        # Tenths that start no line leave the minutes their 260 ms.
        field = clock((0, "12:35"), (100, "12:35"), (150, "45.3"))
        self.assertEqual(field.shown(360), "12:35")
        self.assertIsNone(field.shown(360, 1))
        # A value confirmed in tenths is not whole seconds: after a clock that stood at 36.0, one read of
        # 0:36 gives 35.9 nothing to start from.
        self.assertIsNone(clock(*standing("36.0", 1000), (1600, "0:36"), (1650, "35.9")).shown(1650))

    def test_read_of_the_value_the_line_shows_keeps_it(self):
        # The model is forgotten 500 ms after the read that started it, and the clock is then unknown.
        field = clock(*FROM_A_MINUTE)
        self.assertEqual(field.shown(650), "59.4")
        self.assertIsNone(field.shown(650, 1))
        # A read of what the line shows keeps it another 500 ms.
        field = clock(*FROM_A_MINUTE, (600, "59.5"))
        self.assertEqual(field.shown(1100), "59.0")
        self.assertIsNone(field.shown(1100, 1))
        # A read of another value does not, and its own value is not published in its place.
        field = clock(*FROM_A_MINUTE, (600, "59.6"))
        self.assertEqual(field.shown(650), "59.4")
        self.assertIsNone(field.shown(650, 1))
        # Three values that still agree keep it too.
        field = clock(*RUNNING)
        self.assertEqual(field.shown(710), "9.2")
        self.assertIsNone(field.shown(710, 1))
        field.read(700, "9.3")
        self.assertEqual(field.shown(1200), "8.8")
        self.assertIsNone(field.shown(1200, 1))

    def test_zero_is_published_only_while_it_is_read(self):
        ending = ((0, "0.4"), (100, "0.3"), (200, "0.2"), (210, "0.1"))
        # The line reaches its last tenth at 308 ms. 0.1 is still what is read.
        field = clock(*ending)
        self.assertEqual(field.shown(308), "0.1")
        self.assertIsNone(field.shown(308, 1))
        field.read(320, "0.0")
        self.assertEqual(field.shown(320), "0.0")
        # Past the end of the line too.
        self.assertEqual(field.shown(820), "0.0")
        self.assertIsNone(field.shown(820, 1))
        # Not after a read without a value, nor after a read of another one.
        self.assertIsNone(clock(*ending, (320, "0.0"), (330, None)).shown(330))
        self.assertIsNone(clock(*ending, (320, "0.0"), (330, "0.1")).shown(330))
        # Nor is an older value published in its place: the first read, of 0.1, is 256 ms old here, within
        # the 260 ms a first read is published for.
        field = clock(*standing("0.1", 208), (250, "0.0"))
        self.assertEqual(field.shown(256), "0.0")
        field.miss(255)
        self.assertIsNone(field.shown(256))
        # A read of zero past the end is what the line shows, and keeps it.
        field = clock(*standing("0.2", 1000), (1020, "0.1"), (1250, "0.0"))
        self.assertEqual(field.shown(1750), "0.0")
        self.assertIsNone(field.shown(1750, 1))
        # A clock that stopped at zero shows it.
        self.assertEqual(clock(*standing("0.0", 1000)).shown(1000), "0.0")

    def test_zero_is_read_however_the_board_spells_it(self):
        # A board that lights a leading zero shows 00.4 down to 00.0. Zero is what is read there, and the
        # clock is published in the filter's own text.
        field = clock((0, "00.4"), (100, "00.3"), (200, "00.2"), (210, "00.1"))
        self.assertEqual(field.shown(308), "0.1")
        self.assertIsNone(field.shown(308, 1))
        field.read(320, "00.0")
        self.assertEqual(field.shown(320), "0.0")
        self.assertEqual(field.shown(820), "0.0")
        # Zero in minutes and seconds is not what a clock in tenths shows: one read of 0:00 where the
        # line ends publishes nothing.
        ending = ((0, "0.4"), (100, "0.3"), (200, "0.2"), (210, "0.1"))
        self.assertIsNone(clock(*ending, (320, "0:00")).shown(320))
        # Such a board read at every frame of a 59.94 fps recording, from 01.9 down to 00.0, where it
        # stands. The first read is published as the board spells it, for 260 ms. Once the line gives a
        # value, every frame publishes what the board shows, and 0.0 from the first read of 00.0.
        board = One(True)
        for frame in range(200):
            time = frame * 16683333
            tenths = max(0, 19 - frame // 6)
            shown = f"{tenths // 10}.{tenths % 10}"
            board.filter.push(time, {board.name: "0" + shown}, (0, 0), False)
            expected = "01.9" if frame < 16 else None if frame < 18 else shown
            self.assertEqual(board.filter.publish(time)[board.name], expected, frame)

    def test_whole_seconds_end_the_tenths(self):
        # The next period. One read of 20:00 is not the display yet.
        field = clock(*standing("0.0", 1000), (1050, "20:00"))
        self.assertEqual(field.shown(1050), "0.0")
        field.read(1150, "20:00")
        self.assertEqual(field.shown(1150), "20:00")

    def test_publishing_changes_nothing(self):
        reads = (*RUNNING, (300, "9.7"), (408, "9.7"), (430, "9.6"), (530, "9.5"), (630, "9.4"), (640, "9.3"))
        asked, quiet = One(True), One(True)
        times = [(ms, ns) for ms in range(0, 1400, 7) for ns in (0, 1)]
        for ms, text in reads:
            asked.read(ms, text)
            quiet.read(ms, text)
            # Later times first: what a later time gives leaves an earlier one as it was.
            for at in reversed(times):
                asked.shown(*at)
        for at in times:
            self.assertEqual(asked.shown(*at), quiet.shown(*at), at)
            self.assertEqual(asked.shown(*at), asked.shown(*at), at)
        self.assertEqual([quiet.shown(ms) for ms in (640, 1140, 1141)], ["9.3", "8.8", None])
        # A value that has run out at one time is still published at an earlier one: a first read, a
        # number and a clock in whole seconds.
        for field, text, last_ms in (
            (number((0, "5")), "5", 260),
            (number((0, "5"), (100, "5")), "5", 1100),
            (clock((0, "12:34")), "12:34", 260),
            (clock((0, "12:34"), (100, "12:34")), "12:34", 360),
        ):
            self.assertIsNone(field.shown(last_ms, 1), (text, last_ms))
            self.assertEqual(field.shown(last_ms), text, last_ms)
            self.assertEqual(field.shown(100), text, last_ms)

    def test_reset_forgets_everything(self):
        f = ReadingFilter({"home_score": False, "game_clock": True})
        f.push(0, {"home_score": "7", "game_clock": "0:30"}, (9, 9), True)
        self.assertEqual(f.publish(10 * MS), {"home_score": "7", "game_clock": "0:30"})
        f.reset()
        self.assertEqual(f.publish(10 * MS), {"home_score": None, "game_clock": None})
        self.assertTrue(f.wants(10 * MS))
        # The next read is the first again, wherever the board is, and its own schedule starts.
        f.push(20 * MS, {}, (0, 0), True)
        self.assertFalse(f.wants(30 * MS))
        self.assertTrue(f.wants(120 * MS))
        # The 7 read before the reset confirms nothing.
        f.push(120 * MS, {"home_score": "7"}, (0, 0), True)
        self.assertIsNone(f.publish(120 * MS)["home_score"])

        f.reset()
        f.push(130 * MS, {"home_score": "4", "game_clock": "5:00"}, (-9, 0), True)
        self.assertEqual(f.publish(130 * MS), {"home_score": "4", "game_clock": "5:00"})

        # Where the board was is forgotten: reads that are not registered count again.
        score = One(False)
        score.registered(0, "5", (9, 0))
        score.filter.reset()
        score.reads((100, "5"), (200, "6"), (300, "6"))
        self.assertEqual(score.shown(300), "6")

        # So are a stopped clock and its value: 35.9 starts nothing, and 36.0 is a first read.
        field = clock(*standing("36.0", 1000))
        field.filter.reset()
        field.reads((1010, None), (1020, "35.9"))
        self.assertIsNone(field.shown(1020))
        field = clock(*standing("36.0", 1000))
        field.filter.reset()
        field.read(1016, "36.0")
        self.assertEqual(field.shown(1276), "36.0")
        self.assertIsNone(field.shown(1276, 1))
        # And the line a clock ran on.
        field = clock(*RUNNING)
        field.filter.reset()
        field.reads((220, None), (230, "9.7"))
        self.assertIsNone(field.shown(230))
        # A stop before the reset hides nothing that runs out after it, at earlier times either.
        field = clock(*standing("36.0", 1000))
        field.filter.reset()
        field.reads(*RUNNING)
        self.assertEqual(field.shown(210), "9.7")

    def test_field_absent_from_a_read(self):
        f = ReadingFilter({"home_score": False, "away_score": False})
        f.push(0, {"home_score": "5", "away_score": "1"}, (0, 0), False)
        f.push(100 * MS, {"away_score": "1"}, (0, 0), False)
        f.push(200 * MS, {"home_score": None, "away_score": "1", "period": "2"}, (0, 0), False)
        # The reads without it leave the value its hold, and a name the filter does not have is ignored.
        self.assertEqual(f.publish(200 * MS), {"home_score": "5", "away_score": "1"})
        self.assertEqual(f.publish(260 * MS), {"home_score": "5", "away_score": "1"})
        self.assertEqual(f.publish(260 * MS + 1), {"home_score": None, "away_score": "1"})
        self.assertEqual(f.publish(1200 * MS), {"home_score": None, "away_score": "1"})
        self.assertEqual(f.publish(1200 * MS + 1), {"home_score": None, "away_score": None})

        # The equal reads either side of a missing one confirm each other.
        self.assertEqual(number((0, "5"), (100, "6"), (200, None), (300, "6")).shown(300), "6")

    def test_reads_are_100_ms_apart(self):
        score = One(False)
        wants = score.filter.wants
        self.assertTrue(wants(0))
        self.assertTrue(wants(123456789))
        score.read(1030, "5")
        self.assertFalse(wants(1030 * MS))
        self.assertFalse(wants(1130 * MS - 1))
        self.assertTrue(wants(1130 * MS))
        # The times stay multiples of 100 ms from the first read, whenever the frames come.
        score.read(1130, "5", 100_000)
        self.assertFalse(wants(1230 * MS - 1))
        self.assertTrue(wants(1230 * MS))
        score.read(1480, "5")
        self.assertFalse(wants(1530 * MS - 1))
        self.assertTrue(wants(1530 * MS))
        score.read(1530, "5")
        self.assertFalse(wants(1630 * MS - 1))
        # A read the filter did not want, for an observation that was due, moves nothing.
        score.read(1550, "5")
        self.assertFalse(wants(1630 * MS - 1))
        self.assertTrue(wants(1630 * MS))
        # Nor does a read at an earlier time.
        score.read(1300, "5")
        self.assertFalse(wants(1630 * MS - 1))
        self.assertTrue(wants(1630 * MS))

    def test_every_frame_is_read_in_the_last_minute(self):
        for text, every in (("1:02", False), ("1:01", True), ("0:00", True), ("99.9", True), ("0.0", True)):
            f = ReadingFilter({"game_clock": True})
            f.push(0, {"game_clock": text}, (0, 0), False)
            self.assertEqual(f.wants(1), every, text)

        # For two seconds after the game clock last read so.
        f = ReadingFilter({"game_clock": True})
        f.push(0, {"game_clock": "1:01"}, (0, 0), False)
        f.push(2000 * MS, {}, (0, 0), False)
        self.assertTrue(f.wants(2000 * MS))
        self.assertFalse(f.wants(2000 * MS + 1))

        # Until it reads above 1:01.
        f = ReadingFilter({"game_clock": True})
        f.push(0, {"game_clock": "0.0"}, (0, 0), False)
        f.push(50 * MS, {"game_clock": "20:00"}, (0, 0), False)
        self.assertFalse(f.wants(60 * MS))

        # Not by a read that was discarded, nor by another clock.
        f = ReadingFilter({"game_clock": True})
        f.push(0, {"game_clock": "5:00"}, (0, 0), True)
        f.push(50 * MS, {"game_clock": "0:30"}, (9, 0), True)
        self.assertFalse(f.wants(60 * MS))
        # By a read of the moving board when it repeats the game clock: 1:01 follows the confirmed 1:02.
        f = ReadingFilter({"game_clock": True})
        f.push(0, {"game_clock": "1:02"}, (0, 0), True)
        f.push(100 * MS, {"game_clock": "1:02"}, (0, 0), True)
        f.push(150 * MS, {"game_clock": "1:01"}, (9, 0), True)
        self.assertTrue(f.wants(160 * MS))
        f = ReadingFilter({"game_clock": True})
        f.push(0, {"game_clock": "5:00"}, (9, 0), True)
        f.push(50 * MS, {"game_clock": "0:30"}, (0, 0), False)
        self.assertFalse(f.wants(60 * MS))
        f = ReadingFilter({"game_clock": True, "home_penalty_1_clock": True})
        f.push(0, {"game_clock": "5:00", "home_penalty_1_clock": "0:30"}, (0, 0), False)
        self.assertFalse(f.wants(60 * MS))

    def test_text_that_is_not_a_clock_is_no_read(self):
        for text in ("", "5", "1:2:3", "1.2.3", "a:bc", ":30", "5.", "12345:00", "1:23456", "-1:30", " 5:30", "5:30\n"):
            field = One(True)
            field.read(0, "12:34")
            field.read(100, text)
            field.read(200, text)
            self.assertEqual(field.shown(200), "12:34", text)
            self.assertIsNone(field.shown(261), text)
            # Nor does it put the reader in the last minute.
            self.assertFalse(field.filter.wants(250 * MS), text)
        field = One(True)
        field.read(0, "9999:9999")
        self.assertEqual(field.shown(0), "9999:9999")
        # Among the reads of a standing clock it ends their run like a read without a value.
        first = tuple((15 * i, "36.0") for i in range(7))
        self.assertIsNone(clock(*first, (100, "36"), *((110 + 15 * i, "36.0") for i in range(7))).shown(300))

    def test_reads_at_one_time_do_not_grow_the_window(self):
        # A field keeps 512 reads. The 6 at 1000 ms confirms the one at 1150 ms unless 511 others came between.
        for others, expected in ((510, "6"), (511, None)):
            score = One(False)
            score.miss(0)
            score.read(1000, "6")
            for _ in range(others):
                score.read(1100, "7")
            score.read(1150, "6")
            self.assertEqual(score.shown(1150), expected, others)

        # The filter keeps 512 registered offsets. The one at 1000 ms, 9 pixels from the others, makes every
        # read up to 1120 ms one of a moving board unless 512 others came between.
        for others, expected in ((511, None), (512, "7")):
            score = One(False)
            score.registered(0, "5", (0, 0))
            score.registered(1000, "5", (0, 0))
            for _ in range(others):
                score.registered(1100, "7", (9, 0))
            score.registered(1105, "7", (9, 0))
            score.registered(1205, "7", (9, 0))
            self.assertEqual(score.shown(1205), expected, others)

    def test_times_at_either_end_of_64_bits(self):
        # A clock that runs, stops and starts again reads the same wherever its times begin.
        reads = (*RUNNING, (300, "9.7"), (408, "9.7"), (430, "9.6"), (530, "9.5"), (630, "9.4"), (640, "9.3"))

        def shown(origin):
            field = clock(*reads, origin=origin)
            return [field.shown(ms) for ms in range(0, 1200, 7)]

        expected = shown(0)
        self.assertEqual(expected[:3] + expected[-3:], ["10.0", "10.0", "10.0", None, None, None])
        for origin in (INT64_MAX - 1200 * MS, INT64_MIN):
            self.assertEqual(shown(origin), expected, origin)

        # A line that ends past the top of them: the clock stood at 36.0 until 36,008 ms before it.
        origin = INT64_MAX - 37008 * MS
        field = clock(*standing("36.0", 1000), (1020, "35.9"), origin=origin)
        self.assertEqual(field.shown(1108), "35.9")
        self.assertEqual(field.shown(1108, 1), "35.8")
        self.assertEqual(field.shown(1520), "35.4")
        self.assertIsNone(field.shown(1520, 1))

        # The next read is 100 ms after the first, also when that is past the top.
        score = One(False, INT64_MIN)
        score.read(0, "5")
        self.assertFalse(score.filter.wants(INT64_MIN + 100 * MS - 1))
        self.assertTrue(score.filter.wants(INT64_MIN + 100 * MS))
        score = One(False, INT64_MAX - 50 * MS)
        score.read(0, "5")
        self.assertFalse(score.filter.wants(INT64_MAX))


if __name__ == "__main__":
    unittest.main()
