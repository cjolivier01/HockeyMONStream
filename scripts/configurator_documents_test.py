#!/usr/bin/env python3
"""The comparison of the two backends' resolved documents, on made-up reports: no launch and no GPU.

Each case writes two reports in the layout scripts/configurator_guard.py leaves, one for each backend, and
a table of named differences, and holds scripts/configurator_documents.py to them: what it finds, what it
takes for named, and what it refuses.
"""
import contextlib
import io
import json
import pathlib
import tempfile
import textwrap
import unittest

import configurator_documents as documents

# One launch's document, as both backends resolve it but for what a case changes.
DOCUMENT = """\
runtime:
  resolved_gpu_memory_profile: standard
  detected_gpu_memory_mib: 24564
  amd:
    gpu_id: 0
pipeline:
  application:
    video-converter: nvvideoconvert
  primary-gie:
    enable: 1
    config-file: WORK/engines/detector.runtime.yaml
  sink0:
    enable: 0
  sources:
    - uri: file://WORK/games/guard/left.mp4
    - uri: file://WORK/games/guard/right.mp4
"""
RECORDS = """\
HSTREAM_TIMING scope=startup step=process
HSTREAM_STARTUP stage=stitching message=Discovering source chapters
HSTREAM_OUTPUT type=archive path=WORK/output/guard/program.mkv
HSTREAM_STARTUP stage=models message=Preparing models
"""
GAME = {"_hockeymon": ["directory"], "_hockeymon/config.yaml": ["sha256", "aa"], "left.mp4": ["link", "/seed/left.mp4"]}
OUTPUT = {"guard": ["directory"]}


def changed(text, *changes):
    for old, new in changes:
        assert text.count(old) == 1, old
        text = text.replace(old, new)
    return text


class Reports(unittest.TestCase):
    """Made-up reports and tables in a directory of the case's own."""

    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.directory = pathlib.Path(directory.name)
        self.reports = 0

    def report(self, backend, cases=None, **parts):
        """A report of one backend. `cases` maps a case's name to what it changes of the launch above:
        document, records, status, exit, game, output. Its launches ran in a directory of its own."""
        self.reports += 1
        report = self.directory / f"report-{self.reports}"
        work = f"/tmp/{backend}-{self.reports}/hstream-configurator-x"
        (report / "base").mkdir(parents=True)
        (report / "backend").write_text(backend + "\n")
        (report / "work").write_text(work + "\n")
        for name, case in (cases or {"standard-accepted": parts}).items():
            directory = report / "base" / name
            (directory / "configuration").mkdir(parents=True)
            written = lambda text: text.replace("WORK", work)
            (directory / "configuration/stage-0-0.yaml").write_text(written(case.get("document", DOCUMENT)))
            (directory / "configuration/stage-0.status").write_text(case.get("status", "OK") + "\n")
            (directory / "exit").write_text(case.get("exit", "0") + "\n")
            (directory / "protocol").write_text(written(case.get("records", RECORDS)))
            (directory / "game.json").write_text(json.dumps(case.get("game", GAME)))
            (directory / "output.json").write_text(json.dumps(case.get("output", OUTPUT)))
            (directory / "cli.log").write_text("the full log is not compared\n")
        return report

    def table(self, text):
        path = self.directory / f"table-{self.reports}.yaml"
        path.write_text(textwrap.dedent(text))
        return path

    def compare(self, nvidia, amd, table):
        """The comparison's exit status, what it printed and what it said on stderr."""
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = documents.main(["compare", str(nvidia), str(amd), "--differences", str(self.table(table))])
        return status, out.getvalue(), err.getvalue()


class ComparisonTest(Reports):
    def test_two_reports_of_one_launch_have_no_difference(self):
        # Their launches ran in two directories, which every path of the document and of the records holds.
        status, out, err = self.compare(self.report("nvidia"), self.report("amd"), "differences: []\n")
        self.assertEqual((status, err), (0, ""))
        self.assertIn("standard-accepted: 0 differences\n", out)
        self.assertIn("by rule: no rule\nby class: no class\n", out)
        self.assertTrue(out.endswith("every difference is named once, and every entry of the table names something\n"))

    def test_every_part_of_a_case_is_compared(self):
        amd = self.report(
            "amd",
            document=changed(
                DOCUMENT,
                ("detected_gpu_memory_mib: 24564", "detected_gpu_memory_mib: 15863"),
                ("    config-file: WORK/engines/detector.runtime.yaml\n", "    config-file: detector.yaml\n"),
                ("  sink0:\n    enable: 0\n", ""),
                ("  amd:\n    gpu_id: 0\n", "  amd:\n    gpu_id: 0\n  amd_only: yes\n"),
            ),
            status="UNIMPLEMENTED: no models",
            exit="12",
            records=changed(RECORDS, ("message=Preparing models", "message=Preparing other models")),
            game=dict(GAME, **{"_hockeymon/config.yaml": ["sha256", "bb"], "extra": ["directory"]}),
            output={},
        )
        status, out, _ = self.compare(self.report("nvidia"), amd, "differences: []\n")
        self.assertEqual(status, 1)
        for line in (
            "standard-accepted: 11 differences",
            "FAILED (no rule names it): document pipeline.primary-gie.config-file: nvidia "
            "<work>/engines/detector.runtime.yaml | amd detector.yaml",
            "FAILED (no rule names it): document pipeline.sink0.enable: nvidia 0 | amd (absent)",
            "FAILED (no rule names it): document runtime.amd_only: nvidia (absent) | amd yes",
            "FAILED (no rule names it): document runtime.detected_gpu_memory_mib: nvidia 24564 | amd 15863",
            "FAILED (no rule names it): status: nvidia OK | amd UNIMPLEMENTED: no models",
            "FAILED (no rule names it): exit: nvidia 0 | amd 12",
            "FAILED (no rule names it): records: nvidia HSTREAM_STARTUP stage=models message=Preparing models | "
            "amd (absent)",
            "FAILED (no rule names it): records: nvidia (absent) | amd HSTREAM_STARTUP stage=models "
            "message=Preparing other models",
            "FAILED (no rule names it): game _hockeymon/config.yaml: nvidia sha256 aa | amd sha256 bb",
            "FAILED (no rule names it): game extra: nvidia (absent) | amd directory",
            "FAILED (no rule names it): output guard: nvidia directory | amd (absent)",
        ):
            self.assertIn(line + "\n", out)
        self.assertTrue(out.endswith("FAILED: see the lines above\n"))

    def test_a_table_that_names_every_difference_once_holds(self):
        amd = self.report(
            "amd",
            document=changed(
                DOCUMENT,
                ("detected_gpu_memory_mib: 24564", "detected_gpu_memory_mib: 15863"),
                ("    config-file: WORK/engines/detector.runtime.yaml\n", "    config-file: detector.yaml\n"),
            ),
            status="UNIMPLEMENTED: no models",
            exit="12",
            records=changed(RECORDS, ("message=Preparing models", "message=Preparing other models")),
        )
        table = """\
            differences:
              - name: memory
                class: the device
                reason: The device's memory.
                cases: [standard-accepted]
                document: runtime.detected_gpu_memory_mib
              - name: detector
                class: model preparation
                reason: NVIDIA's preparation writes the file its detector reads.
                cases: [standard-accepted]
                document: pipeline.primary-gie.config-file
                nvidia: {matches: '<work>/engines/.*\\.runtime\\.yaml'}
                amd: {is: detector.yaml}
              - name: refused
                class: not built yet
                until: unit 25
                reason: AMD prepares no model yet.
                cases: [standard-accepted]
                status:
                nvidia: {is: OK}
              - name: refused-exit
                class: not built yet
                until: unit 25
                reason: The status's number.
                cases: [standard-accepted]
                exit:
                amd: {is: '12'}
              - name: models-nvidia
                class: a backend's words
                reason: The first line of the stage, in the backend's words.
                cases: [standard-accepted]
                records:
                nvidia: {matches: 'HSTREAM_STARTUP stage=models .*'}
                amd: absent
              - name: models-amd
                class: a backend's words
                reason: The first line of the stage, in the backend's words.
                cases: [standard-accepted]
                records:
                nvidia: absent
            same_text:
              - name: converter
                reason: AMD has no element of this name.
                cases: [standard-accepted]
                document: pipeline.application.video-converter
                value: {is: nvvideoconvert}
              - name: sources
                reason: The same recordings.
                cases: [standard-accepted]
                document: pipeline.sources.*.uri
        """
        status, out, err = self.compare(self.report("nvidia"), amd, table)
        self.assertEqual((status, err), (0, ""), out)
        self.assertIn("  [detector] document pipeline.primary-gie.config-file: nvidia "
                      "<work>/engines/detector.runtime.yaml | amd detector.yaml\n", out)
        self.assertIn("  same text [converter]: 1 values, such as pipeline.application.video-converter\n", out)
        self.assertIn("  same text [sources]: 2 values, such as pipeline.sources.0.uri\n", out)
        self.assertIn("by rule: memory 1; detector 1; refused 1; refused-exit 1; models-nvidia 1; models-amd 1\n", out)
        self.assertIn("by class: the device 1; model preparation 1; not built yet 2; a backend's words 2\n", out)
        self.assertIn("  detector (document; model preparation): NVIDIA's preparation writes the file its detector "
                      "reads.\n", out)
        self.assertIn("  refused (status; not built yet; until unit 25): AMD prepares no model yet.\n", out)
        self.assertIn("  converter (same text): AMD has no element of this name.\n", out)

        # The same table against a pair that lacks one of its differences: the rule names nothing.
        same = self.report("amd", document=changed(DOCUMENT, ("    config-file: WORK/engines/detector.runtime.yaml\n",
                                                               "    config-file: detector.yaml\n")),
                           status="UNIMPLEMENTED: no models", exit="12",
                           records=changed(RECORDS, ("message=Preparing models", "message=Preparing other models")))
        status, out, _ = self.compare(self.report("nvidia"), same, table)
        self.assertEqual(status, 1)
        self.assertIn("  FAILED: the rule memory names no difference of standard-accepted\n", out)

    def test_what_a_rule_says_of_a_value_is_held(self):
        amd = self.report("amd", document=changed(DOCUMENT, ("detected_gpu_memory_mib: 24564",
                                                               "detected_gpu_memory_mib: 15863")))
        rule = textwrap.dedent("""\
            differences:
              - name: memory
                class: the device
                reason: The device's memory.
                cases: [standard-accepted]
                document: '%s'
            """)
        for where, more, named in (
            ("runtime.detected_gpu_memory_mib", "", True),
            ("runtime.*", "", True),
            ("*", "", True),
            ("runtime.detected", "", False),  # a path is matched whole
            ("pipeline.*", "", False),
            ("runtime.detected_gpu_memory_mib", "nvidia: {is: '24564'}", True),
            ("runtime.detected_gpu_memory_mib", "nvidia: {is: '2456'}", False),
            ("runtime.detected_gpu_memory_mib", "amd: {matches: '[0-9]+'}", True),
            ("runtime.detected_gpu_memory_mib", "amd: {matches: '[0-9]'}", False),  # a pattern is for the whole value
            ("runtime.detected_gpu_memory_mib", "amd: absent", False),
            ("runtime.detected_gpu_memory_mib", "amd: any", True),
        ):
            with self.subTest(where=where, more=more):
                table = rule % where + (f"    {more}\n" if more else "")
                status, out, err = self.compare(self.report("nvidia"), amd, table)
                self.assertEqual((status, err), (0 if named else 1, ""), out)
                if not named:
                    self.assertIn("FAILED (no rule names it): document runtime.detected_gpu_memory_mib", out)
                    self.assertIn("FAILED: the rule memory names no difference of standard-accepted", out)

    def test_a_value_that_is_text_is_not_read_as_a_pattern(self):
        amd = self.report("amd", document=changed(DOCUMENT, ("detected_gpu_memory_mib: 24564",
                                                               "detected_gpu_memory_mib: (")))
        status, out, err = self.compare(self.report("nvidia"), amd, """\
            differences:
              - {name: memory, class: the device, reason: The memory., cases: [standard-accepted], document: runtime.detected_gpu_memory_mib, amd: {is: '('}}
        """)
        self.assertEqual((status, err), (0, ""), out)

    def test_a_rule_names_a_file_of_the_output(self):
        amd = self.report("amd", output=dict(OUTPUT, **{"guard/program.mkv": ["sha256", "cc"]}))
        status, out, err = self.compare(self.report("nvidia"), amd, """\
            differences:
              - {name: archive, class: one side's file, reason: One file more., cases: [standard-accepted], output: guard/program.mkv, nvidia: absent}
        """)
        self.assertEqual((status, err), (0, ""), out)
        self.assertIn("  [archive] output guard/program.mkv: nvidia (absent) | amd sha256 cc\n", out)

    def test_a_file_among_a_runs_cases_is_no_case(self):
        nvidia, amd = self.report("nvidia"), self.report("amd")
        (amd / "base" / "notes.txt").write_text("not a case\n")
        status, out, err = self.compare(nvidia, amd, "differences: []\n")
        self.assertEqual((status, err), (0, ""), out)

    def test_a_difference_two_rules_name_fails(self):
        amd = self.report("amd", document=changed(DOCUMENT, ("detected_gpu_memory_mib: 24564",
                                                               "detected_gpu_memory_mib: 15863")))
        status, out, _ = self.compare(self.report("nvidia"), amd, """\
            differences:
              - {name: memory, class: the device, reason: The device's memory., cases: [standard-accepted], document: runtime.detected_gpu_memory_mib}
              - {name: runtime, class: the device, reason: Anything of the runtime., cases: [standard-accepted], document: 'runtime.*'}
        """)
        self.assertEqual(status, 1)
        self.assertIn("  FAILED (named by memory, runtime): document runtime.detected_gpu_memory_mib: nvidia 24564 | "
                      "amd 15863\n", out)

    def test_a_rule_is_held_in_each_case_it_is_written_for(self):
        slow = changed(DOCUMENT, ("detected_gpu_memory_mib: 24564", "detected_gpu_memory_mib: 15863"))
        nvidia = self.report("nvidia", cases={"standard-accepted": {}, "low-accepted": {}})
        amd = self.report("amd", cases={"standard-accepted": {"document": slow}, "low-accepted": {}})
        table = """\
            differences:
              - {name: memory, class: the device, reason: The device's memory., cases: %s, document: runtime.detected_gpu_memory_mib}
        """
        status, out, _ = self.compare(nvidia, amd, table % "[standard-accepted]")
        self.assertEqual(status, 0, out)
        self.assertIn("low-accepted: 0 differences\n", out)
        # Written for a case that does not have the difference.
        status, out, _ = self.compare(nvidia, amd, table % "[standard-accepted, low-accepted]")
        self.assertEqual(status, 1)
        self.assertIn("  FAILED: the rule memory names no difference of low-accepted\n", out)
        # Not written for the case that has it.
        status, out, _ = self.compare(nvidia, amd, table % "[low-accepted]")
        self.assertEqual(status, 1)
        self.assertIn("  FAILED (no rule names it): document runtime.detected_gpu_memory_mib", out)
        # Written for a case no report holds.
        status, out, _ = self.compare(nvidia, amd, table % "[standard-accepted, low-stitching]")
        self.assertEqual(status, 1)
        self.assertIn("FAILED: the table names the case low-stitching, which the reports do not hold\n", out)
        # Two reports of other launches.
        status, out, _ = self.compare(nvidia, self.report("amd"), "differences: []\n")
        self.assertEqual(status, 1)
        self.assertEqual(out, "FAILED: the two reports do not hold the same cases: low-accepted in one alone\n")

    def test_text_that_is_the_same_has_to_be_in_both_documents(self):
        table = """\
            differences: []
            same_text:
              - name: converter
                reason: AMD has no element of this name.
                cases: [standard-accepted]
                document: pipeline.application.video-converter
                value: {is: %s}
        """
        status, out, _ = self.compare(self.report("nvidia"), self.report("amd"), table % "nvvideoconvert")
        self.assertEqual(status, 0, out)
        status, out, _ = self.compare(self.report("nvidia"), self.report("amd"), table % "dsxvideoconvert")
        self.assertEqual(status, 1)
        self.assertIn("  FAILED: the same text converter is not in both documents of standard-accepted\n", out)

    def test_a_scalar_is_its_text_its_quoting_and_its_tag(self):
        tree, shared = documents.document_tree(
            'plain: 1\nquoted: "1"\nsingle: \'1\'\nnothing:\nempty: ""\ntilde: ~\ntagged: !!str 1\n'
            "block: |\n  two\n  lines\nmap: {}\nlist: []\nnested:\n  - a: {b: [x, 'y']}\n")
        self.assertEqual(shared, {})
        # A key a map holds twice is two values, in their order.
        twice, _ = documents.document_tree("sink0: {sink-id: 0, type: 1, sink-id: 5, sink-id: 6}\n")
        self.assertEqual(
            list(documents.leaves(twice)),
            [(("sink0", "sink-id"), "0"), (("sink0", "type"), "1"), (("sink0", "sink-id#2"), "5"),
             (("sink0", "sink-id#3"), "6")])
        self.assertEqual(
            dict(documents.leaves(tree)),
            {
                ("plain",): "1",
                ("quoted",): '"1"',
                ("single",): '"1"',
                ("nothing",): "",
                ("empty",): '""',
                ("tilde",): "~",
                ("tagged",): "tag:yaml.org,2002:str 1",
                ("block",): '|"two\\nlines\\n"',
                ("map",): "{}",
                ("list",): "[]",
                ("nested", "0", "a", "b", "0"): "x",
                ("nested", "0", "a", "b", "1"): '"y"',
            },
        )
        # So a document that quotes what the other writes plain differs, and so does one with no value
        # where the other has an empty string.
        amd = self.report("amd", document=changed(DOCUMENT, ("    enable: 1\n", '    enable: "1"\n'),
                                                    ("    gpu_id: 0\n", "    gpu_id:\n")))
        nvidia = self.report("nvidia", document=changed(DOCUMENT, ("    gpu_id: 0\n", '    gpu_id: ""\n')))
        status, out, _ = self.compare(nvidia, amd, "differences: []\n")
        self.assertEqual(status, 1)
        self.assertIn('document pipeline.primary-gie.enable: nvidia 1 | amd "1"\n', out)
        self.assertIn('document runtime.amd.gpu_id: nvidia "" | amd \n', out)

    def test_the_order_of_the_keys_both_have_is_compared(self):
        moved = changed(DOCUMENT, ("  resolved_gpu_memory_profile: standard\n  detected_gpu_memory_mib: 24564\n",
                                   "  detected_gpu_memory_mib: 24564\n  resolved_gpu_memory_profile: standard\n"))
        status, out, _ = self.compare(self.report("nvidia"), self.report("amd", document=moved), "differences: []\n")
        self.assertEqual(status, 1)
        self.assertIn("  FAILED (no rule names it): order runtime: nvidia resolved_gpu_memory_profile "
                      "detected_gpu_memory_mib amd | amd detected_gpu_memory_mib resolved_gpu_memory_profile amd\n", out)
        status, out, _ = self.compare(self.report("nvidia"), self.report("amd", document=moved), """\
            differences:
              - {name: order, class: order, reason: Written in another order., cases: [standard-accepted], order: runtime}
        """)
        self.assertEqual(status, 0, out)
        # The maps of a list are compared like any other, each by its place in the list.
        listed = DOCUMENT + "sources:\n  - {uri: a, gpu: 0}\n  - {uri: b, gpu: 0}\n"
        turned = DOCUMENT + "sources:\n  - {uri: a, gpu: 0}\n  - {gpu: 0, uri: b}\n"
        status, out, _ = self.compare(self.report("nvidia", document=listed), self.report("amd", document=turned),
                                      "differences: []\n")
        self.assertEqual(status, 1)
        self.assertIn("standard-accepted: 1 differences\n", out)
        self.assertIn("  FAILED (no rule names it): order sources.1: nvidia uri gpu | amd gpu uri\n", out)
        # A key one side alone has moves nothing.
        more = changed(DOCUMENT, ("runtime:\n", "runtime:\n  first: 1\n"))
        status, out, _ = self.compare(self.report("nvidia"), self.report("amd", document=more), """\
            differences:
              - {name: first, class: one side's key, reason: One key more., cases: [standard-accepted], document: runtime.first, nvidia: absent}
        """)
        self.assertEqual(status, 0, out)

    def test_a_node_written_twice_reads_as_its_content_and_is_compared_as_one_node(self):
        tree, shared = documents.document_tree(
            "first: {extra: &1 0, mode: &2 [a, b]}\nsecond: {extra: *1, mode: *2}\nthird: {extra: *1}\n")
        self.assertEqual(
            dict(documents.leaves(tree)),
            {("first", "extra"): "0", ("first", "mode", "0"): "a", ("first", "mode", "1"): "b",
             ("second", "extra"): "0", ("second", "mode", "0"): "a", ("second", "mode", "1"): "b",
             ("third", "extra"): "0"})
        self.assertEqual(shared, {"second.extra": "first.extra", "second.mode": "first.mode", "third.extra": "first.extra"})
        # A key can be a node written before: it is the map's key by its content, and the place is the key's.
        tree, shared = documents.document_tree("first: &1 name\nsecond:\n  *1 : value\n")
        self.assertEqual(tree, {"first": "name", "second": {"name": "value"}})
        self.assertEqual(shared, {"second.(a key)": "first"})
        # Two documents that share the same nodes agree. One that writes the content out a second time has
        # the same scalars and one node less.
        both = DOCUMENT + "sources:\n  a: {extra: &1 0}\n  b: {extra: *1}\n"
        apart = DOCUMENT + "sources:\n  a: {extra: 0}\n  b: {extra: 0}\n"
        status, out, _ = self.compare(self.report("nvidia", document=both), self.report("amd", document=both),
                                      "differences: []\n")
        self.assertEqual(status, 0, out)
        status, out, _ = self.compare(self.report("nvidia", document=both), self.report("amd", document=apart),
                                      "differences: []\n")
        self.assertEqual(status, 1)
        self.assertIn("standard-accepted: 1 differences\n", out)
        self.assertIn("  FAILED (no rule names it): shared sources.b.extra: nvidia sources.a.extra | amd (absent)\n", out)
        status, out, _ = self.compare(self.report("nvidia", document=both), self.report("amd", document=apart), """\
            differences:
              - {name: one-node, class: shared node, reason: Written once., cases: [standard-accepted], shared: sources.b.extra, amd: absent}
        """)
        self.assertEqual(status, 0, out)

    def test_records_are_compared_in_order(self):
        lines = RECORDS.splitlines(keepends=True)
        swapped = "".join([lines[0], lines[2], lines[1], lines[3]])
        status, out, _ = self.compare(self.report("nvidia"), self.report("amd", records=swapped), "differences: []\n")
        self.assertEqual(status, 1)
        # A record in another place is missing where it was and added where it is.
        self.assertIn("standard-accepted: 2 differences\n", out)
        self.assertEqual(out.count("FAILED (no rule names it): records: "), 2)

    def test_a_table_that_is_not_one_is_refused_in_one_line(self):
        rule = "{name: memory, class: c, reason: Why., cases: [standard-accepted], document: a}"
        for table, words in (
            ("differences: [", "table-0.yaml: while parsing a flow"),
            ("- a\n", "a table has `differences` and may have `same_text`"),
            ("differences: []\nother: []\n", "a table has `differences` and may have `same_text`"),
            ("differences: {}\n", "`differences` is a list"),
            ("differences: [a]\n", "rule 1: not a map"),
            ("differences:\n  - {name: memory, class: c, reason: Why., cases: [a], document: a, where: b}\n",
             "rule memory: does not take where"),
            ("differences:\n  - {name: memory, class: c, reason: Why., cases: [a]}\n", "rule memory: names one of document, order"),
            ("differences:\n  - {name: memory, class: c, reason: Why., cases: [a], document: a, exit: }\n",
             "rule memory: names one of document, order"),
            ("differences:\n  - {class: c, reason: Why., cases: [a], document: a}\n", "rule 1: has no name"),
            ("differences:\n  - {name: memory, reason: Why., cases: [a], document: a}\n", "rule memory: has no class"),
            ("differences:\n  - {name: memory, class: c, reason: Why., cases: [a], document: a, until: 25}\n",
             "rule memory: `until` names the unit that takes the difference out"),
            ("differences:\n  - {name: memory, class: c, reason: ' ', cases: [a], document: a}\n", "rule memory: has no reason"),
            ("differences:\n  - {name: memory, class: c, reason: Why., cases: [], document: a}\n",
             "rule memory: `cases` is a list of the cases the difference is in, each once"),
            ("differences:\n  - {name: memory, class: c, reason: Why., cases: [a, a], document: a}\n",
             "rule memory: `cases` is a list of the cases the difference is in, each once"),
            ("differences:\n  - {name: memory, class: c, reason: Why., cases: [a], status: here}\n",
             "rule memory: `status` takes no place"),
            ("differences:\n  - {name: memory, class: c, reason: Why., cases: [a], document: }\n",
             "rule memory: `document` is a path or a name"),
            ("differences:\n  - {name: memory, class: c, reason: Why., cases: [a], document: a, nvidia: '24564'}\n",
             "rule memory, nvidia: a value is `any`, `absent`, {is: TEXT} or {matches: PATTERN}"),
            ("differences:\n  - {name: memory, class: c, reason: Why., cases: [a], document: a, amd: {matches: '('}}\n",
             "rule memory, amd: not a pattern"),
            (f"differences:\n  - {rule}\n  - {rule}\n", "the name memory is given twice"),
            ("differences: []\nsame_text:\n  - {name: same, reason: Why., cases: [a], document: a, value: absent}\n",
             "same text same: text that is in neither document is not text"),
            ("differences: []\nsame_text:\n  - {name: same, reason: Why., cases: [a]}\n", "same text same: has no document"),
            ("differences: []\nsame_text:\n  - {name: same, reason: Why., cases: [a], document: a, amd: any}\n",
             "same text same: does not take amd"),
            # What the single edits of the comparer showed could be let through.
            ("same_text: []\n", "a table has `differences` and may have `same_text`"),
            ("5\n", "a table has `differences` and may have `same_text`"),
            ("", "a table has `differences` and may have `same_text`"),
            ("differences: []\nsame_text: {}\n", "`same_text` is a list"),
            ("differences:\n  - {1: a, name: memory, class: c, reason: Why., cases: [a], document: a}\n", "rule 1: not a map"),
            ("differences:\n  - {name: memory, class: c, reason: Why., cases: [a], document: a, until: ' '}\n",
             "rule memory: `until` names the unit that takes the difference out"),
            ("differences:\n  - {name: memory, class: c, reason: Why., cases: ab, document: a}\n",
             "rule memory: `cases` is a list of the cases the difference is in, each once"),
            ("differences:\n  - {name: memory, class: c, reason: Why., cases: [1], document: a}\n",
             "rule memory: `cases` is a list of the cases the difference is in, each once"),
            ("differences:\n  - {name: memory, class: c, reason: Why., cases: [a], document: ''}\n",
             "rule memory: `document` is a path or a name"),
            ("differences:\n  - {name: memory, class: c, reason: Why., cases: [a], document: [a]}\n",
             "rule memory: `document` is a path or a name"),
            ("differences:\n  - {name: memory, class: c, reason: Why., cases: [a], document: a, nvidia: {is: a, matches: b}}\n",
             "rule memory, nvidia: a value is `any`, `absent`, {is: TEXT} or {matches: PATTERN}"),
            ("differences:\n  - {name: memory, class: c, reason: Why., cases: [a], document: a, nvidia: {other: a}}\n",
             "rule memory, nvidia: a value is `any`, `absent`, {is: TEXT} or {matches: PATTERN}"),
            ("differences:\n  - {name: memory, class: c, reason: Why., cases: [a], document: a, nvidia: {is: 5}}\n",
             "rule memory, nvidia: a value is `any`, `absent`, {is: TEXT} or {matches: PATTERN}"),
            ("differences:\n  - {name: memory, class: c, reason: Why., cases: [a], document: a, nvidia: [is]}\n",
             "rule memory, nvidia: a value is `any`, `absent`, {is: TEXT} or {matches: PATTERN}"),
            ("differences: []\nsame_text: [a]\n", "same text 1: not a map"),
            ("differences: []\nsame_text:\n  - {1: a, name: same, reason: Why., cases: [a], document: a}\n",
             "same text 1: not a map"),
            ("differences: []\nsame_text:\n  - {reason: Why., cases: [a], document: a}\n", "same text 1: has no name"),
            ("differences: []\nsame_text:\n  - {name: same, reason: ' ', cases: [a], document: a}\n",
             "same text same: has no reason"),
            ("differences: []\nsame_text:\n  - {name: same, reason: Why., cases: [], document: a}\n",
             "same text same: `cases` is a list of the cases the text is in, each once"),
            ("differences: []\nsame_text:\n  - {name: same, reason: Why., cases: ab, document: a}\n",
             "same text same: `cases` is a list of the cases the text is in, each once"),
            ("differences: []\nsame_text:\n  - {name: same, reason: Why., cases: [1], document: a}\n",
             "same text same: `cases` is a list of the cases the text is in, each once"),
            ("differences: []\nsame_text:\n  - {name: same, reason: Why., cases: [a, a], document: a}\n",
             "same text same: `cases` is a list of the cases the text is in, each once"),
            ("differences: []\nsame_text:\n  - {name: same, reason: Why., cases: [a], document: a, value: [x]}\n",
             "same text same, value: a value is `any`, `absent`, {is: TEXT} or {matches: PATTERN}"),
        ):
            with self.subTest(table=table):
                self.reports = 0
                status, out, err = self.compare(self.directory / "none", self.directory / "none", table)
                self.assertEqual((status, out), (2, ""))
                self.assertIn(words, err)
                self.assertEqual(err.count("\n"), 1, err)
                self.assertTrue(err.startswith("configurator_documents: "), err)

    def test_a_report_that_cannot_be_compared_is_refused_in_one_line(self):
        good = "differences: []\n"
        nvidia, amd = self.report("nvidia"), self.report("amd")
        # The two reports the wrong way round, or two of one backend.
        status, _, err = self.compare(amd, nvidia, good)
        self.assertEqual(status, 2)
        self.assertIn("is the report of a program built for amd, not for nvidia\n", err)
        status, _, err = self.compare(nvidia, nvidia, good)
        self.assertIn("is the report of a program built for nvidia, not for amd\n", err)
        # A report without the backend's word: one an older capture left.
        old = self.report("nvidia")
        (old / "backend").unlink()
        status, _, err = self.compare(old, amd, good)
        self.assertEqual(status, 2)
        self.assertIn("not a report of a capture program that says its backend", err)
        for name, text, words in (
            ("configuration/stage-0-0.yaml", "a: [", "/configuration/stage-0-0.yaml: not a YAML document: "),
            ("configuration/stage-0-0.yaml", "a: 1\nb: *x\n", "the document has an alias of no node: x\n"),
            ("configuration/stage-0-0.yaml", "a: 1\n---\nb: 2\n", "/configuration/stage-0-0.yaml: not one YAML document\n"),
            ("configuration/stage-0-0.yaml", "", "/configuration/stage-0-0.yaml: not one YAML document\n"),
            ("configuration/stage-0-0.yaml", "# nothing\n", "/configuration/stage-0-0.yaml: not one YAML document\n"),
            ("configuration/stage-0-0.yaml", "? [a]\n: 1\n", "a key of the document is not a scalar\n"),
            ("game.json", "[1]", "/game.json: not an inventory\n"),
            ("game.json", '{"a": "x"}', "/game.json: not an inventory\n"),
            ("game.json", '{"a": [1]}', "/game.json: not an inventory\n"),
            ("output.json", '{"a": {"b": "c"}}', "/output.json: not an inventory\n"),
            ("output.json", "{", "/output.json: "),
        ):
            with self.subTest(name=name, text=text):
                broken = self.report("amd")
                (broken / "base/standard-accepted" / name).write_text(text)
                status, out, err = self.compare(nvidia, broken, good)
                self.assertEqual((status, out), (2, ""))
                self.assertIn(words, err)
                self.assertEqual(err.count("\n"), 1, err)
        missing = self.report("amd")
        (missing / "base/standard-accepted/exit").unlink()
        status, _, err = self.compare(nvidia, missing, good)
        self.assertEqual(status, 2)
        self.assertIn("standard-accepted/exit: ", err)
        status, _, err = self.compare(nvidia, self.directory / "nowhere", good)
        self.assertEqual(status, 2)
        # The directory a report's launches ran in is a path: every path of a document is read against it.
        for work in ("relative/directory", "/", ""):
            with self.subTest(work=work):
                lost = self.report("amd")
                (lost / "work").write_text(work + "\n")
                status, out, err = self.compare(nvidia, lost, good)
                self.assertEqual((status, out), (2, ""))
                self.assertIn(f"its launches' directory is not a path: {work!r}\n", err)
                self.assertEqual(err.count("\n"), 1, err)
        # Another run of the same reports is asked for by name, and one a report lacks is refused.
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = documents.main(["compare", str(nvidia), str(amd), "--differences", str(self.table(good)),
                                     "--run", "base-repeat"])
        self.assertEqual(status, 2)
        self.assertIn("has no run base-repeat\n", err.getvalue())


# The launches of the reference game, made up: what each backend's document, records, status and inventory
# hold where scripts/configurator_backend_differences.yaml says the two differ, and the text it says is the
# same. Everything else of a launch is the launch above on both sides.
TABLE = pathlib.Path(__file__).with_name("configurator_backend_differences.yaml")
TRACKER = ("  tracker:\n    ll-lib-file: /opt/nvidia/deepstream/deepstream/lib/libnvds_nvmultiobjecttracker.so\n"
           "    ll-config-file: /opt/nvidia/deepstream/deepstream/samples/configs/deepstream-app/config_tracker.yml\n")
RUNTIME_FILE = "WORK/engines/094091b5e6568e39-fda3eb1996a63077-NVIDIA_GeForce_RTX_4090/config_infer_yolov8m_hockey_roles"
# The cropper's section of a launch that plays Program: the configurator's size on NVIDIA, and on AMD the size
# of AMD's Program box, which AMD's preparation writes in its place.
CROPPER = "  hmplaycropper:\n    enable: 1\n    output-width: {}\n    output-height: {}\n"


def reference_case(backend, profile, kind):
    """One made-up launch of the reference game as `backend` leaves it."""
    document = changed(DOCUMENT, ("  sink0:\n", TRACKER + "  sink0:\n"))
    if kind == "rejected":
        return {"document": document, "status": "INVALID_ARGUMENT: runtime.video_converter must be nvvideoconvert or "
                "dsxvideoconvert", "exit": "3", "records": RECORDS.splitlines(keepends=True)[0]}
    nvidia, low, accepted = backend == "nvidia", profile == "low", kind == "accepted"
    detector = "config_infer_yolov8m_hockey_roles" + ("_fp16" if nvidia and low else "")
    if accepted:
        # Each backend's model preparation has written what its detector's bin reads.
        detector = (RUNTIME_FILE + ("_fp16" if low else "") + "." + "5" * 64 + ".runtime" if nvidia else
                    "WORK/configs/config_infer_yolov8m_hockey_roles")
    # The workspace of a bundled detector stands in the document until a preparation takes it out.
    workspace = "    workspace-size: 64\n" if low and not accepted else ""
    cropper = CROPPER.format(*((5792, 3258) if nvidia else (3840, 2160))) if accepted else ""
    document = changed(
        document,
        ("    config-file: WORK/engines/detector.runtime.yaml\n", f"    config-file: {detector}.yaml\n{workspace}"),
        ("  sink0:\n", cropper + "  sink0:\n"),
        ("detected_gpu_memory_mib: 24564", "detected_gpu_memory_mib: " + ("24082" if nvidia else "14670")),
        ("resolved_gpu_memory_profile: standard", f"resolved_gpu_memory_profile: {profile}"),
        ("video-converter: nvvideoconvert", "video-converter: " + ("dsxvideoconvert" if low else "nvvideoconvert")))
    words = "TensorRT models and engine caches" if nvidia else "MIGraphX models and compiled programs"
    return {
        "document": document,
        "status": "OK",
        "exit": "0",
        "records": changed(RECORDS, ("message=Preparing models", "message=Preparing " + words)),
        "game": dict(GAME, **{"_hockeymon/manifest.json": ["sha256", ("a" if nvidia else "b") * 64],
                              "_hockeymon/stitching_generation_id": ["sha256", ("c" if nvidia else "d") * 64]}),
    }


def reference_cases(backend):
    return {f"{profile}-{kind}": reference_case(backend, profile, kind)
            for profile in ("standard", "low") for kind in ("accepted", "rejected", "stitching")}


class ReferenceTableTest(Reports):
    """The table of the reference game, as the repository has it."""

    def held(self, nvidia, amd):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = documents.main(["compare", str(nvidia), str(amd), "--differences", str(TABLE)])
        return status, out.getvalue(), err.getvalue()

    def test_the_table_names_the_reference_games_differences_and_no_other(self):
        rules, same = documents.read_table(TABLE)
        self.assertEqual(len(rules), 9)
        self.assertEqual([entry.name for entry in same], ["converter-name", "tracker-library", "amd-settings"])
        self.assertEqual([rule.name for rule in rules if rule.until], [])
        status, out, err = self.held(self.report("nvidia", reference_cases("nvidia")),
                                     self.report("amd", reference_cases("amd")))
        self.assertEqual((status, err), (0, ""), out)
        for line in ("standard-accepted: 8 differences", "low-accepted: 8 differences", "standard-stitching: 5 differences",
                     "low-stitching: 6 differences", "standard-rejected: 0 differences", "low-rejected: 0 differences"):
            self.assertIn(line + "\n", out)
        self.assertIn(
            "by class: the device 4; a backend's model preparation 1; a backend's model preparation, over the kept "
            "difference 1; kept on purpose 5; a backend's words 8; a copy of the game 8\n", out)

    def test_a_difference_the_table_does_not_name_fails(self):
        nvidia = self.report("nvidia", reference_cases("nvidia"))
        for case, part, old, new, words in (
            # One key of AMD's document that says something else.
            ("standard-stitching", "document", "    gpu_id: 0\n", "    gpu_id: 1\n",
             "FAILED (no rule names it): document runtime.amd.gpu_id: nvidia 0 | amd 1"),
            # A key AMD's document alone holds, and one it lacks.
            ("low-accepted", "document", "  sink0:\n    enable: 0\n", "  sink0:\n    enable: 0\n    amd: 1\n",
             "FAILED (no rule names it): document pipeline.sink0.amd: nvidia (absent) | amd 1"),
            ("low-rejected", "document", "  sink0:\n    enable: 0\n", "",
             "FAILED (no rule names it): document pipeline.sink0.enable: nvidia 0 | amd (absent)"),
            # A value a rule is written for that is not the value the rule says.
            ("low-stitching", "document", "config_infer_yolov8m_hockey_roles.yaml", "another_detector.yaml",
             "FAILED (no rule names it): document pipeline.primary-gie.config-file: nvidia "
             "config_infer_yolov8m_hockey_roles_fp16.yaml | amd another_detector.yaml"),
            # A launch that plays Program and that AMD's model preparation refuses.
            ("standard-accepted", "status", "OK",
             "UNIMPLEMENTED: The AMD application does not yet support preparing the models of tracker.reid-enable "
             "(hm::application::PrepareModels)",
             "FAILED (no rule names it): status: nvidia OK | amd UNIMPLEMENTED: The AMD application does not yet "
             "support preparing the models of tracker.reid-enable (hm::application::PrepareModels)"),
            # Program's size on AMD, of another box than the one the table names.
            ("low-accepted", "document", "    output-width: 3840\n", "    output-width: 2560\n",
             "FAILED (no rule names it): document pipeline.hmplaycropper.output-width: nvidia 5792 | amd 2560"),
            # One record more.
            ("standard-stitching", "records", "HSTREAM_OUTPUT type=archive", "HSTREAM_EXTRA record=1\nHSTREAM_OUTPUT type=archive",
             "FAILED (no rule names it): records: nvidia (absent) | amd HSTREAM_EXTRA record=1"),
        ):
            with self.subTest(case=case, part=part):
                cases = reference_cases("amd")
                cases[case][part] = changed(cases[case][part], (old, new))
                status, out, _ = self.held(nvidia, self.report("amd", cases))
                self.assertEqual(status, 1, out)
                self.assertIn("  " + words + "\n", out)
        # And a difference the table names that a pair no longer has: the rule names nothing.
        cases = reference_cases("amd")
        cases["low-stitching"]["document"] = changed(
            cases["low-stitching"]["document"],
            ("config_infer_yolov8m_hockey_roles.yaml", "config_infer_yolov8m_hockey_roles_fp16.yaml"))
        status, out, _ = self.held(nvidia, self.report("amd", cases))
        self.assertEqual(status, 1, out)
        self.assertIn("  FAILED: the rule low-memory-detector names no difference of low-stitching\n", out)
        # And text the table says both hold that AMD's document does not.
        cases = reference_cases("amd")
        cases["standard-accepted"]["document"] = changed(cases["standard-accepted"]["document"], (TRACKER, ""))
        status, out, _ = self.held(nvidia, self.report("amd", cases))
        self.assertEqual(status, 1, out)
        self.assertIn("  FAILED: the same text tracker-library is not in both documents of standard-accepted\n", out)


if __name__ == "__main__":
    unittest.main()
