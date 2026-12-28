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

The label is descriptive, not a separate version series.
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

In a published name the word is part of the label. The number is the game's
next whatever the outputs before it are named, planned or not. `--symlink-plex`
links the newest video of each label, so the newest of the planned runs that
have no label of their own is `GAME-ID--lookahead.mp4`, beside the follower's
`GAME-ID.mp4`, and a planned run with a label gets the link of its whole label.
Cleanup keeps the newest run of each label, as for any label. Highlights finds
a planned archive's telemetry database and scoreboard timeline under the same
label and number.

Two things said of a label above do not hold for the word. It comes on top of
the 64 characters of the run's own label, with its separator. And a direct CLI
run's working video does not carry it: nothing publishes that file.

A label that is `lookahead` or begins with `lookahead_` is left as it is. So a
run that did not plan, and whose operator typed such a label, is named like one
that did: the word in a name says that the camera was planned only where the
operator did not write it.

The play tracker marks a managed run's manifest (`planned_camera`) when it
starts with the planned camera's switch, and the finalizer names the outputs
from the mark when it first lists them, so a retry keeps them.

HockeyMON uses the same spelling and generation rules for published videos,
telemetry and companions. Explicit numbered output filenames retain their index.
Unlabeled existing exports remain readable by Highlights, Camera Experiments and
other archive consumers.

`scripts/find_obsolete_mp4s.py` keeps the newest generation of every label. An
export, a telemetry file, a mask or a config is superseded only by a newer one
that carries the same label, or by a newer one without a label where it has
none. So the newest planned run, the newest run that followed, and the newest
run of each label a game has seen survive a sweep, each with its database and
its companions, and an older run of the same label goes. Each file is filed
under the label its own name carries, read behind the shortest stem, so a label
such as `new_telemetry` stays a label. A companion named by the number alone
(`tracking-17.csv`, `rink_mask_0-17.png`) is therefore one of the files without
a label, whatever video shares its number. No publisher gives a labelled run
such a companion: managed publication and HockeyMON's publisher write a run's
label into every name they publish for it, and the desktop's older
finalization, which names its telemetry by the number alone, publishes its
video without a label. A direct `hstream-cli` run publishes nothing: it labels
its working video and names its working database by the number alone whatever
its label, and that database is swept with the files without a label, as it
always was. The numbers stay one series for the game; only what supersedes
what goes by label. A label that is no longer used
keeps its last generation until somebody removes it. Original camera files are
outside the script's export-name patterns. `~/Videos/find_obsolete_mp4s.py` may
point to this tracked script; no separate copy needs maintenance.

`--symlink-plex` selects the largest numeric index separately for each label,
including an unlabeled group. Plex links are named `GAME-ID--LABEL.mp4` and
`GAME-ID.mp4`, respectively, so labeled experiments can be compared. Within
each group's newest generation it prefers 4K, then 8K/tracking, then mobile;
audio wins within the same preference. Old links into that game are replaced
by the selected set. Combining `--clean` with `--symlink-plex` spares the
linked videos and their origin sidecars, as before.
