// The start of a launch for AMD, in the one application (ApplicationStartup.h).
//
// What a launch gets here is what the AMD launcher's main gives it, in that order (AmdPipelineApp.cpp), and
// one thing the launcher has no need of and the application has: the choice of the stream mux, which NVIDIA's
// side of this seam makes for its application too.
//
// 1. The command line is read once by the launcher's parser, and nothing is printed. That reading says one
//    thing: whether the launch is a valid cleanup.
// 2. Every launch but a valid cleanup selects the private runtimes (gpu/AmdRuntime.h), which may execute the
//    process again, and takes a VA driver that another vendor's session named out of the environment. A
//    runtime that cannot be selected ends the launch with one line and 78. What the selection found is kept
//    for the log (StartUpRecord.h). Then the replacement stream mux is selected, unless the caller chose:
//    that is the application's step, not the launcher's, which has no such mux.
// 3. A cleanup ends in this call. A valid one cleans as the launcher does, CleanStitching, with
//    diagnostics of its own around it and the game's claim released before the call returns: no runtime is
//    selected for it and the process is not executed again. A command line that holds a cleanup's word and
//    is no valid cleanup ends here too, so that no such line reaches the application's own cleaner: with the
//    parser's words and the launcher's status where the launcher's parser turns the line down, and with the
//    refusal of a launch where the parser takes the word for another option's value.
// 4. A question goes on: the application answers it and starts nothing. A launch asks a question only when
//    every word after the program's name is a question's word.
// 5. In the program built to capture the configurator's document, a launch that is given the place for the
//    document goes on (docs/reference-run.md), unless it asks for the game to be configured anew: the
//    application then cleans the game by its own route. A capture still makes the configuration's own writes.
// 6. A stitched playback of a saved game into a sink that discards goes on (unit 24): the one launch the
//    application has a graph for on AMD. The start-up opens a line only where its reading and the
//    application's are shown to agree on the game, the sources, the sinks and the stage, and where it cannot
//    show that it refuses:
//    - every word of the line is one of twelve options a playback may be given, written in a form both
//      option tables read alike, or such an option's value, which begins with no dash where it is a word
//      of its own; the game, the sinks and the sources are each named, once: the application's table
//      takes each as a list and the launcher's as one, and where a line names no sources the launcher
//      reads the saved cameras and the application enables none; the rotation of the stitched output is
//      one of the twelve (unit 30c), once, its value a plain decimal (TurnedLaunch.h, ReadRotationOption);
//    - what a line may leave out both readers take from the same place: the structural file (the bundled
//      one of the configuration's directory), the start (`playback.start_seconds` of the launch's
//      configuration) and a limit (none);
//    - the launcher's parser reads the line as a stitched playback into `FAKE` alone, with no window;
//    - the process's environment asks for no managed run (but item 17's job); a runner of the launcher's
//      that it names chooses nothing here (item 19); what it says of a calibration is item 12's;
//    - the game is a directory under the games' root whose settings, where it has any, read as a map,
//      looked at without a lock and without creating anything. A saved calibration that says `complete`
//      names its owner. A game the application calibrates first is calibrated (item 12).
//    - the launch's rotation of the stitched output is read against the game's saved output (units 25
//      and 30c). The launch is resolved as the AMD launcher would resolve it, without writing anything
//      (ProgramLaunch.h), so the rotation is seen whichever layer names it: an option, an overlay, the
//      account's settings or the game's own. The application's configurator, as NVIDIA's, drops a game's
//      rink mask, stitched still and scoreboard corners at a launch of another rotation, by its own record
//      or by the saved output's name, with the settings still saying complete; the launcher's stitched
//      playback plays such a line and leaves the game as a playback leaves it. Such a launch TURNS the
//      saved output, and is opened (item 16). A launch whose settings do not resolve is refused, and one
//      whose angle six digits do not hold.
//    - a rotation the game's saved settings hold as authorized while the game played (unit 25) is read
//      as the configurator's settling reads it (item 16).
//    - of the settings the stitching's calibration is made from, the line's options and overlay name only
//      what a playback reads and what a line that may calibrate may name (units 25 and 30a:
//      CalibrationLaunch.h, kOpenCalibrationSettings). For such a setting the application's configurator
//      can replace a saved frame plan, publish the game as pending and calibrate it; one the table does
//      not open is refused by name. A launch the start-up sees calibrate names nothing at all but that
//      table's keys (item 12).
//    - the launch's options and its overlay name no sink and no source: the line's `--enable-sinks` and
//      `--enable-sources` name them. The application applies the line's options after it has switched the
//      pipeline's `sink*` and `source*` sections by those two, and the overlay before, so an option that
//      names such a section's `enable` or `type` stands as written and would switch an archive on, or a
//      camera off, with no word from a side; the overlay's `type`, its `enable` of a section without a type
//      and its `config-file` of one, and the two settings that bring sources of another kind, do the like.
//      Each is refused by its name (CalibrationLaunch.h, LineNamesItsSinksOrSources). The AMD launcher's
//      outputs are the line's sinks whatever a section's switch says, and it plays such a line. An option
//      is taken for the setting it is and not for its key as written: a key with an empty component
//      (`pipeline..sink5.enable`) is the same setting to the resolver and to the application.
//    - no two options of the line name one setting, or a setting and one below it: the launcher's resolver
//      applies a line's option groups in the line's order and the application applies every option in the
//      order of its key, so two such options can make two documents of one line, and a reading made of the
//      resolver's would not be of the application's (CalibrationLaunch.h, LineOptionsNameOneSettingTwice).
//    - the launch asks for no pipeline that is made again on a timer (`pipeline.tests.pipeline-recreate-sec`,
//      the sample application's test setting, whichever layer names it): no launch has played one. The
//      stitching benchmark's line is asked of its pipeline as the application's own function shapes it,
//      which sets the timer to nought and gives each sink its switch and type itself; a sink's own file
//      by the overlay is asked on that line as on any other.
//    What the start-up cannot see: what an option or an overlay makes of the stage, maps that are not the
//    launch's other than by their canvas width or whose record does not read, a game that changes before
//    it is claimed, and a game the configurator takes for stale with no option named: by its files'
//    times, or by a setting of the view, other than the canvas width, that a lower layer names and the
//    game does not. Such a game is calibrated (item 12).
//    Such a launch goes on from here with the one thing the application's graph needs before a
//    configuration is read: the build's one converter serves both saved names. The plugin path and the
//    registry's place stay what the runtime's selection left, as in the launcher: this build's graph
//    plugins are loaded by file once GStreamer has started (ModelSteps.h), and are never on the path the
//    registry's scanner reads.
// 7. Program of a saved game into a sink that discards goes on (unit 25): the same line without the stage's
//    flag, under the same rules for its words and its environment, and only where the launch as the AMD
//    launcher would resolve it, read here without writing anything (ProgramLaunch.h), asks of a
//    recording what unit 31a plays (RecordingLaunch.h), passes the launcher's admission, is sized by its
//    settings as the launcher sizes it and names no setting of the calibration that its table does not
//    open, as for the stitched playback. Each of those is refused by name. A launch of another rotation
//    than the saved output's makes the rink mask again (item 16), and a rotation left authorized is read
//    as that item says. What the start-up cannot see
//    meets model preparation and the builders: what the application's own configurator makes of the
//    options (a section that runs a model AMD prepares none for), and a game that changes before it is
//    claimed.
//    A scoreboard in use is played on every line Program has (unit 30d, ScoreboardLaunch.h): a board
//    drawn at saved corners, one read with a layout, the generated graphic, and a board whose corners
//    nobody has chosen, for which the shared cropper opens the selector at its first picture; and a board
//    from its own recorded camera (unit 31i, ScoreboardCameraLaunch.h), which the cropper decodes itself:
//    refused by name are a live camera, a camera behind a calibration or a view framed again, which no
//    launch has played, and a camera whose settings or recording would end the launch behind the claim.
//    Refused by
//    name is a launch that would end at that picture behind the claim: a layout in use with nobody to ask
//    (`HM_NO_SCOREBOARD=1`, or a detached run, `HSTREAM_PROGRAM_BATCH=1`), in the cropper's sentence, and
//    a bind host the selector turns down, in the selector's. With nobody to ask and no layout the cropper
//    saves the four zeros that switch the board off, or, detached, asks nobody: both are played. On a
//    launch the start-up sees make its alignment, or turn the saved output (item 16), the question is asked
//    of the launch without the corners the game has saved, which the configurator retires with the output
//    they were chosen on. Where the launch's own layer names corners, which its overlay can, it is refused
//    by name: the game's null stands over the account's settings and not over the line's, so behind a
//    calibration's passes the configurator would hand the cropper the line's in the graph that plays, nobody
//    would be asked, and the board would be drawn at corners nothing holds to the output the launch made
//    (ScoreboardLaunch.h, CornersTheLaunchNames, has what the graph the line asks for would do). The page
//    behind a calibration is played into the sink that discards, under a preview, beside an archive and
//    into archives alone, and so is the page behind a turn of the saved output (item 16), whose rink mask
//    is made first; in a managed run it is played under a preview behind a calibration made in passes
//    (unit 30n), a turn's mask of a selected time among them, and refused by name on every other managed
//    run, and so is the page of a
//    graph the application keeps under an archive or a preview (unit 30m: the outputs of a kept graph are
//    that graph's own, and the launches that showed it draw no board): no launch has played either of the
//    two pages. A job (item 17) has no preview to ask under. One whose rink mask is made in passes, and
//    one that turns the saved output (unit 31j), reaches this question as its line does, and a board it
//    would ask for is refused here in the sentence of the page in a managed run, which a job's is, in a
//    turn's words where the job turns; with nobody to ask, a board that is drawn and not read is refused by
//    the job's name, and one that is read with a layout as on every line, in the first picture's sentence,
//    which is asked first. A job that calibrates in
//    the graph it asks for, kept or made again, is refused by the job's name ahead of this question, so no
//    job is asked the kept graph's sentence. The picture
//    a paused run keeps for the layout's editor (`HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR`) is kept on a line
//    the start-up sees play or calibrate, Program's or the panorama's, a view framed again (unit 30g)
//    and a launch that turns the saved output (item 16) among them, where the variable's value is an
//    absolute path of a directory; any other value, and a launch that calibrates in a graph the
//    application keeps, with an archive on the line or in a managed run (unit 30m; under a preview alone
//    such a launch keeps the picture: that unit's second part), are refused by name, as is a launch that
//    turns the saved output in a kept graph under a preview, which no launch has paused, and a
//    benchmark's line, a player scan's and a materialization's with the variable are no line. The
//    directory the readings' timeline is written to is
//    asked on both lines. The record keeps whether the launch asks at its first picture (StartUpRecord.h),
//    which the selection's watch is told (SelectionWatch.h).
// 8. Program of a saved game into its archives goes on (unit 26): Program's line with the sinks named as
//    the Program archive, the 4K copy, the mobile copy and the stitched archive, any of them and no
//    other, under item 7's rules for the game and the launch (ProgramLaunch.h). A run that reads a
//    scoreboard and writes an archive keeps the readings' timeline. What the outputs do not do as the launcher
//    does is refused by name: a container or a profile the outputs do not write. The game's rink map on
//    the archives and the launcher's own bitrate key are played (unit 31b). Such a launch may be a managed
//    run's: the application registers each archive and its supervisor publishes them. What the start-up
//    cannot see meets the sinks' builder: what the application's own parse makes of a sink's settings (an
//    encoder AMD has not, a size of its own), and a stitched archive whose stitch turns out not to be
//    ten-bit where the cameras' depth is not known before the claim (item 18 refuses that archive wherever
//    the stitch's precision is known here).
// 9. Program of a saved game with a preview goes on (unit 28): Program's line with a render sink among its
//    sinks, which is Program's preview: alone, with the sink that discards beside it, or with archives
//    beside it, under items 7 and 8's rules. Four more options may stand on such a line, each read alike
//    by both tables: the desktop's windows and the channel it shows first (`--ui-preview-windows`,
//    `--ui-preview-active`), the launch's own window (`--render-window-id`) and the pace
//    (`--render-realtime`). The launcher's parser takes none of them without the render sink, the
//    desktop's windows only with a window for Program and with the channel shown first, and not beside
//    the launch's own window; a line it turns down is no line here. What a launch asks of a recording, and
//    the four settings a line without a preview plays since unit 31b, are played beside a preview that
//    stands alone or beside archives (unit 31e); beside a preview and the sink that discards each kind
//    of recording, a camera framed by the rink map and a detector that passes frames by are refused by
//    name (RecordingLaunch.h, SettingsBesideAPreview.h). The environment is read as the launcher
//    reads it before it starts GStreamer, and refused in the launcher's words: whether the preview draws
//    into no window (HSTREAM_AMD_PREVIEW_OFFSCREEN, 0 or 1), a GL platform that is not EGL, and for a
//    window the launch names a window system that is not X11. The launch then goes on with what the
//    launcher gives a preview before GStreamer starts: EGL selected, the window system for a named window
//    or for none at all, and Xlib told of its threads; the record keeps that the launch draws
//    (StartUpRecord.h), which is the preview's side's answer to the application's question for a renderer.
// 10. A stitched playback of a saved game under a window goes on (unit 29b): item 6's line with a render
//    sink, alone or with the sink that discards beside it, under item 6's rules for the game and the
//    launch and with item 9's four options, its environment and its preparation. The render sink of such
//    a launch is the stitched monitor (StitchedMonitor.h), and the desktop's windows name `stitched` and
//    the cameras: the launcher's parser takes the desktop's windows of such a line only with a window for
//    Stitched. Refused by name, before the launcher's reading is looked at (StitchedLaunch.h): the
//    stitching benchmark with the render sink, an archive beside the window, a window for Program, and a
//    managed run. What the render sink's own section may not name is item 9's. The desktop's rink map
//    is asked for by the environment and is not drawn: the launch goes on without it.
// 11. A benchmark (unit 31c, BenchmarkLaunch.h). The decode benchmark, `--benchmark-decode GAME ...`, ends
//    in this call: once the runtime is selected it is finished as the launcher's main finishes it, under
//    diagnostics of its own, and claims no game. The detection benchmark's flag on the stitched playback's
//    line, into the sink that discards and with a time limit, is read as that playback under item 6's
//    rules, and three things the launcher's benchmark ends a launch for are refused before the claim, in
//    its words: a rotated stitched output, stitching that is off, a replay. A detector the AMD build does
//    not prepare meets model preparation. A benchmark makes no calibration: where the start-up sees the
//    launch calibrate (item 12), the detection benchmark's line is refused by the game's name as the stitching
//    benchmark's is, and what the launch's settings say of its sinks and of the timed remake is asked of its
//    pipeline as the application's own function for that line leaves it. Behind the claim the configurator
//    has no refusal that is the detection benchmark's: of what item 6 leaves of a game it still drops a
//    stale game's rink masks, stitched still and canvas keys and still asks for a view edit a lower layer
//    names; it does not check the maps for the stitcher's start and claims no calibration. None was played.
//    With the render sink, alone or beside the sink that discards, the benchmark's line is no line (item
//    15): it is read as a stitched playback's only into the sink that discards alone, so item 10 never
//    opens it. So what item 9 refuses beside a preview and that sink is never asked of it: those readings
//    are Program's, as the rink map's settings are (ProgramLaunch.h), which the launcher resolves in its
//    Program launch alone and not in its benchmark or its stitched playback.
// 12. A launch that calibrates goes on (unit 30a): the application's stages calibrate a game that is new,
//    pending, short of a file of its alignment or of its rink mask, with a mask of another frame time, or
//    that its configurator finds stale, and one the line forces. Four options more may stand on a line:
//    the mask with the panorama (`--stitching-calibration-with-ice-mask`), a forced calibration
//    (`--force-reconfigure`), the reference of the solve (`--stitch-frame-time`, a time as the
//    application's own parser takes one) and the owner of the calibration (`--clean-expected-invalidation-id`,
//    the saved calibration's own: both programs fence a calibration by its owner). The environment may
//    ask for a calibration's completion with 1, which is the one value both programs read as the request,
//    and may name the calibration's owner only where the line's option names the same: the application
//    takes the owner from its line alone.
//    A launch that calibrates writes its game before the first AMD side is asked, so everything a side can
//    still refuse that the launch's own settings and the saved game show is asked here first, for every line
//    this call opens, because any line may calibrate: what the options name, the launcher's own checks before
//    its drop, and each side's rule for each pipeline the launch can make, as the application shapes it
//    (CalibrationLaunch.h, CalibratingLaunchNotOpened). The start-up does not mirror the configurator
//    and the parsers for whatever a line may hold: for a launch it SEES calibrate, a forced one included,
//    every setting the line's options and overlay name is a key of a closed table, and any other is refused
//    by its name (kOpenCalibrationSettings; on the desktop's main window's two lines the window's own table
//    stands beside it, item 20); and the value of each of the table's keys is read as the
//    application reads it, so that a filter, a reference or a count that does not read, or a map where a
//    section's parser reads a text, ends the launch here and not behind the game's writes
//    (CalibrationValueDoesNotRead).
//    What the start-up sees of the calibration, by the game's files and its saved state (SeeCalibration),
//    decides the rest: a solve is asked for Hugin's tools and for one number of frame pairs that both
//    programs read alike, a calibration for the two variables a desktop sets. And what of a calibration is
//    not played yet is refused by name: a view edit on a launch that turns the saved output, before a
//    scoreboard that would find no corners behind it or at corners the launch's overlay names, and one that
//    is not the launch's to play (ViewEditLaunch.h); saved maps that do not fit a launch whose solve is not
//    its layers'; a game that saves a frame plan, where the line names another reference or another count, or
//    where the launch solves, the plan's frames are not retained and the plan records no clock of a scan
//    that wrapped (item 20 has the plan that does); a calibration under a prompt's variable that has no
//    owner (PromptLaunch.h), a saved ice mask that is not marked reviewed among them: under the review's
//    variable the configurator makes such a mask again and the AMD launcher opens its review, so the
//    start-up sees the launch calibrate, on either line with a mask. A view edit and a calibration that is
//    asked a prompt are played under outputs and in a managed run too (unit 30g's second part): nothing is
//    asked of them here for the line's archives, its preview or its manifest. Where the application keeps
//    the graph that calibrates, both are played under a preview alone (unit 30m's second part: the stitched
//    monitor, Program's preview), and with an archive on the line or in a managed run each stays refused by
//    its own name (ViewEditOrPromptOnAKeptGraph): no launch has played either in a graph that goes on
//    playing there. A prompt on a launch that turns the saved output in a kept graph stays refused under a
//    preview too, in a sentence of its own: what that part plays calibrates at the rotation its game has.
//    No solve is opened that a changed choice asks for on a line that does not make the calibration again by
//    its own word: a matcher, a filter or a selection's method of the control points that is not the saved
//    calibration's own, read as the configurator resolves them, and a count that is not the one the
//    configurator saves for a reference by the line are refused by name (ChoiceIsNotTheSavedCalibrations,
//    CountIsNotTheSavedGames), because the configurator either refuses such a launch once the game is
//    written or makes an alignment whose rink mask it cannot publish. Saved maps of another canvas width
//    are a view edit where the saved state is complete and the launch's solve is its layers' own, and a
//    solve at the launch's width on a game that saves no state (unit 30g: SeenCalibration::reframes,
//    solves_for_the_canvas); they stay refused by name where a choice of the solve is not the layers' own,
//    where the alignment is made again for another reason than a forced line's word, and on a line of
//    another reference. A forced line makes the calibration again by the line's own word, with the launch's
//    choices and at its canvas width (unit 30e), under a new owner where it names none. One that names the
//    saved calibration's owner is refused another choice than that owner's claim records, in the
//    configurator's words. A line whose reference is another time than the game's, forced or not, makes
//    the calibration again with the saved calibration's choices and width alone: with another it is refused
//    by name. A saved calibration's method that does not read, which ends a launch once the game is
//    claimed, is refused in the stitching library's words. The stitching benchmark's line is not asked for
//    the method, and names of the calibration only what the benchmark varies
//    (StitchingBenchmarkOverridesTheCalibration). A solve whose matcher's model the stitching library
//    neither has nor names an asset for is refused in the library's words (SolveMatcherModelMissing).
//    Nor a solve that could not replace the game's saved output: one under no owner on a
//    game that has lost every mapping file (SolveCannotReplaceTheSavedOutput). The panorama's line is asked
//    what it says of a recording, as the application asks every line. What stays open is what a launch has
//    shown to finish: a game that is new, pending, stale or short of a file, a forced calibration, a mask
//    alone and a mask of another time, and a reference by the line that is another time than the game's,
//    where its place is in the recording and its count is the one the configurator saves.
//    What the start-up cannot know stays behind the claim, where a failure leaves the game pending for the
//    next launch to calibrate, but for a changed choice: a game only the configurator finds stale that meets
//    one of those refusals in a side, or whose line names a setting outside the calibration's table; a choice
//    of the calibration that a lower layer or the game's own file changed since the game was calibrated, which
//    the stitching library finds by a comparison it does not publish. A solver's choice then makes the
//    alignment again on a game without an owner, and the new alignment's mask is refused its publication:
//    that game is NOT left pending, it holds an alignment its saved output is not of, and every later launch
//    that makes its mask ends the same way until one with `--force-reconfigure`; under an owner it ends in the
//    claim's refusal with the game's settings written; a view's choice that the game's own file holds
//    another value for makes the configurator publish a view edit, which the start-up reads before the claim
//    since unit 30g (ViewEditLaunch.h, CompareLaunchWithItsLayers), and one the file holds no value for is
//    met as a solver's choice is (CalibrationLaunch.h, ChoiceIsNotTheSavedCalibrations). Also behind the
//    claim: a section's own `config-file`; a value of a
//    layer that the application's parser of a section does not take; the places of the reference frame and of
//    the mask's frame in the recording of a new game, of a forced calibration and of other source starts,
//    whose cameras are found or synchronized only then, a place past the shorter camera's length among them
//    (a saved game's are asked: CalibrationFrameOutsideRecording); a failing tool, and `nona` and `enblend` where the
//    in-process renderer declines a view; a section of the pipeline that the application's own parser does
//    not take; the rink map of a framed launch whose game only the configurator finds stale, which the map's
//    load refuses as it refuses any map that is there and cannot be used (RinkFramingLaunch.h); a
//    matcher's model that has to be fetched; the detector's compile; the graph's plugins; a chapter's header;
//    the device's memory.
//    The solves Stitching Experiments asks for (unit 30e). A game can save what its calibration is solved
//    from: manual control points, a frame plan with its retained frames. The stitcher reads them from the
//    game's own file where it starts, once the game is written, so its preconditions are asked here first,
//    with the stitching library's readers and in the stitcher's words (SavedSolveInputsRefused); a plan
//    without its retained frames is opened where it records the clock of a scan that wrapped (item 20) and
//    stays refused by name where it names none, and so do manual control points on a line whose
//    reference is another time than the game's, for which the configurator keeps matches that belong to the
//    reference they were edited at. The dialog's two lines are a candidate's solve and
//    its preview. Both name the desktop's six constants, which are open at the one value the desktop's
//    source writes (kDesktopConstants; on a line that plays the mux's five are settings like any other
//    outside the calibration's), the selection's method and the blend. The preview's line also says `--show`,
//    which the application takes for "every sink of a render type is on": a line says it only with `RENDER`
//    among its sinks, as the launcher's parser has it, and is refused by name where the word would switch on
//    a sink the line does not name (ShowSwitchesAnotherSink). `--show-scaled` is the word of the panorama's
//    own window, on the panorama's line with the render sink, and is named on every other line (item 19).
//    Three lines never calibrate. The stitching benchmark's (`--benchmark-stitching-only`) plays a saved
//    calibration, and where the start-up sees its launch calibrate it is refused by the game's name; the
//    configurator's own refusal of it, behind the claim and before it writes, stands behind that. The
//    detection benchmark's (item 11) is refused the same way, and no refusal behind it is the benchmark's own.
//    A player scan's (item 13) reads a saved calibration: where the start-up sees its launch calibrate it
//    is refused by the game's name too, in the sentence the application ends such a scan with behind its
//    configurator's writes.
//    A calibration under outputs (unit 30b). A launch that calibrates may have what a playing line has:
//    Program's archives, Program's preview, on the panorama's line the stitched monitor (item 10) with this
//    item's four options beside it, and on Program's line a managed run's manifest. In passes of their own
//    the application's stages discard, and the launch's own graph then plays a calibrated game. Where the
//    application calibrates in the graph the launch asks for, it retires that graph for the calibration and
//    makes it again, or keeps it (an unpaced launch from the recording's beginning whose reference is that
//    beginning). The outputs of a retired graph are closed, which the sinks' and the preview's sides read
//    from the run's record (CalibrationRecord.h, OutputsOf); those of the graph that replaces it are the
//    launch's. The outputs of a kept graph are that graph's own (unit 30m): they open at its first picture,
//    behind its calibration, and where its stitcher made the alignment there the sides hand the caps it
//    says once its canvas is sized on behind the batch demux (LaterCaps.h). What the outputs ask of a
//    launch's settings is asked of every Program line before the claim, whatever the start-up sees of its
//    calibration: the archives' and the preview's questions, and what the line asks of a recording. Two
//    things of such a launch are refused by name. A
//    recording's replay on a launch of Program that calibrates, in the application's own sentence: the
//    application ends that launch once it holds the game, and the AMD launcher before it reserves a calibration,
//    so it is no part's to open. And a camera framed by the rink map on a launch that makes its alignment,
//    or frames it again (unit 30g, asked with the view edit's other questions): the map is of the alignment,
//    or of the view, that the launch replaces (RinkFramingLaunch.h). The panorama's line under a manifest
//    stays no line but for the stitched-only job (item 17), and a managed run under the stitched monitor
//    stays refused by name (item 10).
// 13. The player scan's two lines go on (unit 31f, ScanLaunch.h). A scan's line is item 7's line into the
//    sink that discards with the report, both numbers, the search's seconds and where the scan starts, which
//    is said once: by `--start-time`, or by the desktop's pair of a calibration reference and Playback start.
//    It is read under item 7's rules for the form of its words and for its game, and is asked what every
//    opened line is asked; of Program's own questions (the launcher's admission, what a launch asks of a
//    recording, the scoreboard, Program's size) it is asked none, and what is asked in their place is a
//    scan's own, named here. The calibration's three variables are not asked of it: the application takes
//    them out of its environment before anything reads them. A game the application would calibrate first is
//    refused by the game's name and in the application's own sentence, for what the start-up sees of
//    Program's line of the same game and for saved maps of another canvas; the application says that sentence
//    only once its configurator has had the game. Its options may name what a line that plays may, the two
//    keys the desktop puts there among it: the stitcher's show, and the control points' selection where it is
//    the saved calibration's and no key below it. A stitched output that is turned is scanned at the
//    rotation the game's saved output is of (item 19). A scan at another rotation would turn that output
//    (item 16), whose mask the configurator drops once the game is claimed: it is refused as a scan of a
//    game that would be calibrated first is, by the game's name, with the two angles. Nor is a launch
//    scanned in which a layer names one of three settings the two programs read in two places, the field
//    mask's two ratios by the mask's own section and the detector's component by its section: each is refused
//    by the key's name. A recording's selection is read and not replayed, and a launch without the model
//    cache is refused in the launcher's sentence. The pipeline every side's question is asked of is the
//    launch's own graph as the application's function for a scan leaves it. A line that leaves out the
//    interval or the count is no line: the launcher takes a missing number from the launch's settings and the
//    application has a number of its own for each. Nor is one whose number is not written in plain decimal
//    digits: the two option tables do not read such a number alike (`0500` is 500 to the launcher's and 320
//    to the application's).
//    The line that only retains the frames a scan selected, `--stitching-materialize-selected-frames`
//    under a calibration's owner, is item 12's line of the panorama alone, with the stitcher's own
//    preconditions asked first: the owner the stitcher reads from the environment is the line's, the
//    calibration is pending under it, the game saves a frozen frame plan, and the line names the plan's
//    count by one key and, where it names a reference, the plan's. A plan that names its clock is a
//    wrapped scan's: the stitcher captures one pair and reads such a plan's stills from the recordings. A
//    plan that names no clock is a scan's from a start time: the stitcher takes its pairs from the stream
//    as they pass, so the line is opened where its stream begins at the plan's anchor (item 19) and
//    refused by name where it begins elsewhere. For this line a game that saves a frame
//    plan without its retained frames is opened where the start-up sees the launch solve; a line that
//    solves is opened for such a game under item 20's rule. It solves nothing, and it does not name the
//    control points' selection: that key, which item 12's table has for a line that solves, is refused on
//    it by name.
// 14. Every other launch, one that items 6 to 13 and 15 to 20 do not open, is refused by name, before
//    diagnostics, before GStreamer and before a game is claimed: a launch that wrote a game's
//    configuration and then ended at a refusal would leave the game
//    changed for nothing. A refused launch writes nothing of a game. It is not that it writes nothing at
//    all: the runtime's selection, which every launch but a cleanup makes first, creates the directory of
//    GStreamer's registry under the account's cache where it is not there yet.
//    Nothing thrown leaves the start-up's reading of a playback: whatever a reader throws before the game
//    is claimed is a refusal by name with the refusal's status (PlaybackRead).
// 15. The desktop's main window's line, where it plays (unit 30h, WindowLine.h). The window names two settings
//    of the calibration on every line it writes, and item 6 opens such a setting only by a table's line. The
//    two are lines of the playback's table (kOpenPlaybackSettings) and are asked a question of their own on
//    every line the start-up sees play, a scan's among them, because each is open only where naming it
//    changes nothing of the game that the configurator decides. The cameras' synchronization method
//    (`stitching.sync_method`): the method the launch resolves without the line's own word for it, the game's,
//    else the account's, else the baseline's. With another the configurator can drop a game's saved camera
//    roles and offsets and synchronize its cameras again, and the line is refused by name. The stitcher's
//    precision (`pipeline.hmstitcher.properties.high-bit-depth`): the mode the launch resolves without the
//    line's word, which is what the window's own Play names, the window loading its control from the saved
//    game. Where the mode is another, the precision the word gives is opened where nothing is compared (the
//    panorama alone, a mask of the first frame, a game that names no kept frame) or the frame the game's rink
//    mask keeps is of that precision, eight bits as ten (unit 30k), and refused over a kept frame of the
//    other precision, for which the configurator makes that mask again. Eight bits with
//    the stitched archive on the line is refused in the sinks' own words first. On a launch the start-up
//    sees calibrate both keys are asked by item 20's rules; on one it sees turn the saved output with
//    nothing calibrated (item 16) both are keys of the window's table (item 20) and are asked by this
//    item's rule, as on a line that plays: such a launch keeps its calibration. The AMD launcher reads neither key
//    on a line that plays: it synchronizes nothing there and stitches at ten bits whatever the line says.
//    What else the window's line holds is the items' above; amd_sides/WindowLine.py lists it word by word,
//    held to the window's source, in the places it reads, by a test.
// 16. A launch that turns the saved output goes on (unit 30c, TurnedLaunch.h): one whose rotation of the
//    stitched output is not the one the game's saved rink mask, stitched still and scoreboard corners are
//    of. The application's configurator drops them once the game is claimed, as on NVIDIA, by its record
//    of the rotation the last mask was made for and then by the saved output's own name; the start-up
//    reads the turn before that, by the configurator's rule (SeeTurn), as a member of what it sees of the
//    calibration (SeeCalibration). Program's line, and the panorama's with its mask, then make the mask
//    for the launch's output as item 12 makes a mask alone: in passes of its own where the mask is of a
//    selected time. The panorama's line without its mask calibrates nothing: it plays the turned panorama,
//    and the game is left without its mask, still and corners for the next Program launch to make the mask,
//    where the AMD launcher's stitched playback leaves the game as it was. Either way the launch writes
//    its game, so it is asked everything item 12 asks of a launch that calibrates, the closed table with
//    the option's two settings among its keys included. And by the turn's own name:
//    - an angle that six digits do not hold is refused on every line: the application's stitcher is given
//      six significant digits, as NVIDIA's is, and the AMD launcher's the angle itself (AngleNotNamed);
//    - a recording's replay on a launch that turns, whose recording is of the output the launch leaves;
//    - the detection benchmark, which plays a saved calibration and whose configurator would drop the
//      game's mask, still and corners for a measurement; and the stitching benchmark of such a game, whose
//      configurator would drop nothing: it would play the saved maps at the launch's angle, which no launch
//      of the one application has measured and the AMD launcher's benchmark does.
//    A scoreboard that is drawn or read at corners of the stitched output is asked as item 7 asks one of a
//    launch that makes its alignment (unit 30d): without the corners, which the turn retires with the
//    output they were chosen on, so that the cropper asks for them at its first picture, behind the
//    turned output's rink mask: into the sink that discards, under a preview, beside an archive and into
//    archives alone; in a managed run that page is played and refused as behind any calibration: played
//    under a preview where the turned output's rink mask is made in passes, and refused by name with no
//    preview and where the mask is made in the graph the line asks for. The
//    picture a paused run keeps for the layout's editor is kept on a launch that turns, Program's line
//    that makes its mask again and the panorama's line that makes none: until corners are chosen on the
//    turned output a pause keeps a description that says so, and no picture. Where the turn is made in a
//    graph the application keeps, under an output, the variable is refused by name (unit 30m): with an
//    archive or in a managed run as on any kept graph, and under a preview in a sentence of the turn's.
//    A rotation that was authorized while the game played, and neither published nor taken back, is read
//    as the configurator's settling reads the saved settings (SeeAuthorization). One nobody holds, its
//    process gone, is settled by the configurator when it loads the game, which gives back the corners the
//    authorization retired and takes the authorization out: such a game is opened. One whose process runs
//    is a desktop's that is turning the game now: a launch that would write that game is refused by name
//    (RotationInProgress). A line that makes a rink mask is such a launch where the saved output is of
//    another rotation and that rotation in progress keeps it: the mask the launch needs is its own
//    output's. Settings the settling would end the launch for are refused in its words. And an option's
//    text at one of the rotation's two keys that is no number to the application (`null`, `~`), which the
//    launcher's resolver reads as no rotation named, is refused in the application's reader's words.
// 17. An exported job goes on (unit 31g, JobLaunch.h): Program's line into archives in a managed run (item
//    8), with the job's flag, `--encode-job`, bare, wherever it stands: the line `hstream-job` writes into
//    a script that `hstream-finalize` runs. The AMD launcher's parser has no word for the flag, so the
//    reading of the line that every question above asks is made of the line without it, once every word of
//    the line is known for a playback's option or its value; the line itself is asked as main received it.
//    Under a manifest, on a line whose sinks are file encoders alone, the flag makes the application's
//    launch of a game that plays the managed run this call read, or narrower: it switches off sinks the
//    line has none of, and what a layer switched on of three elements' `show`, and keeps the pace's default
//    from a launch that has no preview. What would make the job another launch is held by the line's own
//    words and the environment, each refused by its name before the launcher's reading is looked at
//    (JobLineRefused): a benchmark's flag, the frames' materialization and a player scan's words beside
//    the job's; a sink that is no file encoder, or none; a Program archive on the panorama's line; no
//    manifest; a browser's watch.
//    A job is played of a game that plays, and of a game short of its rink mask alone where the mask is
//    of a selected time (unit 31j): the application makes that mask in passes of their own, which have
//    the sink that discards alone and no audio branch with the flag as without it, and the graph that
//    follows is the job's own. A managed run that calibrates (item 12) and a launch that turns the saved
//    output (item 16) go on without the flag, and a job at a rotation that turns the saved output is its
//    line's launch that turns: the stitched-only job plays the turned panorama, and Program's job makes
//    the turned output's mask in passes; a board either job would have no corners for behind those passes
//    is item 7's to refuse. With the flag no launch has played a job that calibrates while a
//    prompt's variable asks for its prompt, one that makes its alignment, one that frames a saved
//    alignment again (a pending view edit, unit 30g), one that calibrates in the graph it asks for, which
//    the application keeps or makes again, or one whose mask would be made again because the game keeps
//    its frame at another precision than the launch stitches at (item 18): each is refused by the job's
//    name, behind what the start-up sees of the calibration and asks of the precision, and before every
//    other question of a job (JobNotPlayedYet), which leans on no other question to keep them refused. A
//    job under the variable of the layout's editor is no line.
//    A job's scoreboard is its line's (item 7): a board drawn at saved corners and a board read with a
//    layout are played, and a job that reads a board keeps the readings' timeline, which its run publishes.
//    Corners nobody has chosen are answered, for a job of a game that plays, as on the line without the
//    flag (unit 31j): a detached run asks nobody, prompts disabled save the zeros, either with a layout in
//    use is refused before the claim, and with neither the selector's page opens at the job's first
//    picture. Behind a calibration (the mask's passes, a turn) no job has come to a first picture without
//    corners: with an operator to ask it is refused in the sentence of the page in a managed run, as its
//    line is, and run detached or with prompts disabled by the job's name, where the same line without the
//    flag goes on (item 7). No launch has played a job
//    with a scoreboard's camera (unit 31i plays the camera on a line that is no job's): it is refused by
//    the job's name (JobsScoreboardNotPlayed). The window's two settings on a job's line are item 15's.
//    Every other refusal of a job is its line's own without the flag.
//    The stitched-only job goes on too: the panorama's line into the stitched archive alone, in a managed
//    run. The launcher's parser takes no archive on that line, so its reading is made of the line without
//    the flag and without the stage's word, and the stage is put back on what it read; the questions of a
//    stitched playback are asked of that reading, and of Program's line's the four that an archive in a
//    managed run owes: the outputs' settings and the rink map's, which the sinks' side resolves behind the
//    claim, what the outputs do not write of the archive's sink, and the manifest's kind. Where a question
//    asks whether a line writes or shows, the stitched-only job writes.
// 18. The stitch's precision, on every line (unit 30k, StitchPrecision.h). The configurator stitches at eight bits
//    for eight-bit cameras under `auto`, for a game saved with the ten-bit box off and for a line that says so, and
//    the application plays such a launch; the AMD launcher stitches at ten bits whatever a game says. The question is
//    asked right behind what the launch calibrates. Two parts of it are asked of every line, a benchmark's too.
//    Settings under the launch's own that name the stitcher's precision another way than the configurator's key
//    (another spelling of the stitcher's typed property, which its bin and the sources' side read all the same, or
//    one of the stitcher's two private names) are refused by name, so that the start-up and the sources' side read
//    one precision of every launch that is opened. And a mode that names no mode is refused in the configurator's
//    sentence: the configurator ends every launch on one, a launch that turns the saved output or calibrates with
//    its game written by then. The rest is asked of every line but a benchmark's, which makes no mask. At eight
//    bits with the stitched archive on the line the launch is refused in the sinks' side's words: that archive is
//    the stitcher's ten-bit panorama's, and the sinks' side would refuse the first panorama once the game is
//    claimed. Where the line makes a rink mask of a selected time (a player scan's makes none) the frame the game
//    keeps of that mask is read from its manifest, under the launch's limits of a kept frame (KeptFrameFormat.h).
//    A frame over those limits is refused by name: the configurator would not load it and would make the mask
//    again under the same limits. A frame of another precision than the launch's (a game the launcher calibrated
//    keeps a ten-bit frame whatever its cameras) is one the configurator makes the mask again for, replacing the
//    kept frame: the launch is one the start-up sees make its mask, and item 12 opens and refuses it as such. The
//    cameras' depth under `auto` is read from the saved chapters' headers, only where the stitched archive or a
//    kept frame that reads hangs on it.
//    Left as they were: a kept frame that does not read for another reason than its limits, and the line whose
//    own word gives the precision another mode, which is item 15's.
//    A job's line (item 17) is asked it as every line is, behind what the job's own words refuse
//    (JobLineRefused) and before every other question of a job: the stitched-only job, whose one sink is the
//    stitched archive, is refused at eight bits in the sentence above; and a job whose game keeps the frame
//    of its rink mask at another precision is one the start-up sees make its mask, which is a job that
//    calibrates and is refused by the job's name with why (JobNotPlayedYet).
// 19. The line's remaining forms (unit 31h, LaunchForms.h). What no unit of the plan opens is refused by its
//    own name, with what to write in its place, in a second form of words (Refusal.h): "does not take WHAT:
//    WRITE". At the ending, for a line the start-up reads no playback of: a word of the AMD launcher's own
//    or of the NVIDIA application's, a letter one of the two option tables does not have, a question among
//    other words, what the two tables do not read alike, a line without its sources, a benchmark without a
//    time limit, a launch of no words (LineFormRefused, which is told how the two tables take a long option
//    by KindOf: a word neither knows stays a launch nobody plays, in its own words). And in the reading of
//    a playback's line: the sink that discards beside archives; a configuration root the environment
//    names that is neither the application's own directory nor a view of it, asked first (every file
//    under such a root is the program's own file of its name, and on a line that names no structural file
//    the root lacks none of the program's: ConfigurationRootAsked); a structural file named as no YAML;
//    and what the application would end the launch for itself once it has started or holds the game: a
//    configuration that is not completed, a memory profile that is none, two tiles with another batch
//    size, the video converter by an option, a start, a pace or a clip the launcher's main or the
//    application does not read, the sample application's tiled display on Program's line, the cropper's
//    own maps for its crop and its size, the output's rink map by settings that do not resolve on a line
//    that is not Program's, and the stitcher's own preview sink.
//    Five things the unit opens. `-f`, the forced calibration's letter, as a word of its own. The panorama's
//    own window, scaled (`--show-scaled` with a ratio above nought on the panorama's line with the render
//    sink, as the desktop writes it beside `--show`): the stitched monitor then has the size the
//    configurator writes for the ratio (ArchiveLaunch.h), and every other line with the option is named. On
//    a launch that calibrates in a graph the application keeps the scaled window is refused by name (unit
//    30m, ScaledWindowOnAKeptGraph): no launch has shown it on such a graph. A
//    launch under the launcher's runner variable: the application has one Program graph, plays, and says
//    one line with the start-up's record. A player scan of a turned output, at the rotation the game's
//    saved output is of. And the materialization of a frame plan that names no scan clock, where the
//    launch's stream begins at the plan's anchor (ScanLaunch.h).
//    The cameras (CameraRoles.h): where the application would find a game's cameras again once it holds
//    the game, because the roles the game saves were inferred and no record keeps them, a detection
//    benchmark, a player scan and a materialization are refused by the game's name; every other line goes
//    on, and the places of a calibration's frames are then not asked.
// 20. The desktop's main window's line, where it calibrates (unit 30i, WindowCalibration.h). The window
//    writes its settings on every line, whether the game has still to be calibrated or not, and item 12's
//    table is closed. A second table holds the window's settings that are no calibration's, for the lines the
//    window writes, Program's and the panorama's; a line that only retains a frame plan's frames is none of
//    them. A constant is open at the one value the window's source writes (the sound, switched on). A playing
//    setting, which no pass of a calibration reads, is open at every value the application's own reader
//    takes, and is read before the game is claimed, because the configurator reads some of them only once it
//    has written the game: the outputs' label, the pace, the tone, the camera's and the tracking's, the
//    detector's tiling with the batch's size it needs, the drawings, and the session's memory profile by its
//    three words. Two of them the application's own parsers refuse whatever the launch does, and those are
//    asked of every line this call opens for Program or for the panorama, whichever layer holds the value: a
//    path of the other backend's compiled detector that the detector's parser does not resolve, and a name of
//    the game in the play tracker's database that the private properties' parser refuses, where the launch
//    records nothing (ParsersRefuse). Three settings a calibration is made from have a rule each. The
//    cameras' synchronization method: where the launch synchronizes them, each of the three, of which a
//    launch has calibrated by the sound and by the automatic method, and the one launch by the sensors alone
//    ended in the stitching library's refusal for its recordings; where it keeps their offsets, the method
//    the launch resolves without the line's word. The stitch's precision: each mode, eight bits as ten, by
//    item 18's question of every line; left to this table is the stitched archive on a launch that calibrates
//    a game that saves no cameras yet, under the automatic mode, which item 18 leaves to the sinks' side
//    behind the claim: the chapters are found in the game's directory as the configurator will find them, and
//    one whose header says fewer than ten bits refuses the launch here, in the sinks' side's words. And the
//    renderer of the calibration's maps, each of the two. A camera framed by the rink map is item 12's
//    question (RinkFramingLaunch.h).
//    A solve from a saved frame plan without its retained frames is the Stitching Experiments dialog's own
//    first solve of a candidate whose frames a player scan selected. Where the plan records the wrapped
//    scan's clock, the stitcher plans the plan's stills as inputs it reads from the recordings where the
//    solve wants them, and that planning is asked before the game is claimed, with the stitching library's
//    own function (CalibrationLaunch.h, SavedSolveInputsRefused). Another clock is refused in the stitcher's
//    words; a plan that names no clock stays refused by name. A still's decode cannot be asked: one that
//    fails ends the launch once the game is written.
//    The scoreboard's settings are lines of this table too (unit 30n): Keep timeline's word, which the
//    window writes as `false` on every Program Play that writes no archive, and each control of the board
//    the operator can move (the scale, the two flips, the position, the display, the reading layout, the
//    rate, the generated graphic's two sides). Each is read as the configurator's mapping of the
//    scoreboard's settings reads it (Configurator::apply_scoreboard_perspective: the library's reader of
//    the readings' settings, and the mapping's own statements for the scale, the position and the flips,
//    written here a second time), where Program's line names one; the AMD launcher's resolvers are asked of
//    the same launch by item 12's scoreboard's question, ahead of the tables.
//    A launch that only turns the saved output (item 16) may name this table's keys beside the closed
//    table's (unit 30n): the window's Stitching Calibration mode with its Rotation control moved is such a
//    line. It is asked every playing setting, the memory profile and the renderer as a launch that
//    calibrates is, in a turn's words, because the configurator drops the saved rink mask, the still and the
//    corners of such a launch before it reads the tone; the window's constant is not asked of it: the
//    sound's switch there stays the closed table's, 0 or 1. The method and the precision its line names are
//    item 15's rule's, as on a line that plays, and that the method it resolves reads is asked here,
//    whichever layer holds it. An exported job that calibrates (item 17)
//    is refused by the job's name before either table is asked, but for the two that unit 31j opens, a job
//    whose rink mask is made in passes and Program's job that turns: a job that calibrates and is opened
//    may name this table's keys beside the closed table's (unit 30n: the recipe the window saves for a job
//    names the window's settings), and the sound's switch there is the closed table's, 0 or 1; everything
//    else here (a playing setting that does not read, the memory profile, the three rules, the two settings
//    the parsers refuse) is asked of a job's line as of any.
// docs/gpu-backend-one-application-plan.md, units 22 to 28, 29b, 30a, 30b, 30c, 30d, 30e, 30g, 30h, 30i, 30k, 30n,
// 31a, 31b, 31c, 31e, 31f, 31g, 31h and 31j.
#include "src/apps/hstream-cli/ApplicationStartup.h"

#include <glib.h>

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/gst-plugins/gst-rink-map/RinkMapOverlay.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/ConfigLayers.h"
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/ProcessDiagnostics.h"
#include "hstream/src/libs/common/StepTiming.h"
#include "hstream/src/libs/common/UserConfig.h"
#include "hstream/src/libs/common/utils.h"
#include "hstream/src/libs/gpu/AmdRuntime.h"
#include "hstream/src/libs/program/ProgramCalibration.h"
#include "hstream/src/libs/program/ProgramLaunchConfig.h"
#include "hstream/src/libs/program/ProgramOutputConfig.h"
#include "hstream/src/libs/program/ProgramRunner.h"
#include "hstream/src/libs/program/VideoConverterAmd.h"
#include "hstream/src/libs/publication/Publication.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/LiveStitchingGeneration.h"
#include "hstream/src/libs/stitching/StitchFrameTimeOverride.h"
#include "hstream/src/libs/stitching/StitchingReframe.h"
#include "hstream/src/libs/stitching/TransactionState.h"
#include "src/apps/hstream-cli/AmdPipelineOptions.h"
#include "src/apps/hstream-cli/InputPoll.h"
#include "src/apps/hstream-cli/PipelineRuntimeEnvironment.h"
#include "src/apps/hstream-cli/PipelineRuntimePaths.h"
#include "src/apps/hstream-cli/RunningExecutablePath.h"
#include "src/apps/hstream-cli/StitcherOnePassConfig.h"
#include "src/apps/hstream-cli/amd_sides/BenchmarkLaunch.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationLaunch.h"
#include "src/apps/hstream-cli/amd_sides/CameraRoles.h"
#include "src/apps/hstream-cli/amd_sides/EpochGate.h"
#include "src/apps/hstream-cli/amd_sides/JobLaunch.h"
#include "src/apps/hstream-cli/amd_sides/LaunchForms.h"
#include "src/apps/hstream-cli/amd_sides/PreviewSettings.h"
#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"
#include "src/apps/hstream-cli/amd_sides/PromptLaunch.h"
#include "src/apps/hstream-cli/amd_sides/ReaderAhead.h"
#include "src/apps/hstream-cli/amd_sides/RecordingLaunch.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"
#include "src/apps/hstream-cli/amd_sides/RinkFramingLaunch.h"
#include "src/apps/hstream-cli/amd_sides/ScanLaunch.h"
#include "src/apps/hstream-cli/amd_sides/ScoreboardCameraLaunch.h"
#include "src/apps/hstream-cli/amd_sides/ScoreboardLaunch.h"
#include "src/apps/hstream-cli/amd_sides/SettingsBesideAPreview.h"
#include "src/apps/hstream-cli/amd_sides/StartUpRecord.h"
#include "src/apps/hstream-cli/amd_sides/StitchPrecision.h"
#include "src/apps/hstream-cli/amd_sides/StitchedLaunch.h"
#include "src/apps/hstream-cli/amd_sides/TurnedLaunch.h"
#include "src/apps/hstream-cli/amd_sides/WindowLine.h"

// Xlib's call that says threads use it (X11/Xlib.h), declared here without the header: the header's macros
// take names this file has of its own.
extern "C" int XInitThreads(void);

namespace {
// What the launcher's cleaner asks of the file that includes it: the signal a stop came by, the handler
// that keeps it, and a status thrown as an exception. They are the launcher's, word for word.
static_assert(std::atomic<int>::is_always_lock_free, "Signal cancellation requires lock-free atomics");
std::atomic<int> interrupted{0};
void Stop(int signal) {
  // SIGINT is the desktop's graceful Stop. SIGTERM (including parent death)
  // always cancels, and a later SIGINT must never downgrade that cancellation.
  if (signal == SIGTERM)
    interrupted.store(signal, std::memory_order_relaxed);
  else {
    int running = 0;
    interrupted.compare_exchange_strong(running, signal, std::memory_order_relaxed);
  }
}
struct Failure : std::runtime_error {
  absl::Status status;
  explicit Failure(absl::Status value) : std::runtime_error(value.ToString()), status(std::move(value)) {}
};
void Status(const absl::Status& status) {
  if (!status.ok())
    throw Failure(status);
}
template <class T>
T Take(absl::StatusOr<T> result) {
  Status(result.status());
  return std::move(*result);
}
void Require(bool ok, const std::string& message) {
  if (!ok)
    throw Failure(absl::InvalidArgumentError(message));
}

// The game's claim and CleanStitching: the launcher's text, which it includes where this stood in it.
#include "src/apps/hstream-cli/AmdCleanStitching.inc"

hm::application::amd::StartUpRecord record;

// A word that asks the application about itself: its option table or its version.
bool IsAQuestion(const char* word) {
  for (const char* question : {"--help", "-h", "-?", "--help-all", "--help-gst", "--version", "-v", "--version-all"}) {
    if (std::strcmp(word, question) == 0)
      return true;
  }
  return false;
}

// Whether the command line asks a question the application answers without starting anything. It does when
// it is one of the three forms main answers through a seam's function, matched as main matches them, which
// that function then refuses for itself; or when every word of it is a question. One question word among
// others makes no question: an option takes the next word as its value whatever that word begins with, so
// `--label -v` names a run `-v`, and once the version is answered nothing asks a seam before the game is
// claimed. No option is named here, so an option that the application's table gains cannot open that again.
bool AsksAQuestion(int argc, char* argv[]) {
  if (argc == 2 && std::strcmp(argv[1], "--tensorrt-runtime-info") == 0)
    return true;
  if (argc == 3 &&
      (std::strcmp(argv[1], "--resolve-engine-path") == 0 || std::strcmp(argv[1], "--int8-sample-verify") == 0))
    return true;
  if (argc < 2)
    return false;
  for (int index = 1; index < argc; ++index) {
    if (!IsAQuestion(argv[index]))
      return false;
  }
  return true;
}

// Whether a word of the command line is one of the two cleanups, bare or spelled with a value: GLib takes
// a flag that is given one. The word counts wherever it stands, also where a parser would take it for
// another option's value: such a line is not let through to a second reading.
bool NamesACleanup(int argc, char* argv[]) {
  for (int index = 1; index < argc; ++index) {
    const std::string_view word = argv[index];
    for (const std::string cleanup : {"--clean", "--clean-from-control-points"}) {
      if (word == cleanup || word.substr(0, cleanup.size() + 1) == cleanup + "=")
        return true;
    }
  }
  return false;
}

// Whether a word of the command line asks the application to configure the game anew, which makes it clean
// the game by its own route: `--force-reconfigure`, bare or given a value, or its letter `f` in a word of
// letters. Like a cleanup's word it counts wherever it stands.
bool ForcesReconfiguration(int argc, char* argv[]) {
  for (int index = 1; index < argc; ++index) {
    const std::string_view word = argv[index];
    if (word == "--force-reconfigure" || word.substr(0, 20) == "--force-reconfigure=")
      return true;
    if (word.size() > 1 && word[0] == '-' && word[1] != '-' &&
        word.substr(0, word.find('=')).find('f') != std::string_view::npos)
      return true;
  }
  return false;
}

// Whether the launch captures the configurator's document. Only the program built to capture does that,
// configurator_guard_one, which compiles this side with the capture's definition as it compiles the
// application's own sources with it; and only where the launch is given the place for the document, which
// the application asks for once it has run the configurator.
bool Captures() {
#ifdef HSTREAM_CONFIGURATOR_GUARD
  const char* output = std::getenv("HSTREAM_CONFIGURATOR_GUARD_OUTPUT");
  return output && *output;
#else
  return false;
#endif
}

// A cleanup, from the diagnostics it starts to the claim it lets go: the launcher's main around its
// cleaner, for a launch that ends in the start-up. `options` is the launcher's reading of the command line:
// a valid cleanup, or the error of a line that holds a cleanup's word and that the parser turned down,
// which is said here as the launcher says it. The line is not read a second time: the launcher's parser
// would print its own usage for a help word, and the usage of this program is the application's.
int CleanUp(char* argv[], absl::StatusOr<hm::program::AmdPipelineOptions> options) {
  // The application starts its diagnostics after the start-up. A launch that ends in it has them from
  // here, under the launcher's name. Of the launcher's three GLib handlers a cleanup gets the one it
  // reaches, in the launcher's words: what this function says through g_printerr, where the diagnostics
  // are and what the runtime's selection found, goes into the log as well. A cleanup prints nothing through
  // g_print, and nothing it runs logs through GLib.
  hm::diagnostics::Initialize("hstream-cli", argv[0]);
  g_set_printerr_handler(+[](const gchar* message) {
    hm::diagnostics::Log("stderr", message ? message : "");
    if (message) {
      std::fputs(message, stderr);
      std::fflush(stderr);
    }
  });
  if (!hm::diagnostics::Directory().empty())
    g_printerr("HStream diagnostics: %s\n", hm::diagnostics::Directory().c_str());
  hm::application::amd::SayStartUpRecord();
  int result = 0;
  std::filesystem::path owned_game;
  std::string owned_token;
  int64_t cleanup_grace = 0, cleanup_poll = 0;
  try {
    const auto baseline = Take(hm::baseline_config::load());
    cleanup_grace = baseline.values["workflow"]["shutdown_timeout_seconds"].as<int64_t>() * 1000;
    cleanup_poll = baseline.values["workflow"]["poll_interval_ms"].as<int64_t>();
    const auto args = Take(std::move(options));
    CleanStitching(args, owned_game, owned_token);
  } catch (const std::exception& error) {
    hm::diagnostics::Log("amd-error", error.what());
    std::cerr << "hstream-cli: " << error.what() << '\n';
    result = interrupted ? 128 + interrupted : 1;
    try {
      hm::publication::CompletePipeline(false, 0);
    } catch (const std::exception& publication_error) {
      std::cerr << "hstream-cli could not record failed publication: " << publication_error.what() << '\n';
    }
  }
  hm::diagnostics::Finish(result);
  if (!owned_token.empty()) {
    const auto retired = hm::game_operation::RetireIsolatedChildren(cleanup_grace, cleanup_poll);
    const auto released = retired.ok() ? hm::game_operation::ReleaseLocal(owned_game, owned_token, true) : retired;
    if (!released.ok()) {
      std::cerr << released << '\n';
      result = result ? result : 1;
    }
    hm::game_operation::ForgetAuthorization(owned_game, owned_token);
  }
  return result;
}

// ---- The launch the application plays on AMD (unit 24) ----

// The options a stitched playback may be given, by their long names: the ten that take a value, which
// both option tables take one for, and the stage's flag. `--options` and `--cfg-file` aside, the two tables
// give no option of these a different kind; the three the application takes as a list are counted below.
// The rotation of the stitched output, `--stitch-rotate-degrees`, is one more (unit 30c): both tables read
// its number with the C library and write it, at six decimals, into the same two settings, behind every
// `--options` group. A line is one both read alike where the value is a plain decimal
// (turned::ReadRotationOption) and the option stands once.
constexpr const char* kPlaybackValues[] = {
    "game-id",
    "enable-sources",
    "enable-sinks",
    "start-time",
    "time-limit",
    "clip-end-time",
    "options",
    "settings-overlay",
    "output-label",
    "label"};
constexpr char kPlaybackStage[] = "stitching-calibration-only";
constexpr char kPlaybackRotation[] = "stitch-rotate-degrees";
// What a line that calibrates may hold beside those (unit 30a): two flags, which both tables take bare, and
// two values, which both take as text. `--stitching-calibration-with-ice-mask` makes the rink mask of the
// panorama alone, and the launcher's parser takes it only with the stage's flag; `--force-reconfigure`
// calibrates whatever the game holds, and so does its letter, `-f`, as a word of its own (unit 31h);
// `--stitch-frame-time` names the solve's reference, which the application reads as a time before it
// claims anything and the launcher hands to its reservation; `--clean-expected-invalidation-id` names the
// owner a pending calibration has to have.
constexpr const char* kCalibrationFlags[] = {"stitching-calibration-with-ice-mask", "force-reconfigure"};
constexpr const char* kCalibrationValues[] = {"stitch-frame-time", "clean-expected-invalidation-id"};
// The terminal progress screen, `--progress-ui`, and what a line says of it (unit 27): four flags, which
// both tables take bare, and four numbers, which both take as a value. The two tables do not read a number
// alike: the application's reads it with the C library, in whatever base it spells (`010` is eight there)
// and with a sign or a space before it; the launcher's parser reads decimal digits and nothing else. So a
// line is one both read alike only where each number is written in decimal digits with no nought before
// them, and is short enough for an `int`. What else the launcher's parser asks of them (the numbers' least
// values, the screen's options only with the screen, one of the two spellings of the lines) the
// application does not ask, and a line the launcher's parser turns down is no line here.
constexpr const char* kProgressFlags[] = {
    "progress-ui",
    "progress-ui-graph",
    "progress-ui-no-graph",
    "progress-ui-no-capture"};
constexpr const char* kProgressNumbers[] = {
    "progress-bar-lines",
    "progress-ui-lines",
    "progress-ui-refresh-ms",
    "progress-ui-start-threshold"};

// What a line with a render sink says of its preview (unit 28): three options that both tables take a value
// for, and the pace, which both take bare.
// `--ui-preview-windows` is a list of CHANNEL:WINDOW. The launcher's parser takes `program`, `stitched`,
// `source0`, `source1` and `source2`, a window's number in decimal digits that is not nought, each channel
// and each window once, and no empty entry. The application's table takes all of that alike; beyond it,
// it would take blanks around a name or a number and a camera of any number, which the launcher's parser
// turns down, and a line that parser turns down is no line here. `--ui-preview-active` is one of the
// channels' names or `none` for both, and has to name a channel with a window for both.
// `--render-window-id` is a number to both tables, each of which reads it with GLib's own reader; it is
// held to decimal digits with no nought before them, as the progress screen's numbers are, which is how
// the desktop writes a window's number.
constexpr const char* kPreviewValues[] = {"ui-preview-windows", "ui-preview-active", "render-window-id"};
constexpr char kPreviewWindow[] = "render-window-id";
constexpr char kPreviewPace[] = "render-realtime";
// `--show` (unit 30e), which both tables take bare: the launcher's parser takes it only with the render sink
// among the line's sinks, and the application switches every sink of a render type on for it
// (CalibrationLaunch.h, ShowSwitchesAnotherSink). The desktop and the Stitching Experiments dialog say it
// on every line that has a preview.
constexpr char kPreviewShow[] = "show";
// `--show-scaled=RATIO` (unit 31h), the panorama's own window, RATIO times the larger camera's picture and
// fitted to the panorama's shape: both tables read the ratio with GLib's reader of a decimal number, so
// every spelling is read alike. It is taken with a ratio above nought on the panorama's line with the render
// sink, which is how the desktop writes it where it cannot embed a window, beside `--show`; any other line
// with it is refused by name (LaunchForms.h, ShowScaledLineRefused).
constexpr char kScaledWindow[] = "show-scaled";

bool PlainNumber(std::string_view text) {
  if (text.empty() || text.size() > 9 || (text.size() > 1 && text[0] == '0'))
    return false;
  return std::all_of(text.begin(), text.end(), [](char digit) { return digit >= '0' && digit <= '9'; });
}

// Whether every word of the line is one of those options or the value of one, in a form both readers take
// alike: `--name=value`, `--name value`, the stage's flag bare, `-g`, `-s` or `-t` before its value,
// `-t=value`, which both readers rewrite alike, and `-f`, bare. Anything else is no such line: another
// option, a group of letters, a letter with its value attached, a word that stands alone, and `--`, which
// ends the options.
// A value that stands as a word of its own does not begin with a dash: both tables would take such a word
// for the value, but a line that holds an option's word in a value's place is not one to open on that
// (`--label --force-reconfigure`); a value that begins with one is written `--name=value`.
// The game, the sinks and the sources are each named, once. The launcher's parser reads a line without
// its sources as the saved cameras; the application's table enables a source only where the option names
// its type, and the structural file's sources are off: the two would differ on the sources, so the line
// names them.
bool IsAPlaybackLine(int argc, char* argv[]) {
  int games = 0, sinks = 0, sources = 0, rotations = 0;
  for (int index = 1; index < argc; ++index) {
    const std::string_view word = argv[index];
    std::string_view name;
    bool has_value = false;
    if (word.substr(0, 2) == "--") {
      name = word.substr(2, word.find('=') == std::string_view::npos ? word.npos : word.find('=') - 2);
      has_value = word.find('=') != std::string_view::npos;
      bool flag =
          name == kPlaybackStage || name == "benchmark-stitching-only" || name == kPreviewPace || name == kPreviewShow;
      for (const char* progress : kProgressFlags)
        flag = flag || name == progress;
      for (const char* calibration : kCalibrationFlags)
        flag = flag || name == calibration;
      // A recording's replay may be required of a line, by a flag both tables take bare (RecordingLaunch.h).
      for (const char* recording : hm::application::amd::kRecordingFlags)
        flag = flag || name == recording;
      // The detection benchmark's flag, which both tables take bare (BenchmarkLaunch.h, unit 31c).
      flag = flag || name == hm::application::amd::kDetectionBenchmarkFlag;
      // The materialization's flag, which both tables take bare (ScanLaunch.h, unit 31f).
      flag = flag || name == hm::application::amd::scan::kMaterializationFlag;
      // The job's flag, which the application's table takes bare (JobLaunch.h, unit 31g). The launcher's
      // table has no such word: its reading is made of the line without the flag.
      flag = flag || name == hm::application::amd::kJobFlag;
      if (flag) {
        if (has_value)
          return false;
        continue;
      }
      bool number = name == kPreviewWindow;
      for (const char* progress : kProgressNumbers)
        number = number || name == progress;
      const bool rotation = name == kPlaybackRotation;
      bool known = number || rotation;
      for (const char* value : kPlaybackValues)
        known = known || name == value;
      for (const char* value : kPreviewValues)
        known = known || name == value;
      for (const char* value : kCalibrationValues)
        known = known || name == value;
      // The structural file a line may name, which both tables take as a file's name (RecordingLaunch.h).
      for (const char* recording : hm::application::amd::kRecordingValues)
        known = known || name == recording;
      // A player scan's five options (unit 31f, ScanLaunch.h): two that both tables take a number for, held
      // to decimal digits as the screen's numbers are, and three that both take a value for.
      for (const char* scans : hm::application::amd::scan::kScanNumbers)
        if (name == scans)
          number = known = true;
      for (const char* scans : hm::application::amd::scan::kScanValues)
        known = known || name == scans;
      // The panorama's own window, scaled (unit 31h): a ratio, in any spelling.
      known = known || name == kScaledWindow;
      if (!known)
        return false;
      if (number) {
        // The number where it stands: behind the `=`, or as the next word.
        const std::string_view text =
            has_value ? word.substr(word.find('=') + 1) : std::string_view(index + 1 < argc ? argv[index + 1] : "");
        if (!PlainNumber(text))
          return false;
      }
      if (rotation) {
        // The angle where it stands, as a plain decimal; a negative one is written behind the `=`, as every
        // value that begins with a dash is.
        const std::string_view text =
            has_value ? word.substr(word.find('=') + 1) : std::string_view(index + 1 < argc ? argv[index + 1] : "");
        if (!hm::application::amd::turned::ReadRotationOption(text) || ++rotations > 1)
          return false;
      }
    } else if (word == "-f") {
      // The forced calibration's letter (unit 31h): a flag to both tables, with no value behind it.
      continue;
    } else if (word == "-g") {
      name = "game-id";
    } else if (word == "-s") {
      name = "start-time";
    } else if (word == "-t") {
      name = "time-limit";
    } else if (word == "-c") {
      // The structural file's letter, before its value (RecordingLaunch.h).
      name = "cfg-file";
    } else if (word.substr(0, 3) == "-t=") {
      name = "time-limit";
      has_value = true;
    } else {
      return false;
    }
    games += name == "game-id";
    sinks += name == "enable-sinks";
    sources += name == "enable-sources";
    // The next word is the option's value.
    if (!has_value && (++index >= argc || argv[index][0] == '-'))
      return false;
  }
  return games == 1 && sinks == 1 && sources == 1;
}

// How the two option tables take a long option of a playback's line, by its name without the dashes: bare,
// with a value, or with a number both have to read alike. It says what the tables above say, as
// IsAPlaybackLine reads them, for the reading that names a line's remaining forms (LaunchForms.h,
// LineFormRefused): a word this does not know is no word of a line to that reading, which then names
// nothing of it, so a word a unit gives IsAPlaybackLine and not this is refused as it was before.
hm::application::amd::forms::Takes KindOf(std::string_view name) {
  using hm::application::amd::forms::Takes;
  const auto among = [&](const auto& names) {
    return std::any_of(std::begin(names), std::end(names), [&](const char* known) { return name == known; });
  };
  if (name == kPlaybackStage || name == "benchmark-stitching-only" || name == kPreviewPace || name == kPreviewShow ||
      among(kProgressFlags) || among(kCalibrationFlags) || among(hm::application::amd::kRecordingFlags) ||
      name == hm::application::amd::kDetectionBenchmarkFlag ||
      name == hm::application::amd::scan::kMaterializationFlag || name == hm::application::amd::kJobFlag)
    return Takes::kBare;
  if (name == kPreviewWindow || among(kProgressNumbers) || among(hm::application::amd::scan::kScanNumbers))
    return Takes::kNumber;
  if (name == kPlaybackRotation || name == kScaledWindow || among(kPlaybackValues) || among(kPreviewValues) ||
      among(kCalibrationValues) || among(hm::application::amd::kRecordingValues) ||
      among(hm::application::amd::scan::kScanValues))
    return Takes::kValue;
  return Takes::kNoWord;
}

// Whether the line asks for the stitching benchmark, the application's `--benchmark-stitching-only`: a bare
// flag of a playback line (IsAPlaybackLine), which the launcher's parser reads as a stitched playback.
bool AsksForTheStitchingBenchmark(int argc, char* argv[]) {
  for (int index = 1; index < argc; ++index)
    if (std::string_view(argv[index]) == "--benchmark-stitching-only")
      return true;
  return false;
}

// Whether the line says `--show`, a bare flag of a playback line (IsAPlaybackLine).
bool SaysShow(int argc, char* argv[]) {
  for (int index = 1; index < argc; ++index)
    if (std::string_view(argv[index]) == "--show")
      return true;
  return false;
}

// Why a game is none the start-up reads a launch for, or nothing where it is one: a directory under the
// games' root, as the application will name it without the first run's preferences, whose saved settings,
// where it has any, are one bounded file that reads as a map. A game without settings is a new game, which
// the application calibrates (unit 30a). Read without a lock and without creating anything.
std::optional<std::string> NoGameToRead(const std::string& game_id) {
  YAML::Node account(YAML::NodeType::Map);
  if (const auto snapshot = hm::user_config::load_snapshot(); snapshot.ok())
    account = snapshot->values;
  const auto root = hm::user_config::game_root(account);
  const std::filesystem::path game = (root.ok() ? *root : std::filesystem::path("/games")) / game_id;
  std::error_code ignored;
  if (!std::filesystem::is_directory(game, ignored))
    return "a game that is not there: " + game_id + " is no directory under the games' root";
  const std::filesystem::path settings = hm::game_storage::StatePath(game, "config.yaml");
  if (!std::filesystem::exists(std::filesystem::symlink_status(settings, ignored)))
    return std::nullopt;
  const std::string unread =
      "calibrating: the saved stitching calibration of " + game_id + " is not complete (settings that cannot be read)";
  const auto text = hm::stitching::read_bounded_regular_file_no_follow(settings, 4 * 1024 * 1024, "game settings");
  if (!text.ok())
    return unread;
  try {
    if (!YAML::Load(*text).IsMap())
      return unread;
  } catch (const std::exception&) {
    return unread;
  }
  return std::nullopt;
}

// Why a saved calibration that says it is complete is none the launch is opened for, or nothing: it names
// no owner. The application's reservation and the launcher's both fence a calibration by its owner, and a
// complete one without is a state no program leaves.
std::optional<std::string> CompleteWithoutOwner(const hm::application::amd::ProgramLaunch& launch) {
  try {
    const YAML::Node ui = launch.saved["hstream_ui"];
    const YAML::Node calibration =
        ui.IsDefined() && ui.IsMap() ? ui["stitching_calibration"] : YAML::Node(YAML::NodeType::Undefined);
    if (!calibration.IsDefined() || !calibration.IsMap())
      return std::nullopt;
    const YAML::Node status = calibration["status"];
    if (!status.IsDefined() || !status.IsScalar() || status.as<std::string>() != "complete")
      return std::nullopt;
    const YAML::Node owner = calibration["invalidation_id"];
    hm::program::ProgramCalibrationRequest request;
    request.invalidation_id = owner.IsDefined() && owner.IsScalar() ? owner.as<std::string>() : std::string();
    if (request.invalidation_id->empty() ||
        !hm::program::ValidateProgramCalibrationSelection(launch.saved, request).ok())
      return "calibrating: the saved stitching calibration of " + launch.game.filename().string() +
          " is not complete (no owner)";
  } catch (const std::exception&) {
    return "calibrating: the saved stitching calibration of " + launch.game.filename().string() +
        " is not complete (settings that cannot be read)";
  }
  return std::nullopt;
}

// The application's own configuration directory: `configs` of its runtime root (PipelineApp.cpp), in a tree
// as it is built or installed.
std::filesystem::path ApplicationsConfigs() {
  return hm::pipeline_internal::select_runtime_paths(
             hm::pipeline_internal::running_executable_path(nullptr).value_or(std::filesystem::path()),
             std::filesystem::current_path())
             .root /
      "configs";
}

// Whether the structural file a line that names none is given is one file for both readers, where nothing
// names the configuration's directory. The launcher takes `ds_hockey_app_config.yaml` of that directory
// (hm::baseline_config::resolve_root); the application takes `configs/ds_hockey_app_config.yaml` of its
// runtime root (PipelineApp.cpp). In a tree as it is built or installed the two are one file: the directory
// is found from the program's own place, by the files, and what is found there in a tree as it is built can
// be a view of the tree made of links (a test's runfiles), in which every link stands for the program's own
// file. So the file's identity is asked alone, and one file under two directories is one launch.
// A root the environment names (HM_CONFIG_ROOT) is a directory somebody chose and is asked as a whole,
// before this, where the reading of a playback begins (unit 31h, LaunchForms.h, ConfigurationRootAsked).
bool OneStructuralFile() {
  const auto launchers = hm::baseline_config::resolve_root();
  if (!launchers.ok())
    return false;
  const std::filesystem::path theirs = *launchers / "ds_hockey_app_config.yaml";
  const std::filesystem::path ours = ApplicationsConfigs() / "ds_hockey_app_config.yaml";
  std::error_code failed;
  const bool same = std::filesystem::equivalent(theirs, ours, failed);
  return same && !failed;
}

// Why the process cannot be prepared for a launch's preview as the AMD launcher prepares its own, in the
// launcher's words, or nothing where it can: what the environment says of a preview that draws into no
// window, a GL platform that is not EGL, and for a window the launch names a window system that is not
// X11. A variable that is set to nothing is not set.
std::optional<std::string> PreviewNotPrepared(const hm::program::AmdPipelineOptions& launch) {
  // In the name of the line it is: Program's, or a stitched playback's under a window (unit 29b).
  const std::string refuses =
      std::string(launch.calibration_only ? "a stitched playback" : "a Program launch") + " the AMD launcher refuses: ";
  const auto environment = hm::application::amd::ReadPreviewEnvironment();
  if (!environment.ok())
    return refuses + std::string(environment.status().message());
  const auto another = [](const char* variable, const char* value) {
    const char* set = std::getenv(variable);
    return set && *set && std::strcmp(set, value) != 0;
  };
  if (another("GST_GL_PLATFORM", "egl"))
    return refuses + "AMD Program preview requires GST_GL_PLATFORM=egl";
  if (!environment->offscreen && (launch.window || !launch.preview_windows.empty()) && another("GST_GL_WINDOW", "x11"))
    return refuses + "AMD Program preview in an X11 window requires GST_GL_WINDOW=x11";
  return std::nullopt;
}

// What the start-up says of a playback's line it has read: nothing where the line goes on; the words of a
// thing the application does not do yet; or a form of a line that the application does not take and no unit
// opens, which is said in the second form of words, with what to write instead (Refusal.h, LaunchForms.h).
// Made of either, so that a question's answer is returned as the question gives it.
struct Said {
  std::string unsupported;
  std::optional<hm::application::amd::forms::NotTaken> not_taken;
  Said(std::string words) : unsupported(std::move(words)) {}
  Said(const char* words) : unsupported(words) {}
  Said(hm::application::amd::forms::NotTaken form) : not_taken(std::move(form)) {}
  bool GoesOn() const {
    return unsupported.empty() && !not_taken;
  }
};

// What the start-up makes of a launch that may be a playback the application plays on AMD: nothing where
// the line is none, so that it is refused as any other launch is; else what it says of the line, which goes
// on where that is nothing. The two playbacks are the stitched panorama alone (unit 24: the line has the
// stage's flag) and Program (unit 25: it has not). Program is played into the sink that discards, or
// into its archives (unit 26).
std::optional<Said> Playback(int argc, char* argv[], const absl::StatusOr<hm::program::AmdPipelineOptions>& read) {
  if (!IsAPlaybackLine(argc, argv))
    return std::nullopt;
  // A configuration root the environment names (unit 31h, LaunchForms.h), asked first and once: the
  // application's own directory, by the directory's identity, or a view of it, every file under the root
  // the program's own file of its name. A structural file the line names is held to the root just below,
  // so the root is settled before it. The desktop always names the root to its runner (HStreamWindow.cpp),
  // and computes it apart from the file: in an installation both are one directory; in a build tree the
  // root is the directory the baseline is found in first, usually a link to the source tree's, which is one
  // directory and costs nothing here; under the build tool's test runner it is the desktop's runfiles'
  // `configs`, a directory of links to a part of the program's files, which is walked once. The record
  // keeps what the question opened and read.
  const bool named_root = [] {
    const char* root = std::getenv("HM_CONFIG_ROOT");
    return root && *root;
  }();
  if (named_root) {
    const auto asked = hm::application::amd::forms::ConfigurationRootAsked(
        std::getenv("HM_CONFIG_ROOT"),
        ApplicationsConfigs(),
        !hm::application::amd::StructuralFilesNamed(argc, argv).empty());
    record.root_asked = hm::application::amd::StartUpRecord::RootAsked{asked.directories, asked.entries};
    if (asked.refused)
      return *asked.refused;
  }
  // A structural file the line names is the one the launch reads anyway, or the line is refused by name:
  // another file, and two files, which the launcher's parser turns down (RecordingLaunch.h).
  if (const auto file =
          hm::application::amd::StructuralFileNotRead(hm::application::amd::StructuralFilesNamed(argc, argv)))
    return *file;
  // And it is named by a name the application reads as YAML (unit 31h): the application takes a name that
  // ends in neither `.yaml` nor `.yml` for a text file of the sample application's.
  if (const auto name = hm::application::amd::forms::StructuralFileNameIsNoYaml(
          hm::application::amd::StructuralFilesNamed(argc, argv)))
    return *name;
  // A stitched playback under a window (unit 29b): what such a line may not hold is refused by its name,
  // from the line's own words, before the launcher's reading, which turns some of these lines down.
  if (const auto refused = hm::application::amd::StitchedPreviewLineRefused(argc, argv))
    return *refused;
  // The panorama's own window, scaled (unit 31h): asked of the line's own words as well, because the
  // launcher's parser turns the option down on a line that is not the panorama's. What goes on is the
  // panorama's line with the render sink and a ratio above nought.
  if (const auto scaled = hm::application::amd::forms::ShowScaledLineRefused(argc, argv))
    return *scaled;
  // An exported job (unit 31g): what a line with the job's flag may not hold is refused by its name, from
  // the line's own words and the environment, before the launcher's reading, which is of the line without
  // the flag.
  if (const auto refused = hm::application::amd::JobLineRefused(argc, argv))
    return *refused;
  if (!read.ok())
    return std::nullopt;
  // A detection benchmark's line is read from here on as the stitched playback's, which is the stage the
  // application plays for it, or is no line (BenchmarkLaunch.h, unit 31c).
  const auto line = hm::application::amd::ReadAsItsPlayback(*read);
  if (!line)
    return std::nullopt;
  const hm::program::AmdPipelineOptions& launch = *line;
  // The launcher's reading: a playback into the sink that discards, alone, or Program into its archives
  // (the Program archive, the 4K copy, the mobile copy, the stitched archive: any of them and no other
  // sink), with no window.
  static const std::set<std::string> kArchives{
      "ENCODE_FILE", "ENCODE_PROGRAM_4K_FILE", "ENCODE_PROGRAM_MOBILE_FILE", "ENCODE_STITCHED_FILE"};
  // A render sink is Program's preview (unit 28), or on a stitched playback's line the stitched monitor
  // (unit 29b). What stands beside it is what a line without one may hold, or nothing: the sink that
  // discards alone, or on Program's line archives alone.
  const bool renders = launch.sinks.count("RENDER") != 0;
  std::set<std::string> beside = launch.sinks;
  beside.erase("RENDER");
  const bool discards = beside == std::set<std::string>{"FAKE"};
  const bool archives = !beside.empty() && !launch.calibration_only &&
      std::includes(kArchives.begin(), kArchives.end(), beside.begin(), beside.end());
  const bool alone = renders && beside.empty();
  // The stitched-only job (unit 31g, JobLaunch.h): the panorama's line into the stitched archive alone, in a
  // managed run. The launcher's parser takes no archive on that line, so its reading was made of the line
  // without the stage's word, and the stage put back (StartUp).
  const bool stitched_job = launch.calibration_only && !renders &&
      beside == std::set<std::string>{"ENCODE_STITCHED_FILE"} && hm::application::amd::IsTheStitchedOnlyJob(argc, argv);
  // A job's line, either of them: Program's into archives, or the stitched-only job's.
  const bool job = hm::application::amd::LineHoldsTheJobsFlag(argc, argv);
  // A player scan's line (unit 31f, ScanLaunch.h): one scan to both programs, in a scan's line's own words,
  // read from here on as Program's line into the sink that discards is, and played as the panorama's stage
  // with the detector and the saved rink mask. A line with one of a scan's options that is no such line is
  // none.
  const bool scans = hm::application::amd::scan::IsAScansLine(argc, argv, launch);
  const bool of_a_scan = launch.player_scan_output || launch.player_scan_reference ||
      launch.player_scan_playback_start || launch.player_scan_interval_ms || launch.player_scan_frame_count;
  // And the line that only retains the frames a scan selected (unit 31f, ScanLaunch.h): the panorama's line
  // of a calibration under its owner, with the materialization's flag, in that line's own words.
  const bool materializes = hm::application::amd::scan::IsAMaterializationsLine(argc, argv, launch);
  // The sink that discards beside archives (unit 31h): it adds nothing to such a launch, and the sets a
  // line may name are closed, so the set is named with what to write. A scan's line and a materialization's
  // name their one sink by their own rules.
  if (!of_a_scan && !launch.materialize_selected_frames)
    if (const auto set = hm::application::amd::forms::SinkSetRefused(launch.sinks, launch.calibration_only))
      return *set;
  // A window, the desktop's channels and the pace are a preview's: the launcher's parser takes none of them
  // without the render sink. The four options of a line that calibrates are read below (unit 30a).
  if ((!discards && !archives && !alone && !stitched_job) || (launch.materialize_selected_frames && !materializes) ||
      (of_a_scan && !scans) || launch.benchmark_stitching || launch.benchmark_detection)
    return std::nullopt;
  // The stitching benchmark without a time limit is no line (unit 31h): the application's own test of a
  // benchmark's line ends such a launch once its diagnostics are started. It is named where a line's
  // remaining forms are, with the detection benchmark's, which the launcher's parser turns down.
  if (AsksForTheStitchingBenchmark(argc, argv) && !launch.limit)
    return std::nullopt;
  // A replay is required of Program's line alone (RecordingLaunch.h): a stitched playback replays nothing.
  if (launch.require_telemetry_replay && launch.calibration_only)
    return std::nullopt;
  // The environment. A calibration a desktop left pending is completed where the variable says 1; the
  // launcher takes that value alone for the request and the application anything but 0, so any other value
  // is no line. The calibration's owner in the environment is the launcher's fence and not the
  // application's, which takes the owner from its line alone and drops an inherited one: a line with the
  // variable is one both read alike only where `--clean-expected-invalidation-id` names the same owner, as
  // a desktop's line does. A managed run publishes what it wrote and is Program's, which publishes its
  // archives or, for the telemetry alone, its database (RecordingLaunch.h reads the run's manifest for
  // which), or the stitched-only job's (JobLaunch.h). A runner of the launcher's that the environment
  // names (HSTREAM_AMD_PROGRAM_RUNNER) chooses between the launcher's two Program graphs, and the
  // launcher refuses a name that is neither (program/ProgramRunner.h). The application has one graph:
  // the launch is played whatever the variable holds, a job's among them, and says one line of it with
  // the start-up's record (unit 31h, LaunchForms.h).
  // A scan's line is asked for neither variable (unit 31f): a scan belongs to no calibration run, and the
  // application takes the calibration's three variables out of its environment before anything reads them,
  // as the launcher's scan does (ScanLaunch.h, kCalibrationVariables). Its game is read as with none of the
  // three set. And a scan is no managed run.
  const char* pending = scans ? nullptr : std::getenv("HSTREAM_CALIBRATION_PENDING");
  const bool completion_asked = pending && std::strcmp(pending, "1") == 0;
  if (pending && *pending && std::strcmp(pending, "0") != 0 && !completion_asked)
    return std::nullopt;
  if (const char* owner = scans ? nullptr : std::getenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
      owner && (!launch.expected_invalidation || *launch.expected_invalidation != owner))
    return std::nullopt;
  if (std::getenv("HSTREAM_JOB_MANIFEST") && ((launch.calibration_only && !stitched_job) || scans))
    return std::nullopt;
  // Nor a benchmark's line that is to leave the picture a paused run shows for the scoreboard's layout: for
  // that the application pauses its pipeline at a pause of the process and holds the frame its preview
  // presents, and no benchmark has been played so. Nor a player scan's line or a materialization's (unit
  // 31f): neither has been played with the variable. Nor a job's (unit 31g): a job has no preview whose
  // picture to keep, the exported script does not take the variable out of its environment, and no job has
  // been played with it. On a playback's line the variable is read below, behind what the start-up sees of
  // the calibration (ScoreboardLaunch.h, unit 30d).
  if (hm::application::amd::ReadLayoutFrameVariable() &&
      (AsksForTheStitchingBenchmark(argc, argv) || read->benchmark_detection || scans || materializes || job))
    return std::nullopt;
  // What the line leaves out. The start is `playback.start_seconds` of the launch's configuration for
  // both readers and a limit is none for both; the structural file has to be one file for both. A root the
  // environment names was asked above; where nothing names the root and the two files differ, the launch is
  // no line.
  if (!named_root && !OneStructuralFile())
    return std::nullopt;
  // The game: a directory whose settings, where it has any, read. One without settings is a new game.
  if (const auto none = NoGameToRead(launch.game))
    return *none;
  // Either line: the launch as the AMD launcher would resolve it, read without writing anything.
  const auto resolved = hm::application::amd::ResolveProgramLaunch(launch);
  // In the name of the line it is.
  const char* const line_is = scans ? "a player scan"
      : materializes                ? "a materialization"
      : launch.calibration_only     ? "a stitched playback"
                                    : "a Program launch";
  if (!resolved.ok())
    return std::string(line_is) + " whose settings do not resolve: " + std::string(resolved.status().message());
  // What the AMD launcher's own benchmark would end the launch for, in its words (BenchmarkLaunch.h).
  if (read->benchmark_detection)
    if (const auto refused = hm::application::amd::DetectionBenchmarkNotRun(*resolved))
      return *refused;
  if (const auto unowned = CompleteWithoutOwner(*resolved))
    return *unowned;
  // The launch's rotation of the stitched output (unit 30c). One that the launcher's resolver refuses ends
  // the launch in the launcher's words: a value that is no number, a key of the stitcher's own that names
  // another angle. And an angle that six digits do not hold is refused on every line, with the angle the
  // application's stitcher would be given for it.
  {
    const auto angle = hm::application::amd::turned::AngleOf(*resolved);
    if (!angle.ok())
      return "a launch the AMD launcher refuses: " + std::string(angle.status().message());
    if (const auto unnamed = hm::application::amd::turned::AngleNotNamed(*angle))
      return *unnamed;
    // An option's text at one of the rotation's two keys that is no number to the application, `null` or
    // `~`: the launcher's resolver has read it as no rotation named, and the application's reader ends the
    // launch for it behind the claim, on a line that plays as on one that turns.
    if (const auto text = hm::application::amd::turned::RotationOptionIsNoNumber(*resolved))
      return "a launch the application refuses once the game is claimed: " + *text;
  }
  // Two options of the line that name one setting, or of which one names a setting below the other's: the
  // launcher's resolver, which every reading here is made with, and the application apply a line's options
  // in two orders, and such a pair can make two documents of one line.
  if (const auto twice = hm::application::amd::LineOptionsNameOneSettingTwice(*resolved))
    return *twice;
  // A line's sinks and sources are named by its two options alone: the application applies the line's
  // other options after it has switched the sections by those two, so one that names a section's switch or
  // type would make a sink or a source that nothing here saw.
  // A benchmark's line, the stitching benchmark's or the detection benchmark's: the application shapes its
  // pipeline with a function of its own after everything of the launch, and a benchmark makes no calibration.
  const bool benchmark = AsksForTheStitchingBenchmark(argc, argv) || read->benchmark_detection;
  // A player scan's line is shaped the same way, by the application's function for a scan (unit 31f).
  // And so is a materialization's, whose function goes through the scan's whole.
  if (const auto switched =
          hm::application::amd::LineNamesItsSinksOrSources(*resolved, benchmark, scans || materializes))
    return *switched;
  // `--show` (unit 30e): the application switches on every sink of a render type for it, and the line has
  // `RENDER` among its sinks, or the launcher's parser turned it down. Refused where the word would switch
  // on a sink the line does not name. A scaled window above nought (unit 31h) switches them on as the word
  // does, and the desktop writes both.
  if (SaysShow(argc, argv) || launch.show_scale)
    if (const auto another = hm::application::amd::ShowSwitchesAnotherSink(*resolved))
      return *another;
  // The sample application's timed remake of its pipeline: refused on every line, whichever layer names it.
  // A benchmark's line is asked of its pipeline as the application's own shaping leaves it, which sets the
  // timer to nought.
  if (const auto remade = hm::application::amd::PipelineMadeAgainOnATimer(*resolved, benchmark, scans || materializes))
    return *remade;
  // What the application ends a launch for itself, once it has started or holds the game (unit 31h,
  // LaunchForms.h), asked here of the launch as it resolves, in the words of the program that says each: a
  // configuration that is not completed; a memory profile that is none; two tiles with another batch size;
  // the video converter by an option; the launch's times, as the launcher's main asks them of every line
  // but a scan's and a detection benchmark's and as the application reads them; on Program's line the sample
  // application's tiled display, which the application switches off itself on every other; and the
  // stitcher's own preview sink, which only a layer below the line can ask for.
  {
    namespace forms = hm::application::amd::forms;
    if (const auto incomplete = forms::ConfigurationNotCompleted(*resolved))
      return *incomplete;
    if (const auto profile = forms::MemoryProfileIsNone(*resolved))
      return *profile;
    if (const auto tiles = forms::TilesWithAnotherBatch(*resolved))
      return *tiles;
    if (const auto converter = forms::ConverterByAnOption(*resolved))
      return *converter;
    if (const auto times = forms::PlaybackTimesRefused(*resolved, launch, !scans && !read->benchmark_detection))
      return *times;
    const bool programs = !launch.calibration_only && !benchmark && !scans && !materializes;
    if (const auto tiled = forms::TiledDisplaySwitchedOn(*resolved, programs))
      return *tiled;
    if (const auto sink = forms::StitchersPreviewSinkAsked(*resolved, !launch.preview_windows.empty()))
      return *sink;
  }
  // What the line names of the calibration's own (unit 30a). A reference that is no time is the
  // application's own parser's to refuse, after it has started its diagnostics: refused here first. An
  // owner the line names has to be the saved calibration's: both programs fence a calibration by its owner
  // once they hold the game, in the stitching library's words, and a line that names another owner, or one
  // where the game has none, is a request for a calibration that is no longer the game's.
  if (launch.saved_stitch_time) {
    try {
      (void)hm::stitch_frame_time_to_nanoseconds(*launch.saved_stitch_time);
    } catch (const std::exception&) {
      return "a calibration's reference that is no time (--stitch-frame-time " + *launch.saved_stitch_time + ")";
    }
  }
  if (launch.expected_invalidation) {
    std::string owner;
    try {
      owner = hm::get_node_value(resolved->saved, "hstream_ui.stitching_calibration.invalidation_id", std::string());
    } catch (const std::exception&) {
    }
    if (owner != *launch.expected_invalidation)
      return "a calibration another owner holds: the line names the owner " + *launch.expected_invalidation +
          " and the saved calibration of " + launch.game + (owner.empty() ? " has none" : " has " + owner) +
          " (Stitching invalidation was superseded)";
  }
  // What the start-up sees of the calibration the launch makes (unit 30a): the application calibrates a
  // game that is new, pending, short of a file or of its mask, and one the line asks it to, into the sink
  // that discards, into archives, under a preview and under the stitched monitor (unit 30b), a view edit
  // and a calibration under its prompts among them (unit 30g). What of a calibration is not played yet is
  // refused by name (CalibrationOfALaterPart): saved maps that do not fit a launch whose solve is not its
  // layers', a saved frame plan on a line of another count or reference or without its retained pictures. A
  // scoreboard that a calibration or a turn would leave without its corners is asked below, as a launch
  // without them (ScoreboardLaunch.h, unit 30d). And of the turn (unit 30c): whether the launch's rotation
  // is another than the one the game's saved output is of.
  // The line is filled by name, a member a statement, as the scoreboard's line below: units add a member to
  // it, and a value given by its position would compile in another member's place.
  hm::application::amd::CalibratingLine calibrating;
  calibrating.calibration_only = launch.calibration_only;
  calibrating.with_mask = launch.calibration_with_mask;
  calibrating.forced = launch.force_reconfigure;
  calibrating.sinks = launch.sinks;
  calibrating.reference = launch.saved_stitch_time;
  calibrating.start_ns = launch.start;
  calibrating.owner = launch.expected_invalidation;
  calibrating.benchmark = benchmark;
  calibrating.detection = read->benchmark_detection;
  calibrating.scan = scans;
  calibrating.materializes = materializes;
  calibrating.paced = launch.realtime;
  calibrating.job = job;
  auto seen = hm::application::amd::SeeCalibration(*resolved, calibrating, completion_asked);
  if (!seen.ok())
    return std::string(line_is) + " whose settings do not resolve: " + std::string(seen.status().message());
  // The stitch's precision (unit 30k), on every line: the configurator stitches at eight bits where the cameras are
  // eight-bit under `auto`, where the game was saved with the ten-bit box off and where the line says so, and the
  // application plays an eight-bit stitch. What of it is the start-up's (StitchPrecision.h): the switch under
  // another name than the configurator's key, in a layer under the launch's own, is refused by name on every line, a
  // benchmark's too: the stitcher's bin and the sources' side would read it, and the configurator would not. A mode
  // that names no mode is refused on every line in the configurator's sentence, which the configurator would say
  // once the game is claimed. The stitched archive is the ten-bit panorama's: at eight bits the sinks' side would
  // refuse the first panorama, once the game is claimed, and the launch is refused here in those words. And where
  // the game's rink mask is of a selected time, the frame it keeps is of the precision of the stitch that made it:
  // the configurator makes the mask again, in passes of their own, for a kept frame of another precision than the
  // launch's (a game the AMD launcher calibrated keeps a ten-bit frame whatever its cameras), and that pass replaces
  // the kept frame and the mask's files. Such a launch is one the start-up sees make its mask, from here on: what
  // follows opens of it what a launch that makes its mask is opened for, and refuses the rest by its own words. A
  // kept frame over the limits the launch's settings give one is refused by name: the configurator would make the
  // mask again for a frame it does not load, under the same limits. The one launch left to a later question is the
  // line whose own word gives the precision another mode than the launch has without it: the window's rule, below,
  // holds that word to the kept frame and refuses the launch by name.
  const bool masked_by_its_state = seen->masks;
  if (const auto precision = hm::application::amd::PrecisionNotPlayed(*resolved, calibrating, &*seen))
    return *precision;
  // The precision's question has made the launch one that makes its mask: the game keeps its mask's frame at
  // another precision than the launch stitches at (StitchPrecision.h).
  const bool masks_for_another_precision = seen->masks && !masked_by_its_state;
  // A benchmark plays a saved calibration and makes none. The application's configurator ends the stitching
  // benchmark for a game whose calibration is not complete, once the game is claimed and before it writes
  // (Configurator::prepare_stitching_benchmark); it asks that of the stitching benchmark alone, and a
  // detection benchmark's stitcher only loads. Where the start-up sees the launch calibrate, either line is
  // refused here first, by the game's name; for what the start-up does not see, the configurator's refusal
  // stands behind this one for the stitching benchmark, and nothing of the configurator's for the detection
  // benchmark.
  if (seen->Calibrates() && benchmark)
    return std::string(read->benchmark_detection ? "the detection benchmark" : "the stitching benchmark") +
        " of a game that would be calibrated first: " + launch.game + " (" + seen->why +
        "): the benchmark plays a saved calibration";
  // Nor is a benchmark opened where the game's record or its saved output's name is of another rotation
  // than the launch's (unit 30c). The detection benchmark is the stitched playback's stage: its
  // configurator would drop the saved rink mask, the stitched still and the corners for a measurement. The
  // stitching benchmark's configurator asks for the saved stitching and its rule of the rotation is not
  // called (Configurator::prepare_stitching_benchmark): it would drop nothing, and the benchmark would play
  // the saved maps at the launch's angle, which no launch of the one application has measured; the AMD
  // launcher measures such a game.
  if (seen->turns && benchmark) {
    if (read->benchmark_detection)
      return "the detection benchmark of a game whose saved output it would turn: " + launch.game + " (" + seen->why +
          "): the benchmark plays a saved calibration and leaves its game as it is";
    return "the stitching benchmark of a game whose record or saved output is of another rotation than the "
           "launch's: " +
        launch.game + " (" + seen->why + "): the one application does not measure such a game yet";
  }
  // A job is played of a game that plays; of a game short of its rink mask alone where the mask is of a selected
  // time, which the application makes in passes of their own that discard, with the flag as without it; and at a
  // rotation that turns the saved output, as its line turns it (units 31g and 31j, JobLaunch.h). A managed run
  // that calibrates (unit 30b) goes on without the job's flag. No launch with the flag has played a job that
  // calibrates while a prompt's variable asks for its prompt, one that makes its alignment, one that frames a
  // saved alignment again (a pending view edit, unit 30g), one that calibrates in the graph it asks for, kept or
  // made again, or one whose mask is made again only for the precision of the frame the game keeps (above): each
  // is refused by the job's name, here, before every other question of the calibration, the prompts' and the view
  // edit's own among them, so that what another unit opens of those lines opens no job. Nor is Program's job
  // opened for a mask the application would not make: where the stitcher's own switch of the mask is off in the
  // launch's settings, the job the start-up sees make its mask would make none.
  if (job) {
    hm::application::amd::JobsCalibration of_the_job;
    of_the_job.solves = seen->solves;
    of_the_job.reframes = seen->reframes;
    of_the_job.in_its_own_graph = seen->in_its_own_graph;
    of_the_job.masks = seen->masks;
    // The stitcher's own switch of the mask, as the configurator asks it of its pipeline
    // (StitcherOnePassConfig.h): the start-up takes a mask to be made by the game's state and the mask's time,
    // and with that switch off, by whichever layer, the application makes no pass and no mask. On the
    // panorama's stage the application writes the switch itself, by the line's own word for the mask
    // (StitchingCalibrationMode.h), and no layer's value decides.
    of_the_job.stitcher_makes_no_mask =
        !launch.calibration_only && !hm::StitcherCalibratesFieldMask(resolved->Restored().values["pipeline"]);
    of_the_job.for_another_precision = masks_for_another_precision;
    of_the_job.why = seen->why;
    const auto asked = hm::application::amd::PromptsTheEnvironmentAsksFor();
    for (const auto& [asks, variable] :
         {std::pair<bool, const char*>{asked.leveling, hm::application::amd::kLevelingPromptVariable},
          {asked.crop, hm::application::amd::kCropPromptVariable},
          {asked.paint, hm::application::amd::kPaintPromptVariable}})
      if (asks)
        of_the_job.prompted += (of_the_job.prompted.empty() ? "" : ", ") + std::string(variable);
    if (const auto yet = hm::application::amd::JobNotPlayedYet(launch.game, of_the_job))
      return *yet;
  }
  // A scan reads a saved calibration too, and makes none (unit 31f): where the start-up sees the launch
  // calibrate, as Program's line of the same game would, or the saved maps are of another canvas, the scan
  // is refused here by the game's name and in the application's own sentence, which the application says
  // only once its configurator has had the game. What the start-up does not see is the application's to
  // end there. A launch of another rotation than the saved output's turns that output (unit 30c): the
  // configurator drops the saved mask once the game is claimed, whether the line then makes one or not, so a
  // scan of such a launch is refused the same way, with the two angles. A scan at the rotation the saved
  // output is of is scanned (unit 31h).
  if (scans)
    if (const auto first = hm::application::amd::scan::ScanNeedsACalibration(*resolved, seen->Writes(), seen->why))
      return *first;
  // A materialization (unit 31f): the stitcher's own preconditions, asked of the saved game before the claim
  // (the stitcher's owner is the line's, the calibration is pending under it, the game saves a frozen frame
  // plan), and the plan's count and reference as the line names them (ScanLaunch.h). Behind them the line
  // is the panorama's line of a calibration under its owner, and is asked what such a line is.
  if (materializes)
    if (const auto refused = hm::application::amd::scan::MaterializationNotRun(
            *resolved, launch, std::getenv("HSTREAM_CALIBRATION_INVALIDATION_ID")))
      return *refused;
  // A managed run is one whose manifest is named: a name that is empty is none, as the launcher and the
  // publication read it (RecordingLaunch.h).
  const char* manifest = std::getenv("HSTREAM_JOB_MANIFEST");
  if (const auto later =
          hm::application::amd::CalibrationOfALaterPart(*resolved, calibrating, *seen, manifest && *manifest))
    return *later;
  // A view framed again in the graph the launch asks for, over four real corners of the view it replaces
  // (unit 30m's second part, CalibrationLaunch.h): what reads them with the board off and on the panorama's
  // line, which is the cropper's picture for the layout's editor and the stitcher's untoned corners. A board
  // in use on Program's line was answered above, by unit 30n's sentence.
  if (const auto corners = hm::application::amd::CornersOfTheViewReplaced(
          *resolved, calibrating, *seen, hm::application::amd::ReadLayoutFrameVariable()))
    return *corners;
  if (scans) {
    // A scan's line (unit 31f): what its options and overlay name, the settings the two programs read in
    // two places, the recording it reads and does not replay, and the model cache its report names the
    // compiled detector by (ScanLaunch.h). None of Program's questions is its own: its graph has neither
    // the tracker, the play tracker nor the cropper, and the launcher's admission is Program's.
    if (const auto refused = hm::application::amd::scan::ScanNotRun(*resolved))
      return *refused;
  } else if (!launch.calibration_only) {
    // The cropper's own property maps for its crop and its size (unit 31h, LaunchForms.h): the launcher
    // reads its crop there and never a size, and the application's cropper would be built of another size
    // than its sinks take, or not at all.
    if (const auto maps = hm::application::amd::forms::CropperMapsNamed(*resolved))
      return *maps;
    // A job's scoreboard (units 31g and 31j, JobLaunch.h): a job plays no scoreboard's camera, which is
    // refused by the job's name, ahead of the scoreboard's own question below. Everything else of a job's
    // scoreboard is that question's (unit 30d). Of a game that plays it is the answer of the line without
    // the flag: a board drawn at saved corners and one read with a layout are played, and what the job does
    // at its first picture without corners is answered by the environment it runs in. Behind its mask's
    // passes or a turn that question refuses a job whose board has no corners with nobody to ask, by the
    // job's name, which it asks of no line without the flag.
    if (job)
      if (const auto board = hm::application::amd::JobsScoreboardNotPlayed(*resolved))
        return *board;
    // A camera framed by the rink map on a launch that makes its alignment (unit 30b): the map is of the
    // alignment the launch replaces, and no load of it succeeds behind the solve (RinkFramingLaunch.h). The
    // same camera behind a view framed again was asked above, with the view edit's other questions.
    if (seen->solves)
      if (const auto framed = hm::application::amd::RinkFramingOverANewAlignment(*resolved, seen->why))
        return *framed;
    // What is refused of a Program launch whatever the state of its calibration.
    if (const auto refused = hm::application::amd::ProgramNotPlayedWhateverItsCalibration(*resolved))
      return *refused;
    if (archives)
      if (const auto refused = hm::application::amd::ProgramArchivesNotWritten(*resolved, launch.sinks))
        return *refused;
    if (renders)
      if (const auto refused = hm::application::amd::ProgramPreviewNotShown(*resolved))
        return *refused;
    // What the line asks of a recording (RecordingLaunch.h): a replay it requires, what the launch itself
    // records, and a managed run's kind. What the launch's own layer says of its recording is kept there
    // for model preparation.
    if (const auto refused = hm::application::amd::RecordingLaunchNotPlayed(*resolved, launch, archives))
      return *refused;
    // Beside a preview and the sink that discards, what no launch has played of a recording
    // (RecordingLaunch.h): a replay, a managed run, and a telemetry directory the launch names.
    if (renders)
      if (const auto refused = hm::application::amd::RecordingNotPlayedBesideAPreview(*resolved, discards))
        return *refused;
    // Beside a preview and the sink that discards, what no launch has played of the settings a line without
    // a preview plays since unit 31b (SettingsBesideAPreview.h): a camera framed by the rink map and a
    // detector that passes frames by.
    if (renders)
      if (const auto refused = hm::application::amd::SettingsNotPlayedBesideAPreview(*resolved, launch.sinks))
        return *refused;
  } else {
    // The panorama's line: the application reads the replay's selection and the planned camera's launch of
    // every line once the game is claimed, and ends the launch where one does not read.
    if (const auto unread = hm::application::amd::PanoramaLineReadsNoRecording(*resolved))
      return *unread;
    // The stitched-only job writes an archive and its run publishes it. The sinks' side resolves two things
    // when it makes the archive's sink, behind the claim: the launcher's outputs' settings
    // (`runtime.amd.output`), which the archive's keyframe interval and bounds are read from, and the rink
    // map's (`output.rink-map`), by which the archive's output draws the game's map where they turn it on
    // (ArchiveRinkMap.h). Settings either resolver refuses are refused here first, in its words, as Program's
    // line's are (ProgramLaunch.h); the outputs' are asked of every line above, as the launcher's main asks
    // them (unit 31h, PlaybackTimesRefused), and answer there. What the outputs do not write of the
    // archive's sink is refused as of a Program line's archives: the sinks' side reads neither a container
    // nor a profile and relies on this question. Then the manifest's kind, as of Program's line.
    if (stitched_job) {
      if (const auto outputs = hm::program::ResolveProgramOutputConfig(resolved->configuration); !outputs.ok())
        return "a stitched-only job whose outputs' settings do not resolve: " +
            std::string(outputs.status().message());
      if (const auto map = hm::rink_map::ResolveSettings(resolved->configuration.values); !map.ok())
        return "a stitched-only job whose rink map's settings do not resolve: " + std::string(map.status().message());
      if (const auto refused = hm::application::amd::ProgramArchivesNotWritten(*resolved, launch.sinks))
        return *refused;
      if (const auto refused = hm::application::amd::RecordingLaunchNotPlayed(*resolved, launch, true))
        return *refused;
    }
  }
  // The output's rink map by settings that do not resolve, on a line that is not Program's (unit 31h): the
  // launcher resolves them for Program alone, where Program's line is asked in the launcher's words; the
  // application resolves them for every graph that is no pass of a mask, once the graph is made.
  if (scans || launch.calibration_only)
    if (const auto map = hm::application::amd::forms::RinkMapSettingsOfAnotherLine(*resolved))
      return *map;
  // A stitched playback under a window (unit 29b): its render sink is the stitched monitor, and what the
  // render sink's own section may not name is what Program's preview may not.
  if (renders && launch.calibration_only)
    if (const auto refused = hm::application::amd::StitchedPreviewNotShown(*resolved))
      return *refused;
  // Whether the application keeps the graph this launch calibrates in (unit 30m, CalibrationLaunch.h). The
  // outputs of such a graph are its own and nothing is refused for them; what no launch has played on a
  // kept graph is refused by name, each by its own question: with an archive on the line or in a managed
  // run a view framed again and a calibration that is asked a prompt, and the panorama's own window, scaled,
  // here, and the scoreboard's page under an output and the layout's variable with an archive or in a
  // managed run, below.
  const bool keeps = hm::application::amd::TheCalibrationKeepsItsGraph(*resolved, calibrating, *seen);
  // A view framed again, and a calibration that is asked a prompt, on a kept graph. The second part of unit
  // 30g plays both under outputs where the graph that calibrated is made again and where the calibration is
  // made in passes, and the second part of unit 30m under a preview alone on a kept graph: the stitched
  // monitor on the panorama's line, which is the desktop's calibration mode of a new game as shipped, and
  // Program's preview. With an archive on the line, alone or beside a preview, and under a preview in a
  // managed run each stays refused by its own name. (A managed run into the sink that discards has no output
  // on its graph and is asked nothing here, as before.)
  // Two launches there are not among what that part plays, and asked a prompt under an output each is
  // refused under a preview too, in a sentence of its own: one that turns the saved output, and one that
  // makes its alignment where its settings resolve four real corners of its scoreboard.
  const bool archived_or_managed = archives || stitched_job || (renders && manifest && *manifest);
  if (const auto kept = hm::application::amd::ViewEditOrPromptOnAKeptGraph(
          *resolved, *seen, archived_or_managed, keeps, archives || renders || stitched_job))
    return *kept;
  // The panorama's own window, scaled (unit 31h), on a kept graph. Unit 31h's launches of the window play a
  // game that needs nothing made, and unit 30m's launches of a kept graph's monitor name no ratio. On a
  // graph the application makes again the window is the second graph's, and the line goes on.
  // The window is a preview with no archive and no manifest, so the question above is asked of it first: a
  // launch there that is asked a prompt and turns the saved output, or makes its alignment over four real
  // corners, is told that prompt's sentence; every other launch under the window is told the window's, a
  // prompted one that does neither and the layout's variable on a turn among them.
  if (const auto scaled =
          hm::application::amd::ScaledWindowOnAKeptGraph(*resolved, launch.show_scale && *launch.show_scale > 0, keeps))
    return *scaled;
  // A scoreboard (unit 30d, ScoreboardLaunch.h), on both lines: a launch that would end at its first
  // picture behind the claim, an exported job whose board has no corners behind a calibration with nobody
  // to ask, the selector's page on a graph the application keeps under an archive or a preview (unit 30m)
  // and behind a calibration in a managed run that has no preview or calibrates in the graph it asks for,
  // the picture a paused run keeps for the layout's editor on a
  // launch that calibrates in a kept graph with an archive on the line or in a managed run, a value of that
  // variable that is no directory, and the directory of the readings' timeline. A
  // launch the start-up sees make its alignment, frame it again (unit 30g) or turn the saved output (unit
  // 30c), is asked without the corners the game has saved: the configurator retires them with the output
  // they were chosen on, and Program then asks for them at its first picture; behind a view framed again
  // unit 30n plays the selector's page, and a launch with nobody to ask was refused above. A player scan's
  // graph (unit 31f) has no cropper either: it draws no board and asks for no corners, and is asked as the
  // panorama's line is. Three
  // members are the board's own camera's (unit 31i, ScoreboardCameraLaunch.h): whether the launch writes an
  // archive or shows a preview, where the line says it plays from, and whether the launch frames a saved
  // alignment again, behind which no launch has played a camera. Two are the kept graph's (unit 30m):
  // whether the launch calibrates in a graph the application keeps with an archive or a preview on it,
  // which the page is asked by, and whether it does with an archive on it or in a managed run, which the
  // layout's variable is asked by. The variable is asked by the first of the two as well, together with
  // whether the launch turns: a turn in a kept graph under a preview keeps no picture either. And together
  // with whether the launch makes its alignment, a member of its own: a new alignment in a kept graph under
  // a preview keeps none where the launch's settings resolve four real corners of its scoreboard.
  // Four are the page's and the job's behind a calibration: whether the launch is a managed run's, in which
  // that page is refused but where the line has the render sink and the calibration is made in passes, each
  // a member of its own (unit 30n plays the window's first Play of a new game and its Play behind a saved
  // view edit, which are such runs, and unit 30d's fourth part a turn whose rink mask is of a selected time,
  // which is made in passes too); and whether the line holds the job's flag, by which a job with nobody to
  // ask is.
  // Four are a new alignment's in the launch's own graph: whether the start-up sees one, whether the
  // configurator takes the saved output out of its document ahead of it, why the launch calibrates, and
  // whether the launch is of the one form a launch has shown to keep that output's corners, for the
  // sentences that refuse one over four real corners of the output the launch replaces.
  // The line is filled by name, member by member: all but two of its members are truth values (where the
  // line plays from and why the launch calibrates are not), and a value given by position can land in
  // another member unseen.
  hm::application::amd::ScoreboardLine board;
  board.calibration_only = launch.calibration_only || scans;
  board.calibrates = seen->Calibrates();
  board.retires_corners = seen->solves || seen->reframes || seen->turns;
  board.managed = manifest && *manifest;
  board.preview = renders;
  board.in_passes = (seen->solves || seen->masks || seen->reframes) && !seen->in_its_own_graph;
  board.turns = seen->turns;
  board.outputs = archives || renders || stitched_job;
  board.start_ns = launch.start;
  board.reframes = seen->reframes;
  board.solves = seen->solves;
  board.kept_under_outputs = keeps && (archives || renders || stitched_job);
  board.job = job;
  board.kept_archived_or_managed = keeps && archived_or_managed;
  board.solves_in_its_own_graph = seen->solves && seen->in_its_own_graph;
  board.retires_the_saved_output_first = seen->retires_the_saved_output_first;
  board.why = seen->why;
  board.shown_to_keep_the_saved_output = seen->shown_to_keep_the_saved_output;
  if (const auto refused = hm::application::amd::ScoreboardLaunchNotOpened(*resolved, board))
    return *refused;
  // A rotation the game's settings hold as authorized while the game played (unit 30c), read as the
  // configurator's settling reads the saved settings. One nobody holds is settled when the configurator
  // loads the game, which only gives back: such a game is opened. One whose process runs is a desktop's
  // that is turning the game now, and a launch that would write that game is refused. Settings the
  // settling would end the launch for are refused in its words.
  {
    const auto authorization = hm::application::amd::turned::SeeAuthorization(*resolved);
    if (!authorization.ok())
      return "a rotation of the stitched output whose authorization does not read: " +
          std::string(authorization.status().message());
    if (const auto progress =
            hm::application::amd::turned::RotationInProgress(*resolved, *authorization, seen->Writes()))
      return *progress;
  }
  // A solve runs Hugin's tools: one that is not found would end the launch behind the claim. And it is
  // solved from a number of frame pairs that both programs have to read as one number.
  if (seen->solves) {
    if (const auto tool = hm::application::amd::SolveToolMissing(resolved->Restored().values))
      return *tool;
    // A line that only retains a plan's frames looks for no control points, and the application asks for
    // no matcher's model on it.
    if (!materializes)
      if (const auto model = hm::application::amd::SolveMatcherModelMissing(resolved->Restored().values))
        return *model;
  }
  // The stitching library's four switches: a solve and a reframe both refuse a value they do not know where
  // they begin, and by then the application has written the game: the calibration reserved, or the request
  // staged under a new owner.
  if (seen->solves || seen->reframes)
    if (const auto unknown =
            hm::application::amd::SolveSwitchUnknown(resolved->Restored().values, /*reframes=*/!seen->solves))
      return *unknown;
  if (seen->solves)
    if (const auto counted = hm::application::amd::FrameCountReadTwoWays(*resolved))
      return *counted;
  // The two variables a desktop sets for a calibration, held to the settings as both programs hold them.
  if (seen->Calibrates())
    if (const auto variable = hm::application::amd::CalibrationVariablesConflict(*resolved))
      return *variable;
  // What every opened line is asked before its game is claimed, because any line may calibrate (a stale
  // game is the configurator's to find): what its options and overlay name, the launcher's own checks
  // before its drop, and what an AMD side would refuse of each pipeline the launch can make.
  const auto configs = hm::baseline_config::resolve_root();
  if (!configs.ok())
    return std::string("a launch whose configuration's directory is not found: ") +
        std::string(configs.status().message());
  if (const auto refused = hm::application::amd::CalibratingLaunchNotOpened(
          *resolved, calibrating, *configs, seen->Calibrates(), seen->turns && !seen->Calibrates()))
    return *refused;
  // The desktop's main window's line (unit 30h): the two settings of the calibration that the window names on
  // every line it writes are open on a line that plays where naming them changes nothing the configurator
  // decides. The cameras' synchronization method, where it is the method the launch resolves without the
  // line's word; the stitcher's precision, where its mode is, or, where the operator moved it, where no kept
  // frame is of another precision than the line gives (WindowLine.h): eight bits by the line's own word is
  // held to the kept frame as ten is (unit 30k). A launch the start-up sees calibrate was asked for both
  // just above, by the window's table of such a line (unit 30i, WindowCalibration.h), the line at the game's
  // own mode over a kept frame of another precision among them (the precision's question, above); one it
  // sees turn the saved output with nothing calibrated (unit 30c) keeps its calibration and is asked here,
  // both keys being lines of the window's table on such a line too (unit 30n).
  if (const auto window = hm::application::amd::WindowLineNotPlayed(*resolved, calibrating, *seen))
    return *window;
  // Behind what the line may name: this unit opens no solve that a changed choice asks for, a matcher or a
  // filter of the control points that is not the saved calibration's own, and a count that is not the one
  // the configurator saves for a reference by the line. The configurator would refuse such a launch once
  // the game is written, or make an alignment whose mask it cannot publish. Nor a solve that could not
  // replace the output the game has saved.
  if (const auto choice = hm::application::amd::ChoiceIsNotTheSavedCalibrations(*resolved, calibrating, *seen))
    return *choice;
  if (const auto count = hm::application::amd::CountIsNotTheSavedGames(*resolved, calibrating, *seen))
    return *count;
  if (const auto kept = hm::application::amd::SolveCannotReplaceTheSavedOutput(*resolved, calibrating, *seen))
    return *kept;
  // What the saved calibration binds a launch to, which the configurator refuses once the game is claimed:
  // its capture's reference and playback start, its owner on a forced line or one of another reference,
  // and the game's own reference.
  if (const auto bound = hm::application::amd::SavedCalibrationBindsAnother(*resolved, calibrating, *seen))
    return *bound;
  // Whether the application keeps the camera roles the game saves (unit 31h, CameraRoles.h). Where it would
  // find the cameras again once it holds the game, the lines that read saved cameras and prepare none are
  // refused by the game's name: a detection benchmark, a player scan and a materialization. Every other
  // line goes on, the stitching benchmark among them, which gathers its cameras without a writer.
  const auto cameras = hm::application::amd::cameras::SeeSavedRoles(*resolved, launch.force_reconfigure);
  if (!cameras.ok())
    return std::string(line_is) + " whose recordings cannot be listed: " + std::string(cameras.status().message());
  if (read->benchmark_detection || scans || materializes) {
    using hm::application::amd::cameras::Reader;
    const Reader reader = read->benchmark_detection ? Reader::kDetectionBenchmark
        : scans                                     ? Reader::kPlayerScan
                                                    : Reader::kMaterialization;
    if (const auto found = hm::application::amd::cameras::ReadsCamerasFoundAgain(*cameras, launch.game, reader))
      return *found;
  }
  // Where the calibration's frames are in the recording, for a game whose cameras are saved: the question
  // that opens the recording's chapters, so the last of them. Two questions before it read a chapter's
  // header and no more of it: the precision's of every line, under `auto` where the stitched archive or a
  // kept frame hangs on the cameras' depth (unit 30k), and the window's table's, for the stitched archive on
  // a game that saves no cameras yet (unit 30i). It counts the frames behind the saved offsets, so it is not
  // asked where the cameras are found again: the launch then synchronizes them anew, as it does for other
  // source starts.
  if (!cameras->found_again)
    if (const auto outside = hm::application::amd::CalibrationFrameOutsideRecording(*resolved, calibrating, *seen))
      return *outside;
  // A preview: the process's environment as the launcher reads it before it starts GStreamer.
  if (renders)
    if (const auto unprepared = PreviewNotPrepared(launch))
      return *unprepared;
  // The launch goes on. Whether it asks for its scoreboard's corners at its first picture is kept for the
  // selection's watch (SelectionWatch.h).
  record.asks_at_first_picture = hm::application::amd::AsksAtTheFirstPicture(*resolved, board);
  // And whether its scoreboard is the board's own camera, for the sources' side's count at the cropper
  // (unit 31i, CropperPairs.h). The panorama's line and a scan's have no cropper and decode no camera.
  record.scoreboard_camera =
      !board.calibration_only && hm::application::amd::HasScoreboardCamera(resolved->configuration);
  return std::string();
}

// Playback, with nothing thrown past it: the start-up reads the launch and the game with the launcher's and
// the stitching library's readers, and one that throws where it has no status to give (a file system's
// call, a parser) would end the process with no refusal said. Whatever is thrown before the game is claimed
// is a refusal by name, with the refusal's status.
std::optional<Said> PlaybackRead(int argc, char* argv[], const absl::StatusOr<hm::program::AmdPipelineOptions>& read) {
  try {
    return Playback(argc, argv, read);
  } catch (const std::exception& error) {
    return std::string("a launch that could not be read before its game is claimed: ") + error.what();
  } catch (...) {
    return std::string("a launch that could not be read before its game is claimed");
  }
}

// What the launcher gives a launch with a preview before GStreamer starts (AmdPipelineApp.cpp), for a
// launch the start-up has opened: the pictures are imported through EGL, which GStreamer's GL does not
// choose for an X11 window by itself; a launch that draws into no window makes none, on the display the
// preview's side opens for it; a window the launch names is an X11 window, also in a session of another
// window system; and Xlib is told that threads use it. The record keeps that the launch draws.
void PrepareThePreview(const hm::program::AmdPipelineOptions& launch) {
  g_setenv("GST_GL_PLATFORM", "egl", TRUE);
  const auto environment = hm::application::amd::ReadPreviewEnvironment();
  if (environment.ok() && environment->offscreen) {
    g_setenv("GST_GL_WINDOW", "surfaceless", TRUE);
    g_setenv("GST_GL_API", "gles2", TRUE);
  } else if (launch.window || !launch.preview_windows.empty()) {
    g_setenv("GST_GL_WINDOW", "x11", TRUE);
  }
  XInitThreads();
  record.draws = true;
}

// `--time-limit` as the AMD command line gives it: seconds, or hours, minutes and seconds.
uint64_t time_limit_ns = 0;

gboolean TakeTimeLimit(const gchar*, const gchar* value, gpointer, GError** error) {
  try {
    const uint64_t time = hm::hhmmss_to_nanoseconds(value);
    if (time == 0 || time > static_cast<uint64_t>(INT64_MAX)) {
      g_set_error_literal(
          error,
          G_OPTION_ERROR,
          G_OPTION_ERROR_BAD_VALUE,
          time == 0 ? "Time limit must be positive" : "Time exceeds the signed video clock");
      return FALSE;
    }
    time_limit_ns = hm::hhmmss_to_nearest_nanoseconds(value);
    return TRUE;
  } catch (const std::exception& problem) {
    g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE, "Invalid --time-limit: %s", problem.what());
    return FALSE;
  }
}
} // namespace

const hm::application::amd::StartUpRecord& hm::application::amd::StartUpKept() {
  return record;
}

void hm::application::amd::SayStartUpRecord() {
  // The installed libraries can lack what a pipeline needs. Say when they are in use, so that a later
  // failure has its cause beside it, in the launcher's words.
  for (const auto& note : record.runtime_notes)
    g_printerr("AMD runtime: %s. `make perf-rocm` prepares the private builds.\n", note.c_str());
  if (record.va_driver)
    g_printerr("AMD session: %s.\n", record.va_driver->c_str());
  // A launch under the launcher's runner variable is told that the variable chooses nothing here (unit 31h).
  if (record.runner)
    g_printerr("%s\n", record.runner->c_str());
}

const char* hm::application::BackendName() {
  return "amd";
}

std::optional<int> hm::application::StartUp(int argc, char* argv[]) {
  record = {};
  amd::ahead::KeepPlays(std::nullopt);
  // The decode benchmark reads its own command line, as in the launcher.
  const bool decode_benchmark = argc >= 2 && std::strcmp(argv[1], "--benchmark-decode") == 0;
  auto options = decode_benchmark
      ? absl::StatusOr<hm::program::AmdPipelineOptions>(absl::UnknownError(""))
      : hm::program::ParseAmdPipelineOptions({argv, argv + argc}, /*help=*/false, /*shared_application=*/true);
  const bool cleanup = options.ok() && options->clean != hm::program::AmdCleanMode::kNone;
  if (!cleanup) {
    // Before diagnostics, so that the process this may execute again owns the only report.
    if (const auto runtime = hm::gpu::UseAmdRuntime(argv, &record.runtime_notes, &record.va_plugin); !runtime.ok()) {
      std::cerr << "hstream-cli runtime setup failed: " << runtime << '\n';
      return amd::kRefusedLaunch;
    }
    // A session set up for another vendor's GPU can name its VA driver for every process.
    record.va_driver = hm::gpu::UseAmdVaDriver();
    // The configurator and the stream mux's bin read which mux a launch has: the replacement, unless the
    // caller chose.
    if (!hm::pipeline_internal::configure_streammux_runtime_environment()) {
      std::cerr << "hstream-cli runtime setup failed: could not select the replacement stream mux\n";
      return amd::kRefusedLaunch;
    }
  }
  if (cleanup)
    return CleanUp(argv, std::move(options));
  if (AsksAQuestion(argc, argv))
    return std::nullopt;
  // A job's line (unit 31g, JobLaunch.h). The launcher's parser has no word for the job's flag, so its
  // reading above has turned the line down. Where every word of the line is a playback's option or its
  // value, the flag is the bare word wherever it stands, and the launcher's reading, which every question
  // of a playback asks and a launch that goes on is prepared from, is made of the line without it.
  if (!decode_benchmark && amd::LineHoldsTheJobsFlag(argc, argv) && IsAPlaybackLine(argc, argv)) {
    // The stitched-only job's line is the panorama's with an archive, which the launcher's parser takes on
    // Program's line alone: it is handed that line without the stage's word, and the stage is put back on
    // what it read.
    const bool stitched_only = amd::IsTheStitchedOnlyJob(argc, argv);
    options = hm::program::ParseAmdPipelineOptions(
        stitched_only ? amd::WithoutTheJobsFlagAndTheStage(argc, argv) : amd::WithoutTheJobsFlag(argc, argv),
        /*help=*/false,
        /*shared_application=*/true);
    if (stitched_only && options.ok())
      options->calibration_only = true;
  }
  if (!decode_benchmark) {
    if (NamesACleanup(argc, argv)) {
      // A cleanup's word in a line that is no valid cleanup: the parser's error where it has one. Where the
      // parser read the word as another option's value the line is a launch, and is refused as one below,
      // in the capture program too: the application would read the line again, with its own table.
      if (!options.ok())
        return CleanUp(argv, std::move(options));
    } else if (Captures() && !ForcesReconfiguration(argc, argv)) {
      // A capture goes on, but not one that would have the application clean the game first.
      return std::nullopt;
    } else if (const auto playback = PlaybackRead(argc, argv, options)) {
      // A playback of a saved game into a sink that discards, the stitched panorama's or Program's: it goes
      // on, or is refused by name for what the application would have to do first or does not do yet.
      if (playback->GoesOn()) {
        // The graph's plugins say which buffer API a launch has by a variable of the process's environment,
        // which their classes write where model preparation loads them; and a launch's reader may be being
        // made on a thread of its own by then, which reads the environment where it opens a decoder (unit
        // 24c, ReaderAhead.h). Written here, ahead of every thread of the launch, the variable stands with
        // that value when the classes write it, and their writing changes nothing of the environment.
        g_setenv("DS_NEW_BUFAPI", "1", TRUE);
        // The application asks for its converter by the saved name: from here the build's one converter
        // serves both names.
        hm::deepstream::UseOneVideoConverter();
        if (options->sinks.count("RENDER"))
          PrepareThePreview(*options);
        // Where Program's line plays from, for the reader that model preparation begins ahead of the
        // launch's first source (unit 24c, ReaderAhead.h): the start the line names, or that it names none.
        // Kept for Program's playback line and a job's alone: a stitched playback, a benchmark, a player
        // scan and a materialization begin none.
        if (!options->calibration_only && !options->benchmark_detection && !options->benchmark_stitching &&
            !options->player_scan_output && !options->materialize_selected_frames)
          amd::ahead::KeepPlays(amd::ahead::Plays{options->start});
        // The launcher's runner variable chooses between the launcher's two Program graphs. This program has
        // one: the launch is played, and the record keeps the line that says so (unit 31h, LaunchForms.h).
        record.runner = amd::forms::RunnerVariableSaid(std::getenv(hm::program::kProgramRunnerVariable));
        return std::nullopt;
      }
      // A form of a line that the application does not take is said in the second form of words, with what
      // to write instead (unit 31h); anything else as a thing the application does not do yet.
      if (playback->not_taken)
        amd::SayNotTaken(
            "hm::application::StartUp", playback->not_taken->what.c_str(), playback->not_taken->write.c_str());
      else
        amd::SayUnsupported("hm::application::StartUp", playback->unsupported.c_str());
      return amd::kRefusedLaunch;
    }
  } else {
    // The decode benchmark ends here, as it ends in the launcher's main (BenchmarkLaunch.h, unit 31c).
    return amd::FinishDecodeBenchmark(argc, argv, record.va_plugin);
  }
  // A line the start-up reads no playback of. Where a word of it is a form that the application does not
  // take and no unit opens, the line is refused by that form's name, with what to write instead (unit 31h,
  // LaunchForms.h: a word of the launcher's own or of the NVIDIA application's, a letter one table does not
  // have, what the two tables do not read alike, a benchmark without a time limit). Any other is a launch
  // nobody plays yet, refused by its words.
  if (const auto form = amd::forms::LineFormRefused(argc, argv, KindOf)) {
    amd::SayNotTaken("hm::application::StartUp", form->what.c_str(), form->write.c_str());
    return amd::kRefusedLaunch;
  }
  std::string asked;
  for (int index = 1; index < argc; ++index)
    asked += std::string(asked.empty() ? "" : " ") + argv[index];
  const std::string what = "starting a launch" + (asked.empty() ? std::string() : ": " + asked);
  amd::SayUnsupported("hm::application::StartUp", what.c_str());
  return amd::kRefusedLaunch;
}

GOptionEntry hm::application::TimeLimitOption() {
  time_limit_ns = 0;
  return {
      "time-limit",
      't',
      0,
      G_OPTION_ARG_CALLBACK,
      reinterpret_cast<gpointer>(+TakeTimeLimit),
      "Completed video duration",
      "SECONDS|HH:MM:SS"};
}

uint64_t hm::application::TimeLimitNanoseconds() {
  return time_limit_ns;
}

bool hm::application::TakeCommandByte(char* out) {
  // On AMD a command is acted on when its line has ended, as the AMD launcher acts on one: a `q` is a
  // stop once the newline after it has come, and not before. The bytes of a line are kept until then
  // and handed on in order, the newline last. A line that is longer than any command is handed on as it
  // stands: the application says of it what it says of a command that is too long.
  // Asked on the application's main thread alone, by its input poll.
  static constexpr size_t kLongestLine = 4096;
  static std::string line, ended;
  static size_t next = 0;
  // The end of a command that gives the stitcher an epoch is kept while a frame is on its way that still has
  // its rink mask to read from the game (unit 30p, EpochGate.h): the application sets an epoch where its
  // command names it and asks no side first, it acts on a command where it reads the command's end, and
  // this is where the side stands before that. The gate is asked of every byte, as the application will
  // read it: a command ends at a line feed or at a carriage return, in the middle of an input's line too,
  // and a line that is cut for its length can hold a command's beginning in one piece and its end in the
  // next. What stands behind a kept end waits with it, in its order. The application's poll asks for a byte
  // at every tick of its timer, with new input or without (PipelineApp.cpp, event_thread_func), so a kept
  // end is asked about again at every tick; the gate hands it on at the run's deadline for an operation at
  // the latest.
  static amd::epoch::Gate gate(
      {amd::epoch::AskTheRun,
       [] { return static_cast<int64_t>(g_get_monotonic_time()); },
       [](const std::string& said) { std::fputs((said + "\n").c_str(), stderr); }});
  if (!out)
    return false;
  if (next >= ended.size()) {
    ended.clear();
    next = 0;
    char byte = 0;
    while (ended.empty() && hm::TakeReadyByte(STDIN_FILENO, &byte)) {
      line.push_back(byte);
      if (byte == '\n' || line.size() > kLongestLine)
        ended.swap(line);
    }
    if (ended.empty())
      return false;
  }
  if (!gate.HandsOn(ended[next]))
    return false;
  *out = ended[next++];
  return true;
}
