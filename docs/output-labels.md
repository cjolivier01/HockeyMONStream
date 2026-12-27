# Output labels

`--output-label "camera trial-2"` adds `-camera_trial_2` before the run's
numeric index. `--label` is an alias. The desktop and browser expose **Output
label** in Output Routing. Saving a preset retains it; clearing the field
explicitly overrides an inherited label. The canonical configuration key is
`output.label`, whose empty default lives in `configs/baseline.yaml`.

A run can publish these files together:

```
game-program_8k_output-with-audio-camera_trial_2-17.mp4
game-program_4k_output-with-audio-camera_trial_2-17.mp4
game-stitched_output-with-audio-camera_trial_2-17.mp4
game_telemetry-camera_trial_2-17.db
game_scoreboard-camera_trial_2-17.jsonl
```

Labels accept ASCII letters, numbers, spaces, hyphens and underscores. Spaces,
hyphens and repeated underscores become one underscore; leading and trailing
separators disappear. The resulting label must fit 64 characters. Empty text
means no label. Other characters are rejected, including path separators. A
label that is a number alone is rejected too: the label and the run's index
each stand behind one dash, so a number there is the index. `2` is refused;
`trial 2` and `2nd` are labels.

The label is descriptive, not a separate version series. Changing or clearing
it continues above the highest existing numeric generation. Native managed
publication freezes it in the run manifest, so finalizer retries keep the
original destinations. Archive origin sidecars follow their video names.
Private working files and protocol identities remain owned by their existing
run; a standalone CLI's working video also carries the label.

A run that plans its camera over a recording (`rink.camera.look_ahead.enabled`,
`docs/look-ahead-camera.md`) publishes under the label `lookahead`, ahead of
its own label where it has one:

```
game-program_8k_output-with-audio-lookahead-18.mp4
game_telemetry-lookahead-18.db
game_scoreboard-lookahead-18.jsonl
game-program_8k_output-with-audio-lookahead_camera_trial_2-19.mp4
```

The number is the game's next whatever the outputs before it are named,
planned or not. A planned run whose own label is `lookahead` or begins with
`lookahead_` gets the word once: its label is left as it is. The word comes on
top of the 64 characters of the run's own label, with its separator, and a
direct CLI run's working video does not carry it: nothing publishes that file.
A name does not say that a camera was planned. A run that did not plan and was
given the label `lookahead` has the same name.

The play tracker marks a managed run's manifest (`planned_camera`) when it
starts with the planned camera's switch, and the finalizer names the outputs
from the mark when it first lists them, so a retry keeps them.

## Reading a label

What reads a name takes a label as one dash and one word of letters, digits
and underscores that holds a character other than a digit, between the name's
stem and its number: `output_label::kPublishedPattern`. HockeyMON's
`output_label.PUBLISHED_LABEL` and the browser service's
`artifact_names.PUBLISHED_LABEL` are the same text. That form does not say
where a label stands, so each reader takes it only behind a stem it knows
(`…_output`, `…_output-with-audio`, `_telemetry`, `_scoreboard`, a companion's
role). Highlights finds a labelled archive's telemetry database and scoreboard
timeline under the same label and number.

- A name with two dashes there, two words, or two numbers is none of a game's
  exports.
- A file renamed by hand to `…_output-with-audio-edited-17.mp4` reads as a
  run labelled `edited`.
- Where a name's stem is free, a label cannot be told from the name. A
  working path (`output_label::WorkingPath`) takes the run's own label once
  and knows it by its text where an earlier step wrote it. It knows no other
  label: one that the name already holds stays part of the name.
- HockeyMON's workspace catalog lists no labelled archive.

Until December 27, 2026 a run's own label stood behind two dashes
(`--camera_trial_2-17`). Such a name is no file of a game now. The archive
catalog, Highlights and the sweep pass it by, whatever its label holds, and
`--symlink-plex` makes no link to one and, where it links the game's other
archives, removes an old link to one. Two things can still take one. What only
counts numbers can count the number it ends in: the managed publisher does for
any name that ends `-N.mp4`, `-N.db` or `-N.jsonl`. And a database whose old
label itself holds `_telemetry` (`game_telemetry--new_telemetry-17.db`) still
reads as a database behind a longer stem, so the lists of recordings still
offer it. Renaming the file to the one-dash form brings it back.

HockeyMON uses the same spelling and generation rules for published videos,
telemetry and companions. Explicit numbered output filenames retain their index.
Unlabeled existing exports remain readable by Highlights, Camera Experiments and
other archive consumers.

## Cleanup and Plex links

`scripts/find_obsolete_mp4s.py` keeps the newest generation of every label. An
export, a telemetry file, a mask or a config is superseded only by a newer one
that carries the same label, or by a newer one without a label where it has
none. So the newest planned run, the newest run that followed, and the newest
run of each label a game has seen survive a sweep, each with its database and
its companions, and an older run of the same label goes. Each file is filed
under the label its own name carries, read behind the shortest stem, so a label
such as `new_telemetry` stays a label. The numbers stay one
series for the game; only what supersedes what goes by label. A label that is
no longer used keeps its last generation until somebody removes it. Original
camera files are outside the script's export-name patterns.
`~/Videos/find_obsolete_mp4s.py` may point to this tracked script; no separate
copy needs maintenance.

`--symlink-plex` links the newest Program MP4 of each label: `GAME-ID.mp4` for
the outputs without one and `GAME-ID-LABEL.mp4` for a label, so the planned
runs that have no label of their own are `GAME-ID-lookahead.mp4`, beside the
follower's `GAME-ID.mp4`, and labelled experiments can be compared. Within
each group's newest generation it prefers 4K, then 8K/tracking, then mobile;
audio wins within the same preference. Old links into that game are replaced
by the selected set. A game's label and another game's own name can spell one
link, `game` labelled `trial` and a game `game-trial`: the second game is
skipped and named, and a sweep that was asked for with the links stops.
Combining `--clean` with `--symlink-plex` spares the linked videos and their
origin sidecars, as before.
