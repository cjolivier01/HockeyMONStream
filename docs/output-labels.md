# Output labels

`--output-label "camera trial-2"` adds `--camera_trial_2` before the run's
numeric index. `--label` is an alias. The desktop and browser expose **Output
label** in Output Routing. Saving a preset retains it; clearing the field
explicitly overrides an inherited label. The canonical configuration key is
`output.label`, whose empty default lives in `configs/baseline.yaml`.

A run can publish these files together:

```
game-program_8k_output-with-audio--camera_trial_2-17.mp4
game-program_4k_output-with-audio--camera_trial_2-17.mp4
game-stitched_output-with-audio--camera_trial_2-17.mp4
game_telemetry--camera_trial_2-17.db
```

Labels accept ASCII letters, numbers, spaces, hyphens and underscores. Spaces,
hyphens and repeated underscores become one underscore; leading and trailing
separators disappear. The resulting label must fit 64 characters. Empty text
means no label. Other characters are rejected, including path separators.

The label is descriptive, not a separate version series or a retention flag.
Changing or clearing it continues above the highest existing numeric generation.
Native managed publication freezes it in the run manifest, so finalizer retries
keep the original destinations. Archive origin sidecars follow their video names.
Private working files and protocol identities remain owned by their existing
run; a standalone CLI's working video also carries the label.

A run that plans its camera over a recording (`rink.camera.look_ahead.enabled`,
`docs/look-ahead-camera.md`) publishes under `lookahead`, ahead of its own
label where it has one:

```
game-program_8k_output-with-audio--lookahead-18.mp4
game_telemetry--lookahead-18.db
game_scoreboard--lookahead-18.jsonl
game-program_8k_output-with-audio--lookahead_camera_trial_2-19.mp4
```

The word is part of the label, so what is said of a label holds for it. The
number is the game's next whatever the outputs before it are named, planned or
not, and `--symlink-plex` keeps the newest planned output beside the newest of
the follower's. A label that is `lookahead` or begins with `lookahead_` is
left as it is. The run's own label still has to fit 64 characters; the word and
its separator come on top of them. The play tracker marks a managed run's
manifest (`planned_camera`) when it starts with the planned camera's switch,
and the finalizer names the outputs from the mark, so a retry keeps them. A
direct CLI run's working video has no such word: nothing publishes it.

HockeyMON uses the same spelling and generation rules for published videos,
telemetry and companions. Explicit numbered output filenames retain their index.
Unlabeled existing exports remain readable by Highlights, Camera Experiments and
other archive consumers.

`scripts/find_obsolete_mp4s.py` compares generations across labels for cleanup.
A label does not protect an older output from cleanup. Original camera files
are outside its export-name patterns. `~/Videos/find_obsolete_mp4s.py` may point
to this tracked script; no separate copy needs maintenance.

`--symlink-plex` selects the largest numeric index separately for each label,
including an unlabeled group. Plex links are named `GAME-ID--LABEL.mp4` and
`GAME-ID.mp4`, respectively, so labeled experiments can be compared. Within
each group's newest generation it prefers 4K, then 8K/tracking, then mobile;
audio wins within the same preference. Old links into that game are replaced
by the selected set. As before, combining `--clean` with `--symlink-plex`
spares the linked videos and their origin sidecars; cleanup alone still
compares generations across labels.
