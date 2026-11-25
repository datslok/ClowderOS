"""Tests of tools/personal_check.py, the git hooks that keep personal details out of commits.

Run from the repo root: python -I tools/test_personal_check.py (docs/architecture/personal-check.md)

Every sample email and home path here is joined from pieces at run time, so this file never holds one itself.
"""

import contextlib
import io
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOLS_FOLDER = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_FOLDER))

import personal_check  # noqa: E402

BACKSLASH = "\\"
WINDOWS_HOME = "C:" + BACKSLASH + "Users" + BACKSLASH + "someone" + BACKSLASH + "notes.txt"
WINDOWS_HOME_FORWARD = "c:/" + "Users/someone/notes.txt"
LINUX_HOME = "/" + "home/someone/.bashrc"
EMAIL = "@".join(["someone", "mail.org"])
NOREPLY = "@".join(["123+someone", "users.noreply.github.com"])
EXAMPLE = "@".join(["someone", "example.com"])
GIT_REMOTE = "@".join(["git", "github.com"]) + ":someone/repo.git"


def diff(*files):
    lines = []
    for path, first, added in files:
        lines += [f"diff --git a/{path} b/{path}", f"--- a/{path}", f"+++ b/{path}",
                  f"@@ -{first},0 +{first},{len(added)} @@"]
        lines += ["+" + text for text in added]
    return "\n".join(lines) + "\n"


class AddedLines(unittest.TestCase):
    def test_each_added_line_with_its_file_and_number(self):
        text = diff(("src/a.c", 3, ["one", "two"]), ("docs/b.md", 10, ["three"]))
        self.assertEqual(list(personal_check.added_lines(text)),
                         [("src/a.c", 3, "one"), ("src/a.c", 4, "two"), ("docs/b.md", 10, "three")])

    def test_a_second_hunk_restarts_the_count(self):
        text = diff(("a.md", 1, ["one"])) + "@@ -9,0 +20,1 @@\n+two\n"
        self.assertEqual(list(personal_check.added_lines(text)), [("a.md", 1, "one"), ("a.md", 20, "two")])

    # An added line "++ x" shows as "+++ x": inside a hunk it is content, not a file header.
    def test_an_added_line_that_looks_like_a_header_is_content(self):
        text = diff(("a.md", 1, ["++ b/elsewhere"]))
        self.assertEqual(list(personal_check.added_lines(text)), [("a.md", 1, "++ b/elsewhere")])

    def test_removed_and_context_lines_are_not_added(self):
        text = "diff --git a/a.md b/a.md\n--- a/a.md\n+++ b/a.md\n@@ -1,2 +1,1 @@\n-gone\n kept\n+new\n"
        self.assertEqual(list(personal_check.added_lines(text)), [("a.md", 2, "new")])


class Patterns(unittest.TestCase):
    def found(self, text, private=()):
        return personal_check.personal_details(text, private)

    def test_home_folders_are_found(self):
        for text in [WINDOWS_HOME, WINDOWS_HOME_FORWARD, LINUX_HOME, "see " + WINDOWS_HOME + " here"]:
            self.assertNotEqual(self.found(text), [], text)

    def test_paths_that_name_no_one_pass(self):
        for text in ["C:" + BACKSLASH + "Users" + BACKSLASH + "<name>", "C:/msys64/ucrt64/bin", "%USERPROFILE%",
                     "/" + "home/<anyone>", "$HOME/.config", "src/lib/string.c"]:
            self.assertEqual(self.found(text), [], text)

    def test_email_addresses_are_found(self):
        self.assertNotEqual(self.found("mail " + EMAIL), [])

    def test_noreply_placeholder_and_git_remote_addresses_pass(self):
        for text in [NOREPLY, EXAMPLE, GIT_REMOTE, "@types/node", "a@b"]:
            self.assertEqual(self.found(text), [], text)

    def test_private_patterns_are_found_ignoring_case(self):
        self.assertNotEqual(self.found("by SecretName here", ["secretname"]), [])
        self.assertEqual(self.found("nothing here", ["secretname"]), [])


class PrivateList(unittest.TestCase):
    def test_lines_are_patterns_comments_and_blanks_are_not(self):
        with tempfile.TemporaryDirectory() as folder:
            file = Path(folder) / "private.txt"
            file.write_text("# my details\n\n  Alpha  \nbeta\n", encoding="utf-8")
            self.assertEqual(personal_check.private_patterns(file), ["alpha", "beta"])

    def test_a_missing_list_is_empty(self):
        self.assertEqual(personal_check.private_patterns(Path("no/such/file.txt")), [])


class Problems(unittest.TestCase):
    def test_a_problem_names_the_file_and_line(self):
        problems = personal_check.diff_problems(diff(("docs/a.md", 7, ["fine", "path " + LINUX_HOME])), [])
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("docs/a.md:8", problems[0])

    # Others' code vendored unmodified keeps its authors' published notices (their emails), so external/ is checked only
    # for the private list's words.
    def test_external_is_checked_only_for_the_private_list(self):
        text = diff(("external/limine/3RDPARTY.md", 1, ["by " + EMAIL, "at " + LINUX_HOME, "SecretName"]))
        problems = personal_check.diff_problems(text, ["secretname"])
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("external/limine/3RDPARTY.md:3", problems[0])
        self.assertEqual(len(personal_check.diff_problems(text.replace("external/", "docs/"), [])), 2)

    def test_a_message_problem_names_its_line(self):
        problems = personal_check.message_problems("Subject\n\nmailed " + EMAIL + "\n", [])
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("commit message:3", problems[0])

    # Git's comment lines in the message (the status it lists) are not committed.
    def test_message_comment_lines_are_skipped(self):
        self.assertEqual(personal_check.message_problems("Subject\n# " + WINDOWS_HOME + "\n", []), [])


# The hooks as git runs them, in a repo of their own.
class Hooks(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.git("init", "-q")
        self.private = self.root.parent / (self.root.name + "-private.txt")
        self.addCleanup(lambda: self.private.unlink(missing_ok=True))

    def git(self, *arguments):
        subprocess.run(["git", *arguments], cwd=self.root, check=True, capture_output=True)

    def run_main(self, *arguments):
        output = io.StringIO()
        current = Path.cwd()
        os.chdir(self.root)
        try:
            with contextlib.redirect_stdout(output):
                code = personal_check.main(list(arguments), self.private)
        finally:
            os.chdir(current)
        return code, output.getvalue()

    def test_staged_personal_details_fail_and_clean_ones_pass(self):
        (self.root / "a.md").write_text("fine\n", encoding="utf-8")
        self.git("add", "a.md")
        self.assertEqual(self.run_main("staged")[0], 0)
        (self.root / "a.md").write_text("fine\n" + EMAIL + "\n", encoding="utf-8")
        self.git("add", "a.md")
        code, output = self.run_main("staged")
        self.assertEqual(code, 1)
        self.assertIn("a.md:2", output)

    def test_the_private_list_is_read(self):
        self.private.write_text("hiddenword\n", encoding="utf-8")
        (self.root / "a.md").write_text("HiddenWord\n", encoding="utf-8")
        self.git("add", "a.md")
        self.assertEqual(self.run_main("staged")[0], 1)

    def test_the_message_hook_reads_its_file(self):
        message = self.root / "MESSAGE"
        message.write_text("Subject " + EMAIL + "\n", encoding="utf-8")
        self.assertEqual(self.run_main("message", str(message))[0], 1)
        message.write_text("Subject\n", encoding="utf-8")
        self.assertEqual(self.run_main("message", str(message))[0], 0)


if __name__ == "__main__":
    # The report on stdout: PowerShell 5.1 wraps a program's stderr in error records, which clutter the suite's log.
    unittest.main(testRunner=unittest.TextTestRunner(stream=sys.stdout))
