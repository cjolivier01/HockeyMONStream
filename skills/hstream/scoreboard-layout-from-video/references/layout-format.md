# The layout file

A layout is one JSON object. `docs/scoreboard-readings.md` ("Set up another board") is the authority;
`scripts/scoreboard_layout_catalog.py` (`Layout.parse`) and `src/libs/scoreboard/ReadingFields.cpp`
(`ReadingLayout::Parse`) are the two parsers and take the same files. `scripts/check_layout.py` of
this skill runs the Python one and prints its refusal.

```json
{
  "schema": "hstream-scoreboard-layout-v1",
  "name": "Vallco",
  "size": [480, 366],
  "clock_registration_radius": 24,
  "fields": {
    "home_score": {"number":{"digits":[[26,234,47,75],[78,234,47,75]]}},
    "away_score": {"number":{"digits":[[363,234,47,75],[415,234,47,75]]}},
    "period": {"number":{"digits":[[305,292,32,48]]}},
    "game_clock": {"mm:ss":{"digits":[[154,183,31,72],[199,183,31,72],[263,183,31,72],[308,183,31,72]],"dots":[[243,196,7,15],[243,225,7,15]]},"ss.t":{"digits":[[154,183,31,72],[199,183,31,72],[263,183,31,72]],"dots":[[243,237,7,15]],"blank_digits":[[308,183,31,72]]}},
    "home_penalty_1_clock": {"m:ss":{"digits":[[29,11,26,48],[81,11,26,48],[115,11,26,48]],"dots":[[64,20,7,13],[64,38,7,13]]}}
  }
}
```

This is `configs/scoreboard-layouts/vallco.json` without three of its penalty rows, written as the
bundled files are: one field a line, compact inner JSON, a newline at the end. Write a new file the
same way; the web repository keeps a byte-for-byte copy. Its `size` is the board the layout was
measured on. A game at the same rink can give boards of another size (516 x 394 there): the reader
maps the four corners onto the layout's size.

## Top level

| Key | Value |
| --- | --- |
| `schema` | exactly `"hstream-scoreboard-layout-v1"` |
| `name` | 1 to 128 bytes; shown in the arena list and written as `layout` in every reading |
| `size` | `[width, height]` of the upright rectified board, each 2 to 4096. The reader maps the four saved corners onto exactly this rectangle |
| `fields` | 1 to 64 fields |
| `illumination` | optional, only `"red"`: digits are read by their red light alone |
| `clock_registration_radius` | optional whole number 0 to 32, default 0 |

No other key is taken. A box is `[x, y, width, height]` in whole pixels of `size`, origin top left,
inside the board, each side at most 512. A digit box is at least 3 by 5.

## Fields

The names are fixed: `game_clock`, `period`, and `home_` or `away_` followed by `score`, `shots`,
`penalty_N_player` or `penalty_N_clock` (N from 1 to 99, the Nth physical row). Any other name
refuses the whole file. Sides follow the board's printed labels. Leave out what the board does not
show.

A field whose name ends in `_clock` is a clock; every other field is a number.

**Number.** `{"number": {"digits": [box, ...]}}` with one to three boxes, left to right. Leading
digits may be dark.

**Clock.** One entry for each format the display shows:

| Format | `digits` | `dots` (must be lit) |
| --- | --- | --- |
| `m:ss` | 3 | 2, the colon, upper one first |
| `mm:ss` | 4 | 2 |
| `s.t` | 2 | 1, the decimal point |
| `ss.t` | 3 | 1 |

- `dark_dots` (0 to 2 boxes): a format does not read while one of them is lit.
- `blank_digits` (0 to 4 boxes): a format does not read unless each is blank.
- `implicit_decimal: true`, on `s.t` and `ss.t` alone, is a tenths display without a decimal lamp:
  no `dots` (the key may be left out or written as `[]`), exactly two `dark_dots` (the colon's two
  places) and at least one `blank_digits` box, none of them one of the format's digits.
- Two formats of one field that both read give no value, so formats that share positions need
  `dark_dots` or `blank_digits` to tell them apart. One of them is enough. The usual game clock is
  `mm:ss` plus `ss.t` on the first three boxes with the fourth as `blank_digits`; a colon box
  between two lit digits takes their glow and is seldom dark, so do not add it as `dark_dots` there.
- Of two digits before the separator the first may be dark (`mm:ss`, `ss.t`). Every other digit
  must be lit: the one digit before the separator of `m:ss` and `s.t` too.

## Dead segments

`"dead_segments": ["f", "", "a"]` in a number or a clock format names the segments of each digit
that never light, one string for each box of `digits`: `a` top, `b` upper right, `c` lower right,
`d` bottom, `e` lower left, `f` upper left, `g` middle. A set that holds a whole numeral (`"bc"` is
all of a 1) is refused. A field with two formats needs the list in each format that has the digit.
A clock in minutes and seconds reads through them; a number takes nothing from a digit left between
two numerals.

## Registration

With a radius above 0 the reader looks that far around the game clock's lit separator and moves
every field by what it finds. A field other than the game clock that has a colon of its own (`m:ss`
or `mm:ss`) then looks for that colon within 8 pixels and follows it; the first eight such fields
do. A tenths format of a clock that also has a colon format guides the search only when it has
`blank_digits`. A moved box that leaves the board makes its format unreadable for that frame.

## Limits

64 KiB, 64 fields, 512 distinct boxes, a separator box of at most 4096 pixels in area.

## How a game selects a layout

`rink.scoreboard.readings.layout` in the game's settings, or as a launch option:

- an installed layout's identifier: the file's name without `.json` in
  `<config root>/scoreboard-layouts/` (letters, digits, `-` and `_`);
- an absolute path to a layout file, which is how a draft is tried before it is bundled;
- `managed:<id>`, a layout of the account's personal library;
- `"@rink"`, the shipped value: the layout the library assigns to the game's rink, none until one is
  assigned;
- null: readings off.
