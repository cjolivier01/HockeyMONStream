"""Decide what the scoreboard reader publishes from what it reads. All times are integer nanoseconds.

A digit that changes shows its old and new segments together for about five frames, and a camera
that is bumped smears the board, so one frame can read a value the board never showed. The reader
therefore classifies ("reads") the board every READ_INTERVAL, and on every frame while the game
clock is in its last minute. Each read gives, per field, a text value or None, the offset the
kernel applied to the game clock's cells, and whether it found the clock's lamps there
(registered). The filter turns reads into what is published.

Every field
- The first read after a reset is published as it is, for HOLD_CLOCK, so a still image and the
  first sample after a seek have values.
- Only registered reads say where the board is. The board moved when a registered read's offset
  differs by more than MOTION pixels from that of a registered read in the last MOTION_WINDOW (or,
  with none, from the previous registered read if that is at most CONFIRM_MAX old). Such a read is
  smeared, and counts only for what it repeats: a field's value when the field's reads confirmed
  that value, or for a clock in whole seconds the value one second above it, at most
  CLOCK_CONFIRM_MAX ago. Its other fields are discarded. A read that is not registered was taken
  at the layout's own position; it is discarded when the newest registered read since the reset
  put the board more than MOTION pixels from there.
- A discarded field counts as read without a value.
- A digit with dead segments shows some numerals alike, and a read then leaves a field between
  several texts: its alternatives. For a clock in whole seconds such a read counts for the one
  alternative it repeats, in the same sense: the value the field's reads confirmed, or the value
  one second below it, at most CLOCK_CONFIRM_MAX ago. A text with more digits than the confirmed
  value repeats nothing: it has a digit lit that was not. When none repeats, or more than one,
  the field counts as read without a value. So a read with alternatives keeps a clock's value and
  moves it on by a second, and starts nothing: not as a first read either. A number and a clock
  in tenths take nothing from alternatives.

Numbers (score, period, shots, player number)
- A value is confirmed when an earlier read, CONFIRM_MIN to CONFIRM_MAX before, had it too. It is
  published for HOLD_NUMBER after its newest confirmation.

Clocks showing whole seconds
- A value is confirmed by an earlier read, CONFIRM_MIN to CLOCK_CONFIRM_MAX before, with the same
  value or exactly one second more. The window is wider than a number's: a digit can take two
  reads to change, and the clock changes once a second. It is published for HOLD_CLOCK after its
  newest confirmation.

Clocks showing tenths
A digit that changes leaves a ghost of the old one for most of a tenth, so single reads are wrong
more often than right. The filter keeps a model instead, which each tenths read updates from the
tenths reads of the last TENTHS_WINDOW:
- Running. A spell is the reads of one value with no other value read between them. The last read
  of a spell whose value is no longer being read marks where that value's tenth may have run out.
  A ghost can only make that late, so for the values the display really held, value * TENTH + that
  time is the same instant: the end of the line, where the clock reads zero. An end is left out
  when reads of two other values lie below its line, taken RUN_KEEP later: no ghost shows a value
  before the display reaches it. When RUN_VALUES different values agree on the end of the line
  within RUN_SPREAD (among equal sets the earliest), the clock runs through the latest of them.
  Such a set replaces the line in use; so does an earlier line that two values agree on when the
  line in use was started from one. A line up to RUN_KEEP earlier changes nothing, because the
  last clean frame of a value falls anywhere in the frame before its end; and a later one that
  would put the value back up waits until both lines show the same value, unless it is a whole
  tenth later.
- Stopped. Either the display still shows a value a whole tenth after the line left it, in one run
  of reads with none unread between them that began before the line left (a ghost of that value is
  shorter); or STOP_READS reads in a row agree over STOP_SPAN (two ghosts in a row that look like
  the same digit are shorter). A value that ends in 8 needs more: the 8 that becomes a 7 and the 7
  that becomes a 6 both still look like an 8, and so does the 0 that becomes a 9, so such a run has
  to reach two tenths and RUN_SPREAD past the line, or last STOP_SPAN_EIGHT. A stopped clock stays
  stopped while its value is read, and values that ran out before its newest such read start no
  line.
- Starting from one value. A stopped clock, and a clock confirmed in whole seconds, held a known
  value up to its last read. The first tenths read that is not above the line through that point
  starts the clock on it, or on the latest line that shows the value read at this read when that
  is earlier; a read more than two tenths below starts nothing.
- A read of the value the line shows keeps the line. The model is forgotten RUN_AGE after the last
  read that kept, replaced or started it. While it lasts, the published value is what it shows at
  that time; once it is forgotten the clock is unknown until the next model. A line at or past its
  end shows zero only while zero is what is being read.

Publishing changes nothing: what is published at a time depends only on the reads pushed before
it.

A clock's text is minutes:seconds or seconds.tenths with at most four digits on each side; any
other text is a read without a value. Reads are pushed in the order of their times: a caller whose
time goes back resets the filter first. A field keeps at most MAX_READS reads, and the filter the
offsets of as many registered reads.

src/libs/scoreboard/ReadingFilter.cpp is the same filter for Program's reader, and both tests
replay the reads in src/libs/scoreboard/testdata/reading_filter.
"""

import re
from collections import deque, namedtuple

MS = 1_000_000
READ_INTERVAL = 100 * MS
CONFIRM_MIN = 95 * MS
CONFIRM_MAX = 260 * MS
CLOCK_CONFIRM_MAX = 460 * MS
HOLD_CLOCK = 260 * MS
HOLD_NUMBER = 1000 * MS
TENTH = 100 * MS
TENTHS_WINDOW = 700 * MS
STOP_READS = 14
STOP_SPAN = 200 * MS
STOP_SPAN_EIGHT = 440 * MS
RUN_VALUES = 3
RUN_SPREAD = 40 * MS
# A value's tenth runs out up to a frame after its last read. A line is put this long after that read.
RUN_MARGIN = 8 * MS
RUN_KEEP = 25 * MS
RUN_AGE = 500 * MS
MOTION = 3
MOTION_WINDOW = 120 * MS
LAST_MINUTE_TENTHS = 610
MODE_MEMORY = 2000 * MS
# Reads kept per field, and registered offsets kept. Their windows hold fewer below 730 reads a
# second, and a caller that repeats one timestamp cannot grow them past this.
MAX_READS = 512

# A layout's clock has at most four digits, so neither side has more.
_CLOCK = re.compile(r"([0-9]{1,4})([:.])([0-9]{1,4})")

# One field's value in one read. spell counts the field's spells up to this read. tenths and
# shows_tenths are a clock's; a number has neither.
_Read = namedtuple("_Read", "time text spell tenths shows_tenths")
# The value a field publishes, with the time of the read that confirmed it.
_Confirmed = namedtuple("_Confirmed", "time text tenths shows_tenths")
# The newest unbroken run of equal reads: its text, the time of its first read and how many.
_Run = namedtuple("_Run", "text start count")
# The model of a clock in tenths, with the time of the read that last kept, replaced or started it.
# A stopped clock stands at tenths. A running one counts down the line that reaches zero at end;
# support is how many values agreed on that line, 1 for a line started from one known value.
_Stopped = namedtuple("_Stopped", "tenths time")
_Running = namedtuple("_Running", "end time support")


def clock_tenths(text):
    """Clock text to (tenths of a second, whether the display shows tenths), or None for other text."""
    match = _CLOCK.fullmatch(text)
    if match is None:
        return None
    first, separator, second = match.groups()
    if separator == ":":
        return (int(first) * 60 + int(second)) * 10, False
    return int(first) * 10 + int(second), True


def tenths_text(tenths):
    return f"{tenths // 10}.{tenths % 10}"


class _Field:
    def __init__(self, clock):
        self.clock = clock
        # The reads of the last TENTHS_WINDOW that gave a value, oldest first.
        self.reads = deque(maxlen=MAX_READS)
        self.reset()

    def reset(self):
        self.reads.clear()
        self.spells = 0  # how many spells have begun
        self.last = None  # text of the newest read that gave a value
        self.run = None
        self.confirmed = None
        self.firm = False  # whether the confirmed value came from the rules and not from the first read
        self.model = None  # tenths only
        self.since = None  # tenths only: time of the newest read that found the clock stopped

    def push(self, t, text, first):
        while self.reads and t - self.reads[0].time > TENTHS_WINDOW:
            self.reads.popleft()
        tenths, shows_tenths = 0, False
        if text is not None and self.clock:
            parsed = clock_tenths(text)
            if parsed is None:
                text = None  # not a clock: a read without a value
            else:
                tenths, shows_tenths = parsed
        if text is None:
            self.run = None
            return
        if self.run is not None and self.run.text == text:
            self.run = self.run._replace(count=self.run.count + 1)
        else:
            self.run = _Run(text, t, 1)
        if self.last != text:
            self.last = text
            self.spells += 1
        self.reads.append(_Read(t, text, self.spells, tenths, shows_tenths))
        if first:
            self.confirmed, self.firm = _Confirmed(t, text, tenths, shows_tenths), False
        if shows_tenths:
            self._tenths(t, tenths)
            n = self._model_value(t)
            if n is not None:
                self.confirmed, self.firm = _Confirmed(t, tenths_text(n), n, True), True
            return
        if first:
            return
        for earlier in self.reads:
            if not CONFIRM_MIN <= t - earlier.time <= (CLOCK_CONFIRM_MAX if self.clock else CONFIRM_MAX):
                continue
            tick = self.clock and not earlier.shows_tenths and earlier.tenths - tenths == 10
            if earlier.text == text or tick:
                self.confirmed, self.firm = _Confirmed(t, text, tenths, False), True
                self.model = None  # the display is back to whole seconds
                return

    def _tenths(self, t, w):
        """One tenths read of value w (in tenths) at t: update the model."""
        start, count = self.run.start, self.run.count
        model = self.model if self.model is not None and t - self.model.time <= RUN_AGE else None
        stopped = model.tenths if isinstance(model, _Stopped) else None
        line = model if isinstance(model, _Running) else None
        # A value that ends in 8 is imitated for longer than any other: the 8 that becomes a 7 and
        # the 7 that becomes a 6 both still look like an 8, and so does the 0 that becomes a 9.
        eight = w % 10 == 8
        halted = stopped == w or (count >= STOP_READS and t - start >= (STOP_SPAN_EIGHT if eight else STOP_SPAN))
        if line is not None and not halted:
            left = line.end - w * TENTH  # the line shows w up to this time
            halted = start <= left and t >= left + (2 * TENTH + RUN_SPREAD if eight else TENTH)
        if halted:
            self.model, self.since = _Stopped(w, t), t
            return
        # Where each spell of a value that is no longer being read ended, as the end of the line it
        # implies. What ended before the clock was last found stopped says nothing about how it runs
        # now, and an end is left out when reads of two other values are below its line: it is late.
        tenths_reads = [read for read in self.reads if read.shows_tenths]
        last_reads = {}  # of each spell
        for read in tenths_reads:
            if read.tenths != w and (self.since is None or read.time >= self.since):
                last_reads[read.spell] = read
        ends = []
        for read in last_reads.values():
            through = read.tenths * TENTH + read.time + RUN_MARGIN
            below = {
                other.tenths
                for other in tenths_reads
                if other.tenths != read.tenths and other.tenths < (through - other.time - RUN_KEEP) // TENTH
            }
            if len(below) < 2:
                ends.append((read.tenths * TENTH + read.time, read.tenths))
        ends.sort()
        best, top, j = 0, 0, 0
        for i, (end, _) in enumerate(ends):
            while end - ends[j][0] > RUN_SPREAD:
                j += 1
            values = len({n for _, n in ends[j : i + 1]})
            if values > best:  # among equal sets the earliest: a ghost only makes an end late
                best, top = values, end
        end, values = top + RUN_MARGIN, min(best, RUN_VALUES)
        if line is not None:
            running, support = line.end, line.support
            if values == RUN_VALUES or (values > support and end < running):
                if running - RUN_KEEP <= end <= running:
                    # The ends differ by a frame: keep the latest seen.
                    self.model = _Running(running, t, max(support, values))
                elif end < running or end - running >= TENTH or (end - t) // TENTH == (running - t) // TENTH:
                    self.model = _Running(end, t, values)
                else:
                    # The later line would put the value back up: wait.
                    self.model = _Running(running, t, support)
            elif w == max(0, (running - t) // TENTH):
                self.model = _Running(running, t, support)  # this read is what the line shows
            return
        if values == RUN_VALUES:
            self.model = _Running(end, t, values)
            return
        # One value is enough to start from a value the display is known to have held: a stopped
        # clock's, or the whole seconds a clock was confirmed at. The line goes through the last
        # read of that value, or earlier when this read shows that a lower value had already begun.
        if stopped is not None:
            known = stopped
        elif self.firm and not self.confirmed.shows_tenths:
            known = self.confirmed.tenths
        else:
            return
        held = [read.time for read in self.reads if (read.tenths, read.shows_tenths) == (known, stopped is not None)]
        if not held:
            return
        anchor = known * TENTH + held[-1] + RUN_MARGIN
        begun = t + (w + 1) * TENTH - 1  # the latest line that shows w at this read
        if w <= (anchor - t) // TENTH and anchor - begun <= 2 * TENTH:
            self.model = _Running(min(anchor, begun), t, 1)

    def _model_value(self, t):
        """Tenths the model shows at t, or None without a model or past the end of its line."""
        if self.model is None or t - self.model.time > RUN_AGE:
            return None
        if isinstance(self.model, _Stopped):
            return self.model.tenths
        n = (self.model.end - t) // TENTH
        if n > 0:
            return n
        # The end of the line is zero, and zero says the period is over: only when that is what is
        # being read, however the board spells it. A board that lights a leading zero shows 00.0.
        return 0 if self.run is not None and clock_tenths(self.run.text) == (0, True) else None

    def repeats(self, t, text):
        """Whether text is the value this field's reads confirmed at most CLOCK_CONFIRM_MAX ago, or,
        for a clock in whole seconds, one second below it."""
        held = self.confirmed
        if text is None or held is None or not self.firm or t - held.time > CLOCK_CONFIRM_MAX:
            return False
        if not self.clock:
            return text == held.text
        parsed = clock_tenths(text)
        if parsed is None or parsed[1] or held.shows_tenths:
            return False
        return held.tenths - parsed[0] in (0, 10)

    def publish(self, t):
        if self.clock:
            n = self._model_value(t)
            if n is not None:
                return tenths_text(n)
            if self.firm and self.confirmed is not None and self.confirmed.shows_tenths:
                # Tenths are published from their model alone: an older value is no longer what the
                # clock shows.
                return None
        hold = HOLD_NUMBER if self.firm and not self.clock else HOLD_CLOCK
        if self.confirmed is not None and t - self.confirmed.time <= hold:
            return self.confirmed.text
        return None


class ReadingFilter:
    """fields maps each field name to True for a clock, False for a number."""

    def __init__(self, fields):
        self.fields = {name: _Field(clock) for name, clock in fields.items()}
        # (time, (dx, dy)) of the registered reads of the last CONFIRM_MAX, oldest first.
        self.offsets = deque(maxlen=MAX_READS)
        self.reset()

    def reset(self):
        """Forget every read. The next one is the first again."""
        for field in self.fields.values():
            field.reset()
        self.first = True
        self.next_read = None
        self.offsets.clear()
        self.position = None  # offset of the newest registered read
        self.last_minute = None  # time of the newest game clock read, if it was in its last minute

    def wants(self, t):
        """Whether the frame at t should be read: every READ_INTERVAL, and every frame in the last minute."""
        if self.next_read is None or t >= self.next_read:
            return True
        return self.last_minute is not None and t - self.last_minute <= MODE_MEMORY

    def push(self, t, raw, offset, registered):
        """One read: raw maps field names to text, None, or a list or tuple of the texts the read
        leaves the field between; offset is the offset the kernel applied to the game clock's cells,
        and registered says whether it found the clock's lamps there."""
        while self.offsets and t - self.offsets[0][0] > CONFIRM_MAX:
            self.offsets.popleft()
        if registered:
            # The board moved if its offset differs from that of any registered read in the last
            # MOTION_WINDOW, or, when there was none, from the registered read before this one.
            near = [o for t0, o in self.offsets if t - t0 <= MOTION_WINDOW] or [o for _, o in list(self.offsets)[-1:]]
            moved = any(max(abs(offset[0] - o[0]), abs(offset[1] - o[1])) > MOTION for o in near)
            self.offsets.append((t, tuple(offset)))
            self.position = tuple(offset)
        else:
            # Read at the layout's own position: useless when the board is known to be elsewhere.
            moved = self.position is not None and max(abs(self.position[0]), abs(self.position[1])) > MOTION
        # A read of a moving board is smeared: it counts only for a field whose value it repeats. A read
        # that did not find the lamps while the board is elsewhere counts for nothing.
        clock = None
        for name, field in self.fields.items():
            text = raw.get(name)
            if text is not None and not isinstance(text, str):
                # Of its alternatives, the one text a clock repeats, when there is one and no other. A
                # first digit that has lit as a numeral that shows like 0 leaves the value the reads
                # confirmed among the alternatives, and the board shows another value: 85 after 5,
                # 85:23 after 5:23. So a text with more digits than the confirmed one repeats nothing,
                # and a number, whose text has no leading zero to tell by, takes nothing from
                # alternatives.
                repeated = [
                    choice
                    for choice in dict.fromkeys(text)
                    if field.clock and field.repeats(t, choice) and len(choice) <= len(field.confirmed.text)
                ]
                text = repeated[0] if len(repeated) == 1 else None
            if moved and not (registered and field.repeats(t, text)):
                text = None
            if name == "game_clock":
                clock = text
            field.push(t, text, self.first)
        self.first = False
        parsed = None if clock is None else clock_tenths(clock)
        if parsed is not None:
            tenths, shows_tenths = parsed
            self.last_minute = t if shows_tenths or tenths <= LAST_MINUTE_TENTHS else None
        if self.next_read is None:
            self.next_read = t
        # The first multiple of the interval after this read, counted from the first read.
        if self.next_read <= t:
            self.next_read += ((t - self.next_read) // READ_INTERVAL + 1) * READ_INTERVAL

    def publish(self, t):
        """Each field's value at t, None where the reads give none. Changes nothing."""
        return {name: field.publish(t) for name, field in self.fields.items()}
