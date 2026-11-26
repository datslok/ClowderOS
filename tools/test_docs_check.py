"""Tests of tools/docs_check.py, the checks that keep the docs true and small.

Run from the repo root: python -I tools/test_docs_check.py (docs/architecture/docs-check.md)
"""

import contextlib
import io
import sys
import tempfile
import unittest
from pathlib import Path

TOOLS_FOLDER = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_FOLDER))

import docs_check  # noqa: E402


# Each test builds a small repo of its own in a temporary folder: {relative path: text}.
class FakeRepo:
    def __init__(self, files):
        self.folder = tempfile.TemporaryDirectory()
        self.root = Path(self.folder.name)
        for path, text in files.items():
            self.write(path, text)

    def write(self, path, text):
        file = self.root / path
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text(text, encoding="utf-8", newline="\n")

    def close(self):
        self.folder.cleanup()


class RepoTest(unittest.TestCase):
    def repo(self, files):
        repo = FakeRepo(files)
        self.addCleanup(repo.close)
        return repo.root

    def assertOneProblem(self, problems, *parts):
        self.assertEqual(len(problems), 1, problems)
        for part in parts:
            self.assertIn(part, problems[0])


class Budgets(RepoTest):
    def test_files_at_their_budget_pass(self):
        root = self.repo({
            "CLAUDE.md": "x" * 8 * 1024,
            ".claude/rules/docs.md": "x" * 4 * 1024,
            ".claude/skills/drive/SKILL.md": "x" * 4 * 1024,
            "src/mm/CLAUDE.md": "x" * 4 * 1024,
            "README.md": "x" * 20 * 1024,
            "docs/architecture/build.md": "x" * 20 * 1024,
            "docs/research/PLAN.md": "x" * 20 * 1024,
            "docs/BUILDLOG.md": "x" * 30 * 1024,
        })
        self.assertEqual(docs_check.check_budgets(root), [])

    def test_each_kind_of_file_one_byte_over_is_named(self):
        cases = {
            "CLAUDE.md": 8,
            ".claude/rules/docs.md": 4,
            ".claude/skills/drive/SKILL.md": 4,
            "src/mm/CLAUDE.md": 4,
            "README.md": 20,
            "docs/architecture/build.md": 20,
            "docs/research/PLAN.md": 20,
            "docs/BUILDLOG.md": 30,
            "docs/buildlog/phase-0.md": 30,
        }
        for path, kilobytes in cases.items():
            with self.subTest(path=path):
                root = self.repo({path: "x" * (kilobytes * 1024 + 1)})
                self.assertOneProblem(docs_check.check_budgets(root), path, f"{kilobytes} KB")

    # Others' code is not ours to keep small.
    def test_vendored_docs_are_skipped(self):
        root = self.repo({"external/limine/README.md": "x" * 21 * 1024})
        self.assertEqual(docs_check.check_budgets(root), [])


class RuleLines(RepoTest):
    def test_a_wall_of_prose_in_a_rule_file_is_named_with_its_line(self):
        root = self.repo({".claude/rules/docs.md": "# Docs\n\n" + "word " * 81 + "\n"})
        self.assertOneProblem(docs_check.check_rule_lines(root), ".claude/rules/docs.md:3")

    def test_table_rows_and_code_blocks_may_be_long(self):
        long = "x" * 500
        root = self.repo({"CLAUDE.md": f"| {long} |\n```\n{long}\n```\n" + "short line\n"})
        self.assertEqual(docs_check.check_rule_lines(root), [])

    def test_only_files_claude_reads_as_rules_are_checked(self):
        root = self.repo({"docs/architecture/build.md": "word " * 100 + "\n"})
        self.assertEqual(docs_check.check_rule_lines(root), [])


class RoadmapSteps(RepoTest):
    def test_a_long_step_is_named_with_its_line(self):
        root = self.repo({"ROADMAP.md": "# Roadmap\n\n- [ ] " + "x" * 121 + "\n- [x] short\n"})
        self.assertOneProblem(docs_check.check_roadmap_steps(root), "ROADMAP.md:3", "121")

    def test_a_step_of_120_characters_passes(self):
        root = self.repo({"ROADMAP.md": "- [ ] " + "x" * 120 + "\n"})
        self.assertEqual(docs_check.check_roadmap_steps(root), [])

    def test_code_and_link_targets_do_not_count(self):
        step = "x" * 100 + " `" + "a" * 50 + "` [plan](" + "docs/" * 20 + ")"
        root = self.repo({"ROADMAP.md": "- [ ] " + step + "\n"})
        self.assertEqual(docs_check.check_roadmap_steps(root), [])

    def test_substeps_are_steps_too(self):
        root = self.repo({"ROADMAP.md": "- [ ] Step\n  - [ ] 1. " + "x" * 120 + "\n"})
        self.assertOneProblem(docs_check.check_roadmap_steps(root), "ROADMAP.md:2")

    def test_other_lines_are_not_steps(self):
        root = self.repo({"ROADMAP.md": "Milestone: " + "x" * 200 + "\n- plain bullet " + "x" * 200 + "\n"})
        self.assertEqual(docs_check.check_roadmap_steps(root), [])


class Status(RepoTest):
    ROADMAP = "# Roadmap\n\n**Status:** phase 0 done; phase 1 in progress.\n"

    def test_the_same_phase_passes(self):
        root = self.repo({"README.md": "**Status:** phase 0 is done. Now phase 1.\n", "ROADMAP.md": self.ROADMAP})
        self.assertEqual(docs_check.check_status(root), [])

    def test_the_highest_phase_named_counts(self):
        root = self.repo({"README.md": "**Status:** phase 1, after phase 0.\n", "ROADMAP.md": self.ROADMAP})
        self.assertEqual(docs_check.check_status(root), [])

    def test_a_different_phase_is_named_with_both(self):
        root = self.repo({"README.md": "# OS\n\n**Status:** phase 0 in progress.\n", "ROADMAP.md": self.ROADMAP})
        self.assertOneProblem(docs_check.check_status(root), "README.md:3", "phase 0", "phase 1")

    def test_a_missing_status_is_a_problem(self):
        root = self.repo({"README.md": "# OS\n\nNo status here.\n", "ROADMAP.md": self.ROADMAP})
        self.assertOneProblem(docs_check.check_status(root), "README.md", "no **Status:** line")

    def test_a_status_naming_no_phase_is_a_problem(self):
        root = self.repo({"README.md": "**Status:** phase 1.\n", "ROADMAP.md": "**Status:** just started.\n"})
        self.assertOneProblem(docs_check.check_status(root), "ROADMAP.md", "no **Status:** line")

    def test_without_both_files_there_is_nothing_to_compare(self):
        root = self.repo({"ROADMAP.md": self.ROADMAP})
        self.assertEqual(docs_check.check_status(root), [])


class MakeTargets(RepoTest):
    MAKEFILE = ".PHONY: all test boot-test\nall: $(KERNEL)\n$(KERNEL): src/a.c\nclean:\nbuild/x.o: src/x.c\n"

    def check(self, files):
        return docs_check.check_make_targets(self.repo({"Makefile": self.MAKEFILE, **files}))

    def test_targets_that_exist_pass(self):
        readme = "Run `make`, `make test`, `make -B boot-test`, `make V=1 all` or `make -j 8 clean`.\n"
        self.assertEqual(self.check({"README.md": readme}), [])

    def test_a_missing_target_is_named_with_its_line(self):
        problems = self.check({"README.md": "# OS\n\nRun `make boot-tests`.\n"})
        self.assertOneProblem(problems, "README.md:3", "`make boot-tests`")

    def test_a_target_after_a_separator_is_checked(self):
        problems = self.check({"README.md": "`make test | tail` then `make test && make tset`\n"})
        self.assertOneProblem(problems, "tset")

    def test_commands_in_code_blocks_are_checked(self):
        skill = "Run:\n\n```\n$env:PATH = \"x\"; make tset > log\n```\n"
        problems = self.check({".claude/skills/drive/SKILL.md": skill})
        self.assertOneProblem(problems, ".claude/skills/drive/SKILL.md:4", "tset")

    def test_prose_and_placeholders_pass(self):
        readme = "Make sure to make tests. `make <target>` builds one; `remake test` is another tool.\n"
        self.assertEqual(self.check({"README.md": readme}), [])

    def test_history_docs_may_name_old_targets(self):
        self.assertEqual(self.check({"docs/BUILDLOG.md": "`make old`\n", "ROADMAP.md": "`make planned`\n"}), [])

    def test_only_rules_and_phony_names_are_targets(self):
        makefile = self.MAKEFILE + "X := a:b\n-include $(OBJECTS:.o=.d)\n# note: c\n\t@echo d: e\n%.o: %.c\n"
        root = self.repo({"Makefile": makefile})
        targets = docs_check.makefile_targets(root / "Makefile")
        self.assertEqual(targets, {"all", "test", "boot-test", "clean", "build/x.o"})

    # Targets the makefile makes in a loop are named once, in a list it puts on .PHONY: that list is read.
    def test_a_listed_variable_on_phony_names_its_targets(self):
        makefile = self.MAKEFILE + "TESTS_LIST := one two\nLATER = three\n.PHONY: $(TESTS_LIST) $(LATER) $(NONE)\n"
        root = self.repo({"Makefile": makefile})
        targets = docs_check.makefile_targets(root / "Makefile")
        self.assertIn("one", targets)
        self.assertIn("two", targets)
        self.assertNotIn("three", targets)

    # As make reads it: a line ending in a backslash goes on with the next.
    def test_a_list_may_go_on_over_lines(self):
        makefile = self.MAKEFILE + "TESTS_LIST := one two \\\n    three\n.PHONY: $(TESTS_LIST)\n"
        root = self.repo({"Makefile": makefile})
        targets = docs_check.makefile_targets(root / "Makefile")
        self.assertTrue({"one", "two", "three"} <= targets)

    def test_without_a_makefile_there_is_nothing_to_check(self):
        root = self.repo({"README.md": "`make anything`\n"})
        self.assertEqual(docs_check.check_make_targets(root), [])


class Links(RepoTest):
    FILES = {"ROADMAP.md": "x\n", "docs/OS_GUIDE.md": "x\n", "docs/architecture/build.md": "x\n",
             "docs/my notes.md": "x\n", "docs/pic.png": "x"}

    def check(self, files):
        return docs_check.check_links(self.repo({**self.FILES, **files}))

    def test_links_that_exist_pass(self):
        readme = ("[road](ROADMAP.md) [guide](docs/OS_GUIDE.md#chapter-0) [docs](docs/) [root](/ROADMAP.md)\n"
                  '![pic](docs/pic.png "a title") [notes](<docs/my notes.md>) [notes](docs/my%20notes.md)\n')
        build = "[guide](../OS_GUIDE.md) [road](../../ROADMAP.md) [self](build.md)\n"
        self.assertEqual(self.check({"README.md": readme, "docs/architecture/build.md": build}), [])

    def test_a_missing_file_is_named_with_its_line(self):
        problems = self.check({"README.md": "# OS\n\n[plan](docs/PLAN.md)\n"})
        self.assertOneProblem(problems, "README.md:3", "docs/PLAN.md")

    def test_links_are_found_from_the_docs_own_folder(self):
        problems = self.check({"docs/architecture/build.md": "[guide](docs/OS_GUIDE.md)\n"})
        self.assertOneProblem(problems, "docs/architecture/build.md:1", "docs/OS_GUIDE.md")

    def test_the_case_must_match_as_on_github(self):
        problems = self.check({"README.md": "[guide](docs/os_guide.md) [road](roadmap.md)\n"})
        self.assertEqual(len(problems), 2, problems)

    def test_a_link_out_of_the_repo_is_a_problem(self):
        self.assertOneProblem(self.check({"README.md": "[up](../other/README.md)\n"}), "outside the repo")

    def test_web_links_and_anchors_pass(self):
        readme = "[web](https://example.com/x.md) [files](ftp://example.com/x.md) [here](#status)\n"
        self.assertEqual(self.check({"README.md": readme}), [])

    def test_links_in_code_are_examples(self):
        readme = "Write `[a](missing.md)`.\n\n```\n[b](missing.md)\n```\n"
        self.assertEqual(self.check({"README.md": readme}), [])

    def test_reference_definitions_are_checked(self):
        problems = self.check({"README.md": "See [the plan][plan].\n\n[plan]: docs/PLAN.md\n"})
        self.assertOneProblem(problems, "README.md:3", "docs/PLAN.md")

    def test_history_docs_are_checked_too(self):
        problems = self.check({"docs/BUILDLOG.md": "[gone](docs/GONE.md)\n"})
        self.assertOneProblem(problems, "docs/BUILDLOG.md:1")


class DonePhases(RepoTest):
    ROADMAP = "# Roadmap\n\n## Phase 0: Foundations (done)\n\n## Phase 1: Boot\n\n## Phase 2: Memory (done, Nov 25-27 2026)\n"

    def check(self, files):
        return docs_check.check_done_phases(self.repo({"ROADMAP.md": self.ROADMAP, **files}))

    def test_done_phases_are_the_roadmaps_headings_marked_done(self):
        root = self.repo({"ROADMAP.md": self.ROADMAP})
        self.assertEqual(docs_check.done_phases(root), {0, 2})

    def test_a_done_phase_in_brackets_is_named_with_its_line(self):
        problems = self.check({"CLAUDE.md": "# Rules\n\nA hook (phase 0) checks it.\n"})
        self.assertOneProblem(problems, "CLAUDE.md:3", "phase 0", "done")

    def test_any_bracket_naming_a_done_phase_counts(self):
        self.assertOneProblem(self.check({"README.md": "Logs (from phase 2 on) go to serial.\n"}), "phase 2")
        self.assertOneProblem(self.check({"README.md": "Logs (Phase 2) go to serial.\n"}), "phase 2")

    def test_phases_ahead_and_plain_mentions_pass(self):
        readme = "**Status:** phase 0 is done; now phase 1. A console (phase 1) and a heap (phase 3).\n"
        self.assertEqual(self.check({"README.md": readme}), [])

    def test_future_wording_must_name_a_phase(self):
        problems = self.check({".claude/rules/docs.md": "The check fails, once built.\nUntil it is built, count.\n"})
        self.assertEqual(len(problems), 2, problems)
        self.assertIn("no phase", problems[0])

    def test_future_wording_about_a_phase_ahead_passes(self):
        self.assertEqual(self.check({"CLAUDE.md": "The panic screen, once built (phase 1), shows it.\n"}), [])

    def test_future_wording_about_a_done_phase_is_one_problem(self):
        problems = self.check({"CLAUDE.md": "The hook, once built (phase 0), checks it.\n"})
        self.assertOneProblem(problems, "CLAUDE.md:1", "phase 0")

    def test_future_wording_about_a_done_phase_out_of_brackets_fails(self):
        problems = self.check({"CLAUDE.md": "The hook, once built in phase 0, checks it.\n"})
        self.assertOneProblem(problems, "CLAUDE.md:1", "once built", "phase 0")

    def test_code_comments_are_checked(self):
        problems = self.check({"src/kernel/main.c": "// A stand-in until the console (phase 2).\nint x;\n"})
        self.assertOneProblem(problems, "src/kernel/main.c:1")

    def test_history_docs_and_code_examples_pass(self):
        old = "The hook (phase 0), once built.\n"
        self.assertEqual(self.check({
            "docs/BUILDLOG.md": old, "docs/research/PLAN.md": old, "docs/OS_GUIDE.md": old,
            "README.md": "Example:\n\n```\n" + old + "```\n", "tools/test_docs_check.py": old,
            "docs/architecture/docs-check.md": "Fails on `(phase 0)` and `once built`.\n",
        }), [])


class Paths(RepoTest):
    def test_paths_that_exist_pass(self):
        root = self.repo({
            "CLAUDE.md": "See `tools/check.py`, `src/mm/`, `mm/page.h`, `mm/page`, `page.c` and `kernel.ld`.\n",
            "tools/check.py": "",
            "src/mm/page.h": "",
            "src/mm/page.c": "",
            "src/arch/kernel.ld": "",
        })
        self.assertEqual(docs_check.check_paths(root), [])

    def test_a_missing_path_is_named_with_its_doc(self):
        root = self.repo({"docs/architecture/a.md": "Covers: `src/a/`\n\nRead `tools/gone.py`.\n"})
        problems = docs_check.check_paths(root)
        self.assertEqual(len(problems), 2, problems)
        self.assertIn("docs/architecture/a.md:3: `tools/gone.py`", problems[1])

    def test_a_missing_bare_file_name_is_named(self):
        root = self.repo({"README.md": "Run `gone.ps1` and see `gone.c`.\n"})
        problems = docs_check.check_paths(root)
        self.assertEqual(len(problems), 2, problems)
        self.assertIn("`gone.ps1`", problems[0])
        self.assertIn("`gone.c`", problems[1])

    # Placeholders, wildcards, commands, flags, Windows paths, links, build outputs and other names are not paths.
    def test_things_that_are_not_repo_paths_are_skipped(self):
        spans = ["docs/<name>.md", "*.md", "-Arguments", "tests.exe page", r"E:\Code", "https://a.org/b",
                 "build/tests.exe", "tests.exe", "test_times.txt", ".gitattributes", "TEST_VALUE(value)",
                 "~/.clowderos-private.txt", "/proc", "/dev/null", "/sys/class/drm"]
        root = self.repo({"CLAUDE.md": " ".join(f"`{span}`" for span in spans) + "\n"})
        self.assertEqual(docs_check.check_paths(root), [])

    def test_plans_history_and_research_may_name_what_does_not_exist_yet(self):
        root = self.repo({
            "ROADMAP.md": "- [ ] `src/mm/buddy.c`\n",
            "docs/BUILDLOG.md": "`src/old.c` was dropped.\n",
            "docs/research/PLAN.md": "`src/net/` later.\n",
        })
        self.assertEqual(docs_check.check_paths(root), [])

    def test_code_blocks_are_skipped(self):
        root = self.repo({"CLAUDE.md": "```\n`src/example.c`\n```\n"})
        self.assertEqual(docs_check.check_paths(root), [])

    # The layout table is the plan for src/: its folders may be named before they exist, with or without src/, but not
    # files in them.
    def test_a_planned_folder_of_the_layout_may_be_named(self):
        root = self.repo({
            "docs/LAYOUT.md": "| 5 | `acpi/` | Tables |\n",
            "CLAUDE.md": "uACPI only in `acpi/` (`src/acpi/`), as in `acpi/tables.h`.\n",
        })
        self.assertOneProblem(docs_check.check_paths(root), "CLAUDE.md:1", "`acpi/tables.h`")


class Index(RepoTest):
    def test_every_doc_listed_passes(self):
        root = self.repo({
            "docs/INDEX.md": "| `docs/architecture/build.md` | Build |\n| `docs/BUILDLOG.md` | Log |\n",
            "docs/architecture/build.md": "",
            "docs/BUILDLOG.md": "",
        })
        self.assertEqual(docs_check.check_index(root), [])

    def test_a_doc_missing_from_the_index_is_named(self):
        root = self.repo({"docs/INDEX.md": "# Docs index\n", "docs/architecture/build.md": ""})
        self.assertOneProblem(docs_check.check_index(root), "docs/architecture/build.md", "docs/INDEX.md")


class Coverage(RepoTest):
    def test_code_under_a_covers_prefix_passes(self):
        root = self.repo({
            "docs/architecture/mm.md": "# Memory\n\nCovers: `src/mm/`, `tests/`, `tools/check.py`\n",
            "src/mm/page.c": "",
            "tests/test.h": "",
            "tools/check.py": "",
        })
        self.assertEqual(docs_check.check_coverage(root), [])

    def test_code_no_covers_line_claims_is_named(self):
        root = self.repo({
            "docs/architecture/mm.md": "Covers: `src/mm/`\n",
            "src/mm/page.c": "",
            "src/arch/entry.S": "",
            "src/arch/kernel.ld": "",
            "tools/check.py": "",
        })
        problems = docs_check.check_coverage(root)
        self.assertEqual(len(problems), 3, problems)
        self.assertIn("src/arch/entry.S", problems[0])
        self.assertIn("src/arch/kernel.ld", problems[1])
        self.assertIn("tools/check.py", problems[2])

    # Each prefix with the doc claiming it, which the hooks' docs reminder names.
    def test_covering_docs(self):
        root = self.repo({
            "docs/architecture/mm.md": "Covers: `src/mm/`\n",
            "docs/architecture/hooks.md": "# Hooks\n\nCovers: `tools/hooks/`, `.claude/settings.json`\n",
        })
        self.assertEqual(docs_check.covering_docs(root), {"src/mm/": "docs/architecture/mm.md",
                                                          "tools/hooks/": "docs/architecture/hooks.md",
                                                          ".claude/settings.json": "docs/architecture/hooks.md"})

    def test_only_the_covers_line_claims(self):
        root = self.repo({"docs/architecture/mm.md": "Covers: `src/mm/`\n\nSee `src/sched/`.\n",
                          "src/sched/thread.c": ""})
        self.assertOneProblem(docs_check.check_coverage(root), "src/sched/thread.c")


LAYOUT = """# Source layout

| Layer | Folder | Holds |
|---|---|---|
| 0 | `lib/` | Basics |
| 2 | `boot/` | Limine's hand-over |
| 3 | `log/` | Serial |
| 3 | `settings/` | Settings |
| 4 | `mm/` | Memory |
| 5 | `acpi/` | Tables |
| 17 | `init/` | Entry |
"""


class LayeredTest(RepoTest):
    def layered_repo(self, files):
        return self.repo({"docs/LAYOUT.md": LAYOUT, **files})


class Layers(LayeredTest):
    def test_includes_from_lower_layers_and_the_own_folder_pass(self):
        root = self.layered_repo({
            "src/mm/page.c": '#include "mm/page.h"\n#include "log/log.h"\n#include "lib/string.h"\n',
            "src/log/log.h": "#include <stdint.h>\n",
            "src/init/main.c": '#include "mm/page.h"\n',
        })
        self.assertEqual(docs_check.check_layers(root), [])

    def test_an_include_from_a_higher_layer_is_named_with_its_line(self):
        root = self.layered_repo({"src/lib/string.c": '#include "lib/string.h"\n#include "mm/page.h"\n'})
        self.assertOneProblem(docs_check.check_layers(root), "src/lib/string.c:2", "`mm/page.h`")

    def test_an_include_from_another_folder_of_the_same_layer_is_named(self):
        root = self.layered_repo({"src/log/serial.c": '#include "settings/settings.h"\n'})
        self.assertOneProblem(docs_check.check_layers(root), "src/log/serial.c:1", "`settings/settings.h`")

    def test_includes_must_name_their_folder_from_the_src_root(self):
        root = self.layered_repo({"src/mm/page.c": '#include "page.h"\n#include "../lib/string.h"\n'})
        problems = docs_check.check_layers(root)
        self.assertEqual(len(problems), 2, problems)
        self.assertIn("src/mm/page.c:1", problems[0])
        self.assertIn("src/mm/page.c:2", problems[1])

    def test_assembly_is_checked_too(self):
        root = self.layered_repo({"src/lib/entry.S": '#include "mm/page.h"\n'})
        self.assertOneProblem(docs_check.check_layers(root), "src/lib/entry.S:1")

    def test_folders_missing_from_the_layout_are_named(self):
        root = self.layered_repo({"src/mystery/a.c": "", "src/mm/b.c": '#include "nowhere/x.h"\n'})
        problems = docs_check.check_layers(root)
        self.assertEqual(len(problems), 2, problems)
        self.assertIn("src/mm/b.c:1", problems[0])
        self.assertIn("src/mystery", problems[1])

    def test_commented_out_includes_are_not_includes(self):
        root = self.layered_repo({"src/lib/string.c": '// #include "mm/page.h"\n'})
        self.assertEqual(docs_check.check_layers(root), [])


class VendoredHeaders(LayeredTest):
    def test_each_vendored_header_in_its_own_folder_passes(self):
        root = self.layered_repo({
            "src/boot/handover.c": "#include <limine.h>\n",
            "src/acpi/tables.c": '#include <uacpi/uacpi.h>\n#include "uacpi/tables.h"\n',
        })
        self.assertEqual(docs_check.check_vendored_headers(root), [])

    def test_other_headers_pass_everywhere(self):
        root = self.layered_repo({"src/lib/string.c": "#include <stdint.h>\n#include <stddef.h>\n#include <mylimine.h>\n"})
        self.assertEqual(docs_check.check_vendored_headers(root), [])

    def test_a_vendored_header_elsewhere_is_named_with_its_line_and_owner(self):
        root = self.layered_repo({"src/mm/page.c": '#include "mm/page.h"\n#include <Limine.h>\n'})
        self.assertOneProblem(docs_check.check_vendored_headers(root), "src/mm/page.c:2", "`Limine.h`", "src/boot/")

    def test_each_vendored_header_is_named_in_either_kind_of_include(self):
        root = self.layered_repo({"src/mm/page.c": (
            '#include <limine.h>\n#include "limine.h"\n#include <uacpi/uacpi.h>\n#include "uacpi/types.h"\n')})
        problems = docs_check.check_vendored_headers(root)
        self.assertEqual([problem.split(":")[1] for problem in problems], ["1", "2", "3", "4"])
        self.assertIn("src/acpi/", problems[2])

    def test_commented_out_vendored_headers_are_not_includes(self):
        root = self.layered_repo({"src/lib/string.c": "// #include <limine.h>\n"})
        self.assertEqual(docs_check.check_vendored_headers(root), [])


TWELVE = "one two three four five six seven eight nine ten eleven twelve"


class Repeats(RepoTest):
    def test_twelve_words_in_two_docs_are_named_with_both_docs(self):
        root = self.repo({"README.md": f"Intro. {TWELVE}.\n", "docs/architecture/a.md": f"{TWELVE} and more\n"})
        self.assertOneProblem(docs_check.check_repeats(root), "README.md", "docs/architecture/a.md", TWELVE)

    def test_eleven_shared_words_pass(self):
        eleven = TWELVE.rsplit(" ", 1)[0]
        root = self.repo({"README.md": f"{eleven} x\n", "docs/architecture/a.md": f"{eleven} y\n"})
        self.assertEqual(docs_check.check_repeats(root), [])

    def test_case_punctuation_and_line_breaks_do_not_hide_a_repeat(self):
        shouted = TWELVE.upper().replace(" ", ", ", 3).replace("SEVEN ", "SEVEN\n")
        root = self.repo({"README.md": f"{TWELVE}\n", "docs/architecture/a.md": f"{shouted}\n"})
        self.assertEqual(len(docs_check.check_repeats(root)), 1)

    def test_a_pair_of_docs_is_named_once(self):
        thirteen = f"{TWELVE} thirteen fourteen"
        root = self.repo({"README.md": f"{thirteen}\n", "docs/architecture/a.md": f"{thirteen}\n"})
        self.assertEqual(len(docs_check.check_repeats(root)), 1)

    def test_each_pair_sharing_a_run_is_named(self):
        root = self.repo({"README.md": TWELVE, "docs/architecture/a.md": TWELVE, "docs/architecture/b.md": TWELVE})
        self.assertEqual(len(docs_check.check_repeats(root)), 2)

    def test_a_repeat_within_one_doc_passes(self):
        root = self.repo({"README.md": f"{TWELVE}\n\n{TWELVE}\n"})
        self.assertEqual(docs_check.check_repeats(root), [])

    def test_plans_history_research_and_code_blocks_may_repeat(self):
        root = self.repo({
            "docs/architecture/a.md": f"{TWELVE}\n```\nsome code {TWELVE}\n```\n",
            "ROADMAP.md": TWELVE,
            "docs/BUILDLOG.md": TWELVE,
            "docs/research/PLAN.md": TWELVE,
            "README.md": f"```\n{TWELVE}\n```\n",
        })
        self.assertEqual(docs_check.check_repeats(root), [])


class Report(RepoTest):
    def test_dates_in_current_docs_are_warned_of(self):
        root = self.repo({"README.md": "Built 2026-11-25.\nFixed on Nov 25.\n"})
        warnings = docs_check.docs_warnings(root)
        self.assertEqual(len(warnings), 2, warnings)
        self.assertIn("README.md:1", warnings[0])
        self.assertIn("README.md:2", warnings[1])

    def test_measurements_are_warned_of(self):
        root = self.repo({"README.md": "A frame takes 16 ms.\n"})
        self.assertEqual(len(docs_check.docs_warnings(root)), 1)

    def test_dates_in_code_in_code_blocks_or_in_history_are_not(self):
        root = self.repo({
            "README.md": "Run `--since 2026-11-25`.\n```\nNov 25\n```\n",
            "docs/BUILDLOG.md": "## Nov 25\n",
        })
        self.assertEqual(docs_check.docs_warnings(root), [])

    def test_names_the_code_has_pass(self):
        root = self.repo({
            "src/mm/page.h": "struct PageTable {\n    int pageCount;\n};\nvoid pageMap(void);\nint MAX_PAGE_ORDER = 10;\n",
            "Makefile": "KERNEL_CFLAGS := -O2\n",
            "README.md": "`PageTable`, `pageMap()`, `PAGE_ORDER`, `KERNEL_CFLAGS`, `page`, `quit`, `make`\n",
        })
        self.assertEqual(docs_check.docs_warnings(root), [])

    def test_hex_numbers_are_not_names(self):
        root = self.repo({"README.md": "After `E0` the next byte is `A0`-`BF`; after `ED` it is `80`-`9F`.\n"})
        self.assertEqual(docs_check.docs_warnings(root), [])

    # The docs check's own tests hold made-up names as data; they are not code.
    def test_names_only_in_the_docs_checks_tests_are_missing(self):
        root = self.repo({"tools/test_docs_check.py": "OldAllocator = 1\n", "README.md": "`OldAllocator`\n"})
        self.assertEqual(len(docs_check.docs_warnings(root)), 1)

    def test_a_name_of_several_missing_parts_is_warned_of_once(self):
        root = self.repo({"README.md": "`BlockDevice::readSectors`\n"})
        self.assertEqual(len(docs_check.docs_warnings(root)), 1)

    def test_a_name_the_code_no_longer_has_is_warned_of_once(self):
        root = self.repo({
            "src/mm/page.h": "struct PageTable {};\n",
            "README.md": "`OldAllocator` and `OldAllocator` and `PageTable::gone`\n",
        })
        warnings = docs_check.docs_warnings(root)
        self.assertEqual(len(warnings), 2, warnings)
        self.assertIn("`OldAllocator`", warnings[0])
        self.assertIn("`PageTable::gone`", warnings[1])

    def test_the_report_prints_warnings_and_never_fails(self):
        root = self.repo({"README.md": "Built 2026-11-25.\n", "CLAUDE.md": "x\n" * 5000})
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            code = docs_check.main(["--report"], root)
        self.assertEqual(code, 0)
        self.assertIn("README.md:1", output.getvalue())
        self.assertIn("1 docs warnings", output.getvalue())

    def test_the_check_fails_on_problems_and_ignores_warnings(self):
        root = self.repo({"README.md": "Built 2026-11-25.\n", "CLAUDE.md": "x\n" * 5000})
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            code = docs_check.main([], root)
        self.assertEqual(code, 1)
        self.assertIn("CLAUDE.md", output.getvalue())
        self.assertNotIn("2026-11-25", output.getvalue())


class WholeRun(RepoTest):
    def test_a_clean_repo_has_no_problems(self):
        root = self.repo({"CLAUDE.md": "# Rules\n\nShort.\n", "ROADMAP.md": "- [ ] A step\n"})
        self.assertEqual(docs_check.all_problems(root), [])

    def test_problems_from_every_check_are_gathered(self):
        root = self.repo({
            "CLAUDE.md": "short line\n" * 900,
            "Makefile": "all:\n",
            "README.md": "**Status:** phase 2. Run `make tset`. [Gone](GONE.md).\nOnce built, it runs.\n",
            "ROADMAP.md": "**Status:** phase 1.\n\n- [ ] " + "x" * 200 + "\n",
        })
        self.assertEqual(len(docs_check.all_problems(root)), 6)


if __name__ == "__main__":
    # The report on stdout: PowerShell 5.1 wraps a program's stderr in error records, which clutter the suite's log.
    unittest.main(testRunner=unittest.TextTestRunner(stream=sys.stdout))
