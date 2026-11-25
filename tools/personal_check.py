"""Keeps personal details out of commits, so the repo can go public (docs/architecture/personal-check.md).

Run by git's hooks in tools/githooks/, once `git config core.hooksPath tools/githooks` is set:
    python -I tools/personal_check.py staged           every line the commit adds
    python -I tools/personal_check.py message <file>   the commit message
Prints each personal detail found and exits 1 if there are any.
"""

import re
import subprocess
import sys
from pathlib import Path

# One's own list, outside the repo so it is never published: a word or phrase per line (names, usernames, serial
# numbers), ignoring case; # comments.
PRIVATE_LIST = Path.home() / ".clowderos-private.txt"

# A home folder that names someone: C:\Users\<name> or with forward slashes (any case), /home/<name>. Placeholders
# like these and variables (%USERPROFILE%, $HOME) name no one, so they pass.
HOME_FOLDER = re.compile(r"\b[a-z]:[\\/]+users[\\/]+[a-z0-9_.-]+|(?<![\w.])/home/[a-z0-9_][\w.-]*", re.IGNORECASE)

# An email address: <user>@<domain> with a dot in the domain.
EMAIL = re.compile(r"[A-Za-z0-9._%+-]+@[A-Za-z0-9-]+(?:\.[A-Za-z0-9-]+)+")

# Others' code, vendored unmodified (docs/architecture/external.md): its licences carry their authors' published
# notices, emails included, which must ship with it. Only the private list's words are looked for there.
VENDORED_FOLDER = "external/"

# Addresses that are no one's: GitHub's noreply addresses (what commits use), the placeholder domains (RFC 2606), and
# git@ in a remote's address.
NOREPLY_DOMAIN = "users.noreply.github.com"
PLACEHOLDER_DOMAINS = {"example.com", "example.org", "example.net"}
REMOTE_USER = "git"


def is_someones_email(address):
    user, domain = address.lower().split("@", 1)
    return not (domain.endswith(NOREPLY_DOMAIN) or domain in PLACEHOLDER_DOMAINS or user == REMOTE_USER)


# The personal details in a line of text: home folders, email addresses, and the private list's words.
# vendored: others' code in VENDORED_FOLDER, checked for the private list only.
def personal_details(text, private, vendored=False):
    found = []
    if not vendored:
        found += [match.group(0) for match in HOME_FOLDER.finditer(text)]
        found += [match.group(0) for match in EMAIL.finditer(text) if is_someones_email(match.group(0))]
    lowered = text.lower()
    found += [word for word in private if word in lowered]
    return found


# The private list's words, lowercase; none when the file does not exist (a clone elsewhere has no list).
def private_patterns(file):
    if not file.is_file():
        return []
    words = [line.strip().lower() for line in file.read_text(encoding="utf-8").split("\n")]
    return [word for word in words if word and not word.startswith("#")]


# Each line a diff adds: (its file, its line number in the new file, its text). A diff written with -U0 has no
# context lines, but they are counted anyway, so any diff reads right.
def added_lines(diff):
    path = None
    number = 0
    in_header = False
    for line in diff.split("\n"):
        if line.startswith("diff --git "):
            in_header = True
        elif in_header and line.startswith("+++ "):
            path = line[len("+++ b/"):] if line.startswith("+++ b/") else None
        elif line.startswith("@@"):
            in_header = False
            number = int(re.match(r"@@ -\S+ \+(\d+)", line).group(1))
        elif in_header or path is None:
            continue
        elif line.startswith("+"):
            yield path, number, line[1:]
            number += 1
        elif line.startswith(" "):
            number += 1


def problem(where, detail):
    return f"personal: {where}: `{detail}`: personal details stay out of the repo, so it can go public"


def diff_problems(diff, private):
    return [problem(f"{path}:{number}", detail) for path, number, text in added_lines(diff)
            for detail in personal_details(text, private, path.startswith(VENDORED_FOLDER))]


# Lines starting with # are git's notes in the message editor, never committed.
def message_problems(message, private):
    return [problem(f"commit message:{number}", detail)
            for number, text in enumerate(message.split("\n"), start=1) if not text.startswith("#")
            for detail in personal_details(text, private)]


def staged_diff():
    result = subprocess.run(["git", "-c", "core.quotepath=off", "diff", "--cached", "-U0", "--no-color",
                             "--no-ext-diff"], capture_output=True, encoding="utf-8", errors="replace", check=True)
    return result.stdout


def main(arguments, private_file):
    private = private_patterns(private_file)
    if arguments == ["staged"]:
        problems = diff_problems(staged_diff(), private)
    elif len(arguments) == 2 and arguments[0] == "message":
        problems = message_problems(Path(arguments[1]).read_text(encoding="utf-8", errors="replace"), private)
    else:
        print("usage: personal_check.py staged | message <file>")
        return 2
    for line in problems:
        print(line)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:], PRIVATE_LIST))
