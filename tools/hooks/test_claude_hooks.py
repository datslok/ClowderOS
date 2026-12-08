"""Tests of tools/hooks/claude_hooks.py, the checks Claude Code runs around Claude's tool calls.

Run from the repo root: python -I tools/hooks/test_claude_hooks.py (docs/architecture/hooks.md)
"""

import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
import unittest.mock
from pathlib import Path

HOOKS_FOLDER = Path(__file__).resolve().parent
sys.path.insert(0, str(HOOKS_FOLDER))

import claude_hooks  # noqa: E402

SCRIPT = HOOKS_FOLDER / "claude_hooks.py"
REPO_ROOT = HOOKS_FOLDER.parents[1]


# Runs the hook script as Claude Code does: the check's name as argument, the event as JSON on stdin, the project's
# root in CLAUDE_PROJECT_DIR when given.
def run_hook(check, event, project=None):
    environment = dict(os.environ, CLAUDE_PROJECT_DIR=str(project)) if project is not None else None
    return subprocess.run([sys.executable, "-I", str(SCRIPT), check], input=json.dumps(event), capture_output=True,
                          text=True, encoding="utf-8", timeout=60, env=environment)


class ReadingTheEvent(unittest.TestCase):
    # PowerShell pipes put a byte-order mark before the JSON; a hook that crashed on it would let every call through.
    def test_byte_order_mark_is_skipped(self):
        event = {"tool_name": "Write", "tool_input": {"file_path": "a.c"}}
        stream = io.BytesIO(b"\xef\xbb\xbf" + json.dumps(event).encode("utf-8"))
        self.assertEqual(claude_hooks.read_event(stream), event)

    # Some events come with nothing on stdin.
    def test_empty_input_is_an_empty_event(self):
        self.assertEqual(claude_hooks.read_event(io.BytesIO(b"")), {})


class Answers(unittest.TestCase):
    # A block exits 2 with the reason on stderr, which Claude Code shows to Claude.
    def test_block_exits_2(self):
        with self.assertRaises(SystemExit) as stop:
            with unittest.mock.patch("sys.stderr", new_callable=io.StringIO) as stderr:
                claude_hooks.block("no")
        self.assertEqual((stop.exception.code, stderr.getvalue()), (2, "no\n"))

    # A question goes to the user through the permission JSON.
    def test_ask_is_a_permission_question(self):
        with unittest.mock.patch("sys.stdout", new_callable=io.StringIO) as stdout:
            claude_hooks.ask("slow")
        decision = json.loads(stdout.getvalue())["hookSpecificOutput"]
        self.assertEqual((decision["hookEventName"], decision["permissionDecision"],
                          decision["permissionDecisionReason"]), ("PreToolUse", "ask", "slow"))

    # A reminder reaches both Claude (additionalContext) and the user (systemMessage).
    def test_remind_reaches_both(self):
        with unittest.mock.patch("sys.stdout", new_callable=io.StringIO) as stdout:
            claude_hooks.remind("docs")
        answer = json.loads(stdout.getvalue())
        self.assertEqual((answer["systemMessage"], answer["hookSpecificOutput"]["additionalContext"]), ("docs", "docs"))


class SplittingCommands(unittest.TestCase):
    # Each program a line runs, by its bare name, after PowerShell's & and bash's VAR=value.
    def test_programs(self):
        line = ('$env:PATH = "C:\\msys64\\ucrt64\\bin;" + $env:PATH; & "build/tests.exe" page '
                "&& CC=clang C:\\msys64\\usr\\bin\\Make.EXE -C . | tail")
        self.assertEqual([command.program for command in claude_hooks.commands_run(line)],
                         ["$env:path", "tests", "make", "tail"])

    # A ; or | inside quotes is part of a message, not a break between commands; heredoc bodies run nothing.
    def test_quotes_and_heredocs(self):
        line = "git commit -m \"x; make ltp | y\"\ncat > a.txt <<'EOF'\nmake kselftest\nEOF\necho done"
        self.assertEqual([command.program for command in claude_hooks.commands_run(line)], ["git", "cat", "echo"])

    # Quoted text is emptied in the words but kept in the text, where a flag may hide.
    def test_quoted_text(self):
        command = claude_hooks.commands_run('make KERNEL_CFLAGS="-O2 -DNDEBUG" kernel')[0]
        self.assertEqual(command.words, ["make", 'KERNEL_CFLAGS=""', "kernel"])
        self.assertEqual(command.text, 'make KERNEL_CFLAGS="-O2 -DNDEBUG" kernel')


class ForbiddenFlags(unittest.TestCase):
    # -DNDEBUG removes the asserts the tests rely on; -ffast-math and -Ofast change floating-point results.
    def test_flags_in_builds_are_blocked(self):
        for line in ['make KERNEL_CFLAGS="-O2 -DNDEBUG"', "clang -ffast-math -c a.c", "make TEST_CFLAGS=-Ofast",
                     '$env:CFLAGS = "-ffast-math"; make', "CFLAGS=-ffast-math make tests", "clang -D NDEBUG x.c",
                     "C:\\msys64\\ucrt64\\bin\\clang.exe -DNDEBUG -c a.c"]:
            self.assertIsNotNone(claude_hooks.forbidden_flags(line), line)

    # Searching for the flags, or writing about them, is not building with them.
    def test_mentions_pass(self):
        for line in ['grep -n -E "NDEBUG|fast-math" Makefile', "make tests", 'git log --grep "-DNDEBUG"',
                     'git commit -m "never -ffast-math; make stays clean"']:
            self.assertIsNone(claude_hooks.forbidden_flags(line), line)

    # The Makefile: a flag in its text is blocked, in a comment it is not; other files may name the flags.
    def test_build_files(self):
        self.assertIsNotNone(claude_hooks.forbidden_flags_in_build_file("E:/r/Makefile", "WARNINGS := -DNDEBUG\n"))
        self.assertIsNotNone(claude_hooks.forbidden_flags_in_build_file("E:/r/mk/kernel.mk", "X := -Ofast\n"))
        self.assertIsNone(claude_hooks.forbidden_flags_in_build_file(
            "E:/r/Makefile", "# Never -DNDEBUG or -ffast-math (they break the tests).\n"))
        self.assertIsNone(claude_hooks.forbidden_flags_in_build_file("E:/r/docs/a.md", "Never -ffast-math.\n"))


class SlowRuns(unittest.TestCase):
    # Linux's test suites take long: they ask the user first.
    def test_slow_targets_ask(self):
        for line in ["make ltp", "make -j8 kselftest", "make gvisor",
                     '$env:PATH = "C:\\msys64\\usr\\bin;" + $env:PATH; make ltp']:
            self.assertIsNotNone(claude_hooks.slow_run(line), line)

    # The routine builds, and text that only names the slow targets, pass.
    def test_routine_passes(self):
        for line in ["make", "make test", "powershell -File tools/visible_tests.ps1", 'git commit -m "make ltp later"',
                     "grep -rn kselftest docs", "make build/ltp-notes"]:
            self.assertIsNone(claude_hooks.slow_run(line), line)


class BootsDuringAGame(unittest.TestCase):
    # The suite, a boot test, the runner, QEMU itself and the scratchpad's scripts: each asks while Overwatch runs.
    def test_boots_ask(self):
        for line in ["make test", "make -j12 boot-elf-test", "make boot-test", "powershell -File tools/visible_tests.ps1",
                     "ls; python -I tools/qemu_run.py boot-test", "qemu-system-x86_64 -display none -name claude",
                     '$s="x"; & "$s\\boots.ps1" -Tests a', 'python -I "$s\\bootplants2.py"',
                     "& x/build.ps1 -Targets boot-ibrs-test", "python vdsoplants.py"]:
            self.assertIn("Overwatch", claude_hooks.game_question(line, lambda: True) or "", line)
            self.assertIsNone(claude_hooks.game_question(line, lambda: False), line)

    # Builds, unit tests, reading a boot's log and text about boots pass, the game not even looked for.
    def test_others_pass_without_a_look(self):
        for line in ["make", "make tests", "make build/boot-test.log", "build/tests.exe boot", "cat build/boot-test.log",
                     "python -I tools/test_qemu_run.py", "python -I tools/plant.py plants.txt", "& x/build.ps1 -Targets all",
                     'python x.py build/boot-elf-test.log', 'git commit -m "make test; boot-test"',
                     "grep -n boot-elf-test Makefile"]:
            self.assertIsNone(claude_hooks.game_question(line, self.fail), line)

    def test_the_commands_check_asks(self):
        event = {"tool_input": {"command": "make boot-test"}}
        with unittest.mock.patch.object(claude_hooks, "overwatch_runs", lambda: True), \
                unittest.mock.patch.object(claude_hooks, "ask") as ask:
            claude_hooks.check_commands(event)
        ask.assert_called_once()

    # The real process list, whatever runs; and what it looks for in a made-up one.
    def test_the_process_list_is_read(self):
        self.assertIsInstance(claude_hooks.overwatch_runs(), bool)
        for listed, runs in [('"Overwatch.exe","123","Console","1","9 K"', True), ("INFO: No tasks are running", False)]:
            with unittest.mock.patch.object(claude_hooks.subprocess, "run", return_value=unittest.mock.Mock(stdout=listed)):
                self.assertEqual(claude_hooks.overwatch_runs(), runs)


class MainBranch(unittest.TestCase):
    # Every commit straight onto main skips the branch flow, docs-only ones too (CLAUDE.md rule 12).
    def test_commit_on_main_is_blocked(self):
        for line in ['git commit -m "x"', "git add -A && git commit -q -F msg.txt", "git -C E:/Code/ClowderOS commit",
                     'git -c user.name=x commit -m "y"']:
            self.assertIsNotNone(claude_hooks.main_branch_problem(line, "main", False), line)

    # Finishing a merge (after resolving conflicts) commits on main legitimately.
    def test_commit_finishing_a_merge_passes(self):
        self.assertIsNone(claude_hooks.main_branch_problem("git commit --no-edit", "main", True))

    # Feature branches commit freely; commands that only mention a commit pass.
    def test_other_commands_pass(self):
        self.assertIsNone(claude_hooks.main_branch_problem('git commit -m "x"', "claude-hooks", False))
        self.assertIsNone(claude_hooks.main_branch_problem('git log --grep "commit"', "main", False))
        self.assertIsNone(claude_hooks.main_branch_problem("git show HEAD:commit.txt", "main", False))

    # Merges into main keep the branch visible in history; stopping a merge is not a merge.
    def test_merges(self):
        self.assertIsNotNone(claude_hooks.main_branch_problem("git merge claude-hooks", "main", False))
        self.assertIsNotNone(claude_hooks.main_branch_problem("git merge --ff-only claude-hooks", "main", False))
        self.assertIsNone(claude_hooks.main_branch_problem("git merge --no-ff claude-hooks -m m", "main", False))
        self.assertIsNone(claude_hooks.main_branch_problem("git merge --abort", "main", True))
        self.assertIsNone(claude_hooks.main_branch_problem("git merge main", "claude-hooks", False))

    # A branch made earlier in the same command, joined by && so the commit runs only if it was made, is the
    # commit's branch (docs/MISTAKES.md).
    def test_branch_made_in_the_same_command(self):
        for line in ["git checkout -b x && git add -A && git commit -m y", "git switch -c x && git commit",
                     "git switch --create x && git commit", "git checkout -B x && git commit"]:
            self.assertEqual(claude_hooks.commit_branch(line, "main"), "x", line)
            self.assertIsNone(claude_hooks.main_branch_problem(line, "main", False), line)

    # Joined by anything but &&, the commit runs on main even when making the branch failed.
    def test_branch_made_without_and_is_main(self):
        for line in ["git switch -c x; git commit", "git switch -c x\ngit commit", "git switch -c x || git commit",
                     "git switch -c x && git add -A; git commit", "git commit && git switch -c x"]:
            self.assertEqual(claude_hooks.commit_branch(line, "main"), "main", line)
            self.assertIsNotNone(claude_hooks.main_branch_problem(line, "main", False), line)

    # The refusal says how to make the branch so the commit sees it.
    def test_refusal_says_how(self):
        self.assertIn("&&", claude_hooks.main_branch_problem("git switch -c x; git commit", "main", False))

    # Switching to an existing branch, or naming a file, is not making one.
    def test_other_checkouts_change_nothing(self):
        self.assertEqual(claude_hooks.commit_branch("git checkout a.txt && git commit", "main"), "main")
        self.assertEqual(claude_hooks.commit_branch("git commit", "feature"), "feature")


class Heredocs(unittest.TestCase):
    # The Bash tool turns \n in a heredoc's body into a real line break, breaking escapes (docs/MISTAKES.md).
    def test_backslash_in_a_body_is_blocked(self):
        for line in ["python - <<'EOF'\nprint('a\\nb')\nEOF", 'cat > a.c <<EOF\nx = "\\t";\nEOF\nls']:
            self.assertIsNotNone(claude_hooks.heredoc_problem(line), line)

    # A heredoc feeding an interpreter is program text, where an escape changed on the way does harm, backslash or
    # not; docs were edited so three times against the tooling rule (docs/MISTAKES.md).
    def test_feeding_an_interpreter_is_blocked(self):
        for line in ["python - <<'EOF'\nprint(1)\nEOF", "cd x && python3 -I - <<EOF\nx = 1\nEOF",
                     "py <<EOF | sort\nprint(2)\nEOF", "C:/conda/python.exe - <<EOF\nx\nEOF", "node <<EOF\nx\nEOF",
                     "perl - <<'EOF'\nx\nEOF", "ruby <<EOF\nx\nEOF"]:
            self.assertIsNotNone(claude_hooks.heredoc_problem(line), line)

    # An empty body still feeds the interpreter: missed once, Python hung in its prompt twice (docs/MISTAKES.md).
    # Without its closing word, bash reads the heredoc to the command's end.
    def test_empty_or_unclosed_body_is_blocked(self):
        for line in ["python - <<'EOF'\nEOF", "python - <<'EOF'\nEOF\nls", "python - <<EOF",
                     "python - <<EOF\nprint(1)", "cat > a.txt <<EOF\nEOF"]:
            self.assertIsNotNone(claude_hooks.heredoc_problem(line), line)

    # A heredoc writing a file, by a redirect before or after the <<, or through tee: Edit and Write instead.
    def test_writing_a_file_is_blocked(self):
        for line in ["cat > a.py <<'EOF'\nx\nEOF", "cat <<EOF >> a.md\nx\nEOF", "tee a.txt <<EOF\nx\nEOF",
                     "cat <<EOF | tee -a b.txt\nx\nEOF", "cat 1>a.txt <<EOF\nx\nEOF", "cat <<EOF &>a.log\nx\nEOF"]:
            self.assertIsNotNone(claude_hooks.heredoc_problem(line), line)

    # The refusals name what to do instead.
    def test_refusals_say_how(self):
        for line in ["python - <<'EOF'\n'\\n'\nEOF", "python - <<'EOF'\nx\nEOF", "cat > a.c <<EOF\nx\nEOF"]:
            self.assertIn("Write", claude_hooks.heredoc_problem(line), line)

    # Text fed to a program writing no file passes, as do redirects to no file, a > or an interpreter inside quotes,
    # and backslashes outside a body.
    def test_others_pass(self):
        for line in ["git commit -F - <<'EOF'\nplain\nEOF", "grep -f - a.txt <<EOF\nx\nEOF",
                     "cat <<EOF 2>&1\nx\nEOF", "cat <<EOF 2>/dev/null\nx\nEOF", "grep 'a > b' <<EOF\nx\nEOF",
                     "echo 'python' && cat <<EOF\nx\nEOF", "python a.py > out.txt\ncat <<EOF\nx\nEOF",
                     "python -I a.py > b.txt && git commit -F - <<'EOF'\nx\nEOF",
                     "ls C:\\x", "git commit -F msg.txt", "python -I tools/docs_check.py > out.txt",
                     "cat <<< hello", "grep x <<< y > out.txt"]:
            self.assertIsNone(claude_hooks.heredoc_problem(line), line)


class PythonPrompt(unittest.TestCase):
    # Python without a script and nothing to read one from waits at its prompt until stopped (docs/MISTAKES_FIXED.md);
    # /dev/null counts as a console on Windows.
    def test_no_script_is_blocked(self):
        for line in ["python -", "python", "python -I - build/x.elf 2>/dev/null </dev/null",
                     "python -I - a < /dev/null", "ls; python -i -", "py -3", "C:/conda/python.exe -B", "python -X utf8", "python 2>&1",
                     "python > out.txt", "ls && python3 - $null"]:
            self.assertIn("Write", claude_hooks.python_prompt(line) or "", line)

    # A script, a module, -c, a question about Python itself, and a script read from a pipe or a file pass.
    def test_others_pass(self):
        for line in ["python -I tools/docs_check.py", "python -I -B \"C:/a b/x.py\" -", "python -m unittest",
                     "python -Ic 'print(1)'", "python -c\"print(1)\"", "python -munittest", "python --version",
                     "python -V", "python -X utf8 a.py", "python -h",
                     "type a.py | python -", "python - < a.py", "python <a.py", "py -3 a.py", "grep python -", "ls -",
                     "echo 'python -'", "python $script"]:
            self.assertIsNone(claude_hooks.python_prompt(line), line)


class CatWaits(unittest.TestCase):
    # cat with nothing to read waits for typing until stopped: three times (docs/MISTAKES_FIXED.md).
    def test_no_file_is_blocked(self):
        for line in ["cat > /dev/null", "cat >/dev/null; ls", "cat", "ls; cat > /dev/null; cp a b", "cat -", "cat -n",
                     "ls && cat 2>&1", "cat >> a.txt", "cat a.c\ncat > /dev/null", "ls || cat"]:
            self.assertIn("no file", claude_hooks.cat_waits(line) or "", line)

    # A file, a pipe (its line ended after it too), a heredoc, a here-string and redirected input pass.
    def test_others_pass(self):
        for line in ["cat a.c", "cat -n a.c > /dev/null", "cat > b.txt a.txt", "cat \"a b.c\"", "ls | cat",
                     "ls |\n  cat -n", "cat < a.c", "cat </dev/null", "cat <<EOF\nx\nEOF", "cat <<'EOF' 2>&1\nx\nEOF",
                     "cat <<< hello", "cat $file", "cat --version", "echo 'cat'", "git commit -m \"x; cat\""]:
            self.assertIsNone(claude_hooks.cat_waits(line), line)


class SedByLine(unittest.TestCase):
    # A file changed in place by line number, the number wrong or the lines not looked at: three times
    # (docs/MISTAKES_FIXED.md).
    def test_line_numbers_are_blocked(self):
        for line in ["sed -i '202,203d' a.S", "sed -i 1d a.c", "sed -i \"377s/a/b/\" Makefile", "sed -i.bak 5d a.c",
                     "sed -i -e 's/a/b/' -e '3d' a.c", "sed --in-place '1i x' a.c", "sed -Ei '2s/a/b/' a.c",
                     "ls; sed -i '/x/,9d' a.c", "sed '4d' -i a.c", "sed -i --expression='3d' a.c", "sed -i -e3d a.c"]:
            self.assertIn("Edit", claude_hooks.sed_by_line(line) or "", line)

    # Reading by line number, and changing by text, pass.
    def test_others_pass(self):
        for line in ["sed -n '1,20p' a.c", "sed 5d a.c", "sed -i 's/12/13/' a.c", "sed -i '/x/d' 5.txt",
                     "sed -i -e 's/1,2/3/' a.c", "grep -i 5d a.c", "sed -n 5p a-i.c", "git commit -m \"sed -i 5d\"",
                     "sed -i -f 5.sed a.c"]:
            self.assertIsNone(claude_hooks.sed_by_line(line), line)


class MakeOutput(unittest.TestCase):
    # make's output cut short: the pipe closes, make dies before it links, and a stale exe runs (docs/MISTAKES.md).
    def test_cutting_makes_output_is_blocked(self):
        for line in ["make | head -20", "make -j8 2>&1 | grep -m 3 error:", "make tests | grep --max-count=1 x",
                     "make build/tests.exe 2>&1 | Select-String -Pattern 'error:' | Select-Object -First 30",
                     "make | select -first 5", "$env:PATH = 'x'; make 2>&1 | Select-Object -First 40"]:
            self.assertIsNotNone(claude_hooks.make_output_problem(line), line)

    # Every compile line holds -Werror, so a search for "error" without its colon matches them all.
    def test_searching_makes_output_for_error_without_the_colon_is_blocked(self):
        for line in ["make 2>&1 | grep -i error", "make | Select-String -Pattern 'error:|warning:|Error'",
                     'make 2>&1 | Select-String "Error"', "make | findstr error"]:
            self.assertIsNotNone(claude_hooks.make_output_problem(line), line)

    # The refusal names what to do instead.
    def test_refusal_says_how(self):
        self.assertIn("error:", claude_hooks.make_output_problem("make | grep error"))
        self.assertIn("file", claude_hooks.make_output_problem("make | head"))

    # Whole output, a search for error: with its colon, and other programs' output pass.
    def test_others_pass(self):
        for line in ["make", "make > build.log 2>&1", "make 2>&1 | grep error:", "make | Select-String 'error:'",
                     "make | tail -5", "git log | head -3", "ls | grep -m 1 error", "make; git log | head -1",
                     "make && grep -c Error build.log", "./build/tests.exe | Select-Object -Last 10"]:
            self.assertIsNone(claude_hooks.make_output_problem(line), line)


class RoadmapLine(unittest.TestCase):
    # Each step's commit ticks or rewrites its roadmap line (CLAUDE.md, Docs): code changed without it is blocked.
    def test_code_without_the_roadmap_is_blocked(self):
        for changed in [["tools/docs_check.py"], ["src/mm/tlb.h", "docs/BUILDLOG.md"], ["tests/mm/tlb.c"],
                        ["Makefile"]]:
            self.assertIsNotNone(claude_hooks.roadmap_problem(changed, "tlb", False), changed)

    def test_code_with_the_roadmap_passes(self):
        self.assertIsNone(claude_hooks.roadmap_problem(["tools/x.py", "ROADMAP.md"], "tlb", False))

    # Research and docs alone are not a step's code.
    def test_docs_alone_pass(self):
        self.assertIsNone(claude_hooks.roadmap_problem(["docs/research/OS_PLAN.md"], "tlb", False))

    # A merge commit brings others' commits, each of which passed; main has its own check (MainBranch).
    def test_merges_and_main_pass(self):
        self.assertIsNone(claude_hooks.roadmap_problem(["tools/x.py"], "tlb", True))
        self.assertIsNone(claude_hooks.roadmap_problem(["tools/x.py"], "main", False))


class VanishedFacts(unittest.TestCase):
    # A doc's facts: backticked names, link targets, numbers with a decimal, two digits or a unit (with it); not bare
    # one-digit counts, and a number inside backticks only as the name it is part of.
    def test_facts(self):
        text = ("Budgets of 8 KB and 120 characters (`MOST_NAMED`, `-name claude-boot`), timers at 1 s, 3 tabs, "
                "0.5 of a frame, [the plan](docs/research/OS_PLAN.md), https://example.com/a, 16 ms.")
        self.assertEqual(claude_hooks.doc_facts(text),
                         ["`MOST_NAMED`", "`-name claude-boot`", "docs/research/OS_PLAN.md",
                          "https://example.com/a", "8 KB", "120", "1 s", "0.5", "16 ms"])

    # A fact moved to another doc, or kept reworded around it, is kept; one gone from every doc is named, by the doc
    # it was in. A doc deleted whole loses what no other doc holds.
    def test_vanished(self):
        old = {"docs/architecture/a.md": "Cut at `ROADMAP_STEP` 0.1, 240 Hz before, 48 B.",
               "docs/architecture/gone.md": "Only here: 17 ms."}
        new = {"docs/architecture/a.md": "Cut at 0.1 (`ROADMAP_STEP`).", "README.md": "It was 240 Hz."}
        self.assertEqual(claude_hooks.vanished_facts(old, new),
                         [("docs/architecture/a.md", "48 B"), ("docs/architecture/gone.md", "17 ms")])
        self.assertEqual(claude_hooks.vanished_facts(old, {**new, "docs/architecture/c.md": "48 B, 17 ms"}), [])

    # A current doc's fact is kept only by a current doc, while the roadmap's, build log's and research's facts may
    # move anywhere.
    def test_records_keep_only_records(self):
        old = {"docs/architecture/a.md": "Records are 48 B.", "docs/BUILDLOG.md": "Measured 17 ms.",
               "docs/research/X.md": "Linux uses 64 KB."}
        new = {"docs/architecture/a.md": "Records.", "docs/BUILDLOG.md": "Records went to 48 B.",
               "ROADMAP.md": "17 ms", "docs/architecture/b.md": "64 KB"}
        self.assertEqual(claude_hooks.vanished_facts(old, new), [("docs/architecture/a.md", "48 B")])

    # The reminder names each vanished fact up to a limit, and none when nothing vanished.
    def test_reminder(self):
        self.assertIsNone(claude_hooks.vanished_reminder([]))
        self.assertIn("docs/a.md: 48 B", claude_hooks.vanished_reminder([("docs/a.md", "48 B")]))
        many = claude_hooks.vanished_reminder([("docs/a.md", f"{n} ms") for n in range(10, 50)])
        self.assertIn("(and 10 more)", many)
        self.assertNotIn("45 ms", many)


class DocsReminder(unittest.TestCase):
    COVERING = {"src/mm/": "docs/architecture/memory.md", "src/mm/slab/": "docs/architecture/slab.md",
                "tools/hooks/": "docs/architecture/hooks.md", ".claude/settings.json": "docs/architecture/hooks.md",
                "Makefile": "docs/architecture/build.md"}

    # Changed code whose architecture file did not change is named with that file; the longest prefix wins.
    def test_stale_doc_is_named(self):
        reminder = claude_hooks.docs_reminder(["src/mm/slab/cache.c", "Makefile"], self.COVERING)
        self.assertIn("src/mm/slab/cache.c changed; docs/architecture/slab.md did not", reminder)
        self.assertIn("Makefile changed; docs/architecture/build.md did not", reminder)

    # Changed code whose doc changed too, docs themselves and files outside the code pass.
    def test_described_changes_pass(self):
        self.assertIsNone(claude_hooks.docs_reminder(
            [".claude/settings.json", "tools/hooks/claude_hooks.py", "docs/architecture/hooks.md", "ROADMAP.md",
             ".gitignore", "src/mm/CLAUDE.md"], self.COVERING))

    # Code no Covers: line claims is named, so it gets a home.
    def test_uncovered_code_is_named(self):
        reminder = claude_hooks.docs_reminder(["src/net/tcp.c"], self.COVERING)
        self.assertIn("src/net/tcp.c changed; no docs/architecture file's Covers: line claims it", reminder)


class QemuStarts(unittest.TestCase):
    # QEMU started by hand runs hidden and named as Claude's, so the end-of-turn check can find it (CLAUDE.md rule 2).
    def test_hidden_and_named_passes(self):
        for line in ["qemu-system-x86_64 -name claude-boot -display none -serial file:build/serial.log",
                     "C:\\msys64\\ucrt64\\bin\\qemu-system-x86_64.exe -display none -name guest=claude,debug-threads=on",
                     "& qemu-system-x86_64 -name claude -display none -m 512"]:
            self.assertIsNone(claude_hooks.qemu_problem(line), line)

    def test_shown_or_unnamed_is_blocked(self):
        for line in ["qemu-system-x86_64 -name claude-boot -serial stdio", "qemu-system-x86_64 -display none",
                     "qemu-system-x86_64 -name claude -display gtk", "qemu-system-x86_64 -name claudette -display none",
                     "qemu-system-x86_64 -name me -display none"]:
            self.assertIsNotNone(claude_hooks.qemu_problem(line), line)

    # Other programs, and text that only names QEMU, pass.
    def test_mentions_pass(self):
        for line in ["grep -rn qemu-system-x86_64 docs", 'git commit -m "qemu-system-x86_64 -display gtk"',
                     "qemu-img info disk.img"]:
            self.assertIsNone(claude_hooks.qemu_problem(line), line)


class DiskWrites(unittest.TestCase):
    # Every way Claude could write to a disk, a partition or a boot setting is blocked (CLAUDE.md rule 3).
    def test_writers_are_blocked(self):
        for line in ["diskpart /s script.txt", "C:\\Windows\\System32\\DISKPART.EXE", "format E: /FS:FAT32 /Q",
                     "Format-Volume -DriveLetter E -FileSystem FAT32", "Get-Disk 2 | Clear-Disk -RemoveData",
                     "Initialize-Disk -Number 2 -PartitionStyle GPT", "New-Partition -DiskNumber 2 -Size 1GB",
                     "Remove-Partition -DiskNumber 2 -PartitionNumber 1", "Resize-Partition -Size 1GB",
                     "Set-Partition -DriveLetter E -IsActive $true", "Get-Disk 2 | set-disk -IsOffline $false",
                     "New-Volume -DiskNumber 2", "Enable-BitLocker -MountPoint E:", "Mount-DiskImage x.iso",
                     "dd if=a.img of=/dev/sdb bs=4M", "mkfs.vfat -F 32 /dev/sdb1", "cipher /w:E:\\",
                     "fsutil fsinfo drives", "chkdsk E: /f", "bcdedit /set testsigning on", "bcdboot C:\\Windows",
                     "manage-bde -off C:", "mountvol E: /d", "sgdisk -Z disk", "wipefs -a x", "parted x mklabel gpt",
                     "make && diskpart", "& .\\tools\\usb_stick_write.ps1"]:
            self.assertIsNotNone(claude_hooks.disk_write(line), line)

    # A writer hidden inside another program's quotes, or a raw drive anywhere in the line, is blocked too.
    def test_hidden_writers_are_blocked(self):
        for line in ['powershell -Command "Get-Disk 2 | Clear-Disk"', "pwsh -c 'Format-Volume E'",
                     'cmd /c "format E:"', "Start-Process diskpart -Verb RunAs", 'Invoke-Expression "diskpart"',
                     'bash -c "dd if=x of=y"', "powershell -File tools/usb_stick_write.ps1",
                     "cat a.img > /dev/sdb", "Get-Content \\\\.\\PhysicalDrive2", "python w.py //./PhysicalDrive0",
                     "[IO.File]::OpenWrite('\\\\.\\E:')", "head -c 512 /dev/nvme0n1"]:
            self.assertIsNotNone(claude_hooks.disk_write(line), line)

    # Reading disks, and text that only names a writer, pass: Claude lists disks to find the stick.
    def test_readers_and_mentions_pass(self):
        for line in ["Get-Disk | Format-Table -AutoSize", "Get-Partition -DiskNumber 2", "Get-Volume",
                     "Get-PhysicalDisk | Select-Object SerialNumber", "Get-BitLockerVolume",
                     'git commit -m "the hook blocks diskpart and dd"', "grep -rn Format-Volume tools",
                     "git log --format=%H", "clang-format -i a.c", "python -I tools/format_check.py",
                     "git add tools/usb_stick_write.ps1", "powershell -File tools/visible_tests.ps1",
                     'powershell -Command "Get-Disk | Format-List"', "ls /dev/null"]:
            self.assertIsNone(claude_hooks.disk_write(line), line)


class LeftoverQemu(unittest.TestCase):
    # Claude's QEMUs carry -name claude or claude-<what>; the user's and other projects' never do.
    def test_only_claudes_copies_count(self):
        processes = [(10, "qemu-system-x86_64.exe -name claude-boot -display none"),
                     (11, "qemu-system-x86_64.exe -name guest=claude,process=x -display none"),
                     (12, "qemu-system-x86_64.exe -name claudette"), (13, "qemu-system-x86_64.exe -m 4G"),
                     (14, None)]
        self.assertEqual(claude_hooks.claudes_qemus(processes), [10, 11])

    # The end of the turn is blocked while one runs, with how to stop it; it passes when none does.
    def test_stop_check(self):
        with unittest.mock.patch.object(claude_hooks, "qemu_processes", return_value=[(10, "x -name claude")]):
            with self.assertRaises(SystemExit) as stop:
                with unittest.mock.patch("sys.stderr", new_callable=io.StringIO) as stderr:
                    claude_hooks.check_qemu({})
        self.assertEqual(stop.exception.code, 2)
        self.assertIn("10", stderr.getvalue())
        with unittest.mock.patch.object(claude_hooks, "qemu_processes", return_value=[(13, "x -m 4G")]):
            claude_hooks.check_qemu({})


class CommitReminders(unittest.TestCase):
    # On a feature branch with no merge going on, whatever branch the repo is really on: the branch check (rule 12)
    # would block a commit on main before any reminder, and is tested in MainBranch.
    @staticmethod
    def git(*arguments):
        return "a-feature" if arguments == ("rev-parse", "--abbrev-ref", "HEAD") else ""

    def check(self, command, reminders):
        event = {"tool_name": "Bash", "tool_input": {"command": command}}
        with unittest.mock.patch.object(claude_hooks, "commit_reminders", return_value=reminders), \
                unittest.mock.patch.object(claude_hooks, "git", self.git):
            with unittest.mock.patch("sys.stdout", new_callable=io.StringIO) as stdout:
                claude_hooks.check_commands(event)
        return stdout.getvalue()

    # A commit gets the reminders; other commands, and a commit with nothing to remind of, print nothing.
    def test_only_a_commit_is_reminded(self):
        self.assertIn("Docs reminder", json.loads(self.check("git add -A && git commit -m x", "Docs reminder"))
                      ["systemMessage"])
        self.assertEqual(self.check("git status", "Docs reminder"), "")
        self.assertEqual(self.check("git commit -m x", None), "")


class EndToEnd(unittest.TestCase):
    # The commands check blocks with exit 2 and passes with 0, as Claude Code runs it.
    def test_commands_check(self):
        blocked = run_hook("commands", {"tool_name": "Bash", "tool_input": {"command": "clang -ffast-math a.c"}})
        self.assertEqual(blocked.returncode, 2)
        self.assertIn("-ffast-math", blocked.stderr)
        passed = run_hook("commands", {"tool_name": "Bash", "tool_input": {"command": "make tests"}})
        self.assertEqual((passed.returncode, passed.stdout, passed.stderr), (0, "", ""))

    # A disk writer is blocked as Claude Code runs the check, whatever the shell.
    def test_disk_write_blocks(self):
        blocked = run_hook("commands", {"tool_name": "PowerShell", "tool_input": {"command": "Clear-Disk 2"}})
        self.assertEqual(blocked.returncode, 2)
        self.assertIn("rule 3", blocked.stderr)

    # A heredoc with a backslash is blocked through the commands check.
    def test_heredoc_backslash_blocks(self):
        result = run_hook("commands", {"tool_name": "Bash", "tool_input": {"command": "python - <<'EOF'\n'\\n'\nEOF"}})
        self.assertEqual(result.returncode, 2)
        self.assertIn("heredoc", result.stderr)

    # A heredoc feeding Python is blocked through the commands check, backslash or not.
    def test_heredoc_feeding_python_blocks(self):
        result = run_hook("commands", {"tool_name": "Bash", "tool_input": {"command": "python - <<'EOF'\nx = 1\nEOF"}})
        self.assertEqual(result.returncode, 2)
        self.assertIn("heredoc", result.stderr)

    # Python's prompt, cat without a file and sed by line number are blocked through the commands check.
    def test_python_prompt_cat_and_sed_block(self):
        for line, reason in [("python - x < /dev/null", "prompt"), ("cat > /dev/null", "no file"),
                             ("sed -i 5d a.c", "line number")]:
            result = run_hook("commands", {"tool_name": "Bash", "tool_input": {"command": line}})
            self.assertEqual(result.returncode, 2)
            self.assertIn(reason, result.stderr)

    # make's output cut short is blocked through the commands check.
    def test_make_output_cut_blocks(self):
        result = run_hook("commands", {"tool_name": "PowerShell", "tool_input": {"command": "make | Select -First 9"}})
        self.assertEqual(result.returncode, 2)
        self.assertIn("make", result.stderr)

    # A slow run asks the user rather than blocking.
    def test_slow_run_asks(self):
        asked = run_hook("commands", {"tool_name": "PowerShell", "tool_input": {"command": "make ltp"}})
        self.assertEqual(asked.returncode, 0)
        self.assertEqual(json.loads(asked.stdout)["hookSpecificOutput"]["permissionDecision"], "ask")

    # An edit writing a forbidden flag into the Makefile is blocked.
    def test_build_file_edit_blocks(self):
        event = {"tool_name": "Edit", "tool_input": {"file_path": "E:/r/Makefile", "old_string": "-O2",
                                                     "new_string": "-O2 -DNDEBUG"}}
        result = run_hook("build-files", event)
        self.assertEqual(result.returncode, 2)
        self.assertIn("Makefile", result.stderr)


class Formatting(unittest.TestCase):
    # Which files are ours to format is tested with the format check (tools/test_format_check.py).

    # A small project holding the repo's .clang-format and one file at `path` with `text`; returns (root, file).
    def project(self, path, text):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        root = Path(folder.name)
        shutil.copy(REPO_ROOT / ".clang-format", root / ".clang-format")
        file = root / path
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_bytes(text)
        return root, file

    # The hook formats a written file with the project's .clang-format, the project found from CLAUDE_PROJECT_DIR,
    # not from the shell's folder (a cd into src leaves the shell there). Braces go on, the star by the name.
    def test_format_hook(self):
        for path in ["src/init/a.c", "src/init/a.h"]:
            root, source = self.project(path, b"int f(char* a){if(a) return 1; return 2;}\n")
            event = {"tool_name": "Write", "cwd": str(source.parent), "tool_input": {"file_path": str(source)}}
            result = run_hook("format", event, project=root)
            self.assertEqual((result.returncode, result.stderr), (0, ""), path)
            self.assertEqual(source.read_bytes(),
                             b"int f(char *a) {\n    if (a) {\n        return 1;\n    }\n    return 2;\n}\n", path)

    # clang-format splits adjacent string literals mid-word on a long line (docs/MISTAKES.md): the hook tells Claude,
    # naming the file, with exit 2 so it is seen.
    def test_a_split_literal_is_told(self):
        long = (b'void f(void) {\n    logInfo("vmalloc: 2 MiB pages where they fit, 4 KiB the rest; vzalloc, vfree and '
                b'the purge checked; freed ranges "\n            "wait for up to %llu pages", (unsigned long long)'
                b"vmallocWaitingMost(smpOnlineCount()));\n}\n")
        root, source = self.project("src/init/a.c", long)
        result = run_hook("format", {"tool_name": "Write", "tool_input": {"file_path": str(source)}}, project=root)
        self.assertEqual(result.returncode, 2)
        self.assertIn("a.c", result.stderr)
        self.assertIn("clang-format off", result.stderr)

    # Joins of literals counted: more after formatting than before means a split; the same number passes.
    def test_literal_joins(self):
        self.assertEqual(claude_hooks.literal_joins('a("x" "y");'), 1)
        self.assertEqual(claude_hooks.literal_joins('a("x"\n      "y");'), 1)
        self.assertEqual(claude_hooks.literal_joins('a("x", "y");'), 0)
        self.assertIsNone(claude_hooks.split_literal_problem("f.c", 'g("ab" "c");', 'g("ab" "c");'))
        self.assertIn("f.c", claude_hooks.split_literal_problem("f.c", 'g("abc");', 'g("ab" "c");'))

    # Files not ours to format are left exactly as written.
    def test_other_files_are_untouched(self):
        text = b"int   answer=42 ;\n"
        root, source = self.project("external/lib/a.c", text)
        result = run_hook("format", {"tool_name": "Write", "tool_input": {"file_path": str(source)}}, project=root)
        self.assertEqual((result.returncode, source.read_bytes()), (0, text))


if __name__ == "__main__":
    # The report on stdout: PowerShell 5.1 wraps a program's stderr in error records, which clutter the suite's log.
    unittest.main(testRunner=unittest.TextTestRunner(stream=sys.stdout, verbosity=1))
