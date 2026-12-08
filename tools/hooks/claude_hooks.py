"""Checks Claude Code runs around Claude's tool calls, so CLAUDE.md's hard rules a script can check are checked.

Registered in .claude/settings.json; how each works: docs/architecture/hooks.md; tested by
tools/hooks/test_claude_hooks.py.
Usage: python -I tools/hooks/claude_hooks.py <check>, with the hook event as JSON on stdin.
Exit code 2 blocks the call (or the end of the turn) and shows stderr to Claude; asking the user is JSON on stdout.
"""

import json
import os
import re
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]

# The docs check's notion of docs and Covers: lines, the format check's of our C files and where clang-format is:
# one home for each (CLAUDE.md rule 10).
sys.path.insert(0, str(REPO_ROOT / "tools"))
import docs_check  # noqa: E402
from format_check import clang_format, wants_format  # noqa: E402

# A doc's facts a script can see (.claude/rules/docs.md, "Compact, never lose meaning"): backticked names, links, and
# numbers that say something (a decimal, two digits or more, or a unit), each with its unit. Bare one-digit numbers
# are left out: they are in every doc, so one vanishing says nothing.
BACKTICKED = re.compile(r"`([^`\n]+)`")
LINK = re.compile(r"\]\(([^)\s]+)\)|https?://[^\s)>\]]+")
NUMBER = re.compile(r"(?<![\w.])(\d+(?:\.\d+)?)\s?(%|[kKMG]?B\b|ms\b|us\b|min\b|s\b|Hz\b|px\b|fps\b|pt\b|em\b)?")

# The most vanished facts or uncovered paths a reminder names, so a big rewrite stays readable.
MOST_NAMED = 30

# Flags that break the tests (CLAUDE.md rule 5): -DNDEBUG removes the asserts, -ffast-math changes floating-point
# results, and -Ofast turns -ffast-math on.
FORBIDDEN_FLAG = re.compile(r"-D\s*NDEBUG\b|-ffast-math\b|-Ofast\b")

# Programs that build: only in them, or in a flags variable, is a forbidden flag a problem (a search is fine).
BUILDERS = {"make", "clang", "clang++", "cc", "gcc", "ld.lld", "ld"}
SETS_FLAGS = re.compile(r"FLAGS\w*\s*:?=")

# Build files whose text must not hold a forbidden flag; their comments start with #.
BUILD_FILE = re.compile(r"(^Makefile|\.mk)$")

# Make targets that take long: Linux's test suites in QEMU (docs/research/OS_PLAN.md), run only when the user asks.
SLOW_TARGET = re.compile(r"ltp|kselftest|gvisor")

# QEMU's programs, by bare name: qemu-system-x86_64 and its kin.
QEMU_PROGRAM = re.compile(r"qemu-system-[\w-]+")

# Claude's QEMUs are named claude or claude-<what> (-name claude-boot, -name guest=claude,...); the user's and other
# projects' never are, so they are never named here. A name merely starting with claude (claudette) is not Claude's.
CLAUDE_QEMU_NAME = re.compile(r"-name\s+[\"']?(guest=)?claude(-[^\s,\"']*)?([\s,\"']|$)")

# QEMU shown on the screen: rule 2 wants it hidden.
HIDDEN_DISPLAY = re.compile(r"-display\s+[\"']?none\b")

# A heredoc's body (the text a script feeds a program), from its << line to its closing word. The body may be empty;
# without a closing word bash reads to the end of the command. <<< is a here-string, one word, not a heredoc.
HEREDOC = re.compile(r"(?<!<)<<(?!<)-?[ \t]*['\"]?(\w+)['\"]?[^\n]*(?:\n.*?)??(?:\n\1[ \t]*(?:\n|\Z)|\Z)", re.DOTALL)

# Quoted text: a message, a string or a quoted path.
QUOTED = re.compile(r"\"[^\"]*\"|'[^']*'")

# Where one command ends and the next starts; captured, since && (the next runs only if this one succeeded) matters.
COMMAND_BREAK = re.compile(r"(&&|\|\||[;|\n])")

# git's ways to make a branch and switch to it, by subcommand: the branch's name is the word after the option.
MAKES_BRANCH = {"checkout": {"-b", "-B"}, "switch": {"-c", "-C", "--create", "--force-create"}}

# Words before a command's program: PowerShell's call operator and bash's VAR=value.
BEFORE_PROGRAM = re.compile(r"^(&|\w+=\S*)$")

# Programs that write to disks, partitions or file systems, or change how a machine boots (CLAUDE.md rule 3), and the
# user's script writing the USB stick. Some also have read-only uses (fsutil, chkdsk): Claude reads with Get-Disk,
# Get-Partition and Get-Volume instead, so a whole program is blocked rather than guessing which flags write.
DISK_PROGRAMS = {"diskpart", "format", "dd", "cipher", "fsutil", "chkdsk", "bcdboot", "bcdedit", "manage-bde",
                 "mountvol", "fdisk", "gdisk", "sgdisk", "sfdisk", "parted", "wipefs", "usb_stick_write"}

# PowerShell's storage and BitLocker cmdlets that change something; the Get- ones only read.
DISK_CMDLET = re.compile(r"(new|remove|set|clear|initialize|resize|format|repair|optimize|update|add|enable|disable|"
                         r"suspend|resume|lock|unlock|mount|dismount)-(disk|partition|volume|physicaldisk|virtualdisk|"
                         r"storagepool|bitlocker\w*|partitionaccesspath|diskimage)")

# A disk or volume opened raw, by any program: Windows' \\.\PhysicalDrive0 and \\.\E:, Git Bash's //./ and /dev/sda.
RAW_DRIVE = re.compile(r"[\\/]{2}[.?][\\/](physicaldrive|[a-z]:)|/dev/(sd[a-z]|nvme\d|hd[a-z]|mmcblk|disk\d)",
                       re.IGNORECASE)

# Programs that run the text given to them: a disk writer may hide inside their quotes.
LAUNCHERS = {"powershell", "pwsh", "cmd", "bash", "sh", "wsl", "python", "py", "start-process", "saps", "start",
             "invoke-expression", "iex", "invoke-command", "icm", "runas", "sudo", "gsudo"}

# One word of a launcher's text: quotes, braces and separators split words, so "Get-Disk | Clear-Disk" gives both.
LAUNCHED_WORD = re.compile(r"[^\s\"'`;|&(){}\[\]]+")

# git options that take the next word as their value.
GIT_OPTIONS_WITH_VALUE = {"-C", "-c", "--git-dir", "--work-tree"}


# One program a command line runs. words: its words with quoted text emptied, so a quoted message says nothing about
# what runs; text: its original text, quotes included, where a flag may hide (KERNEL_CFLAGS="-O2 -DNDEBUG");
# after_success: joined to the command before by &&, so it runs only if that one succeeded; after_pipe: reading the
# command before's output through |.
@dataclass
class Command:
    program: str
    words: list
    text: str
    after_success: bool = False
    after_pipe: bool = False


# A program's bare name, lower case: C:\x\Make.EXE and "build/tests.exe" become make and tests.
def program_name(word):
    name = word.strip("\"'").replace("\\", "/").rsplit("/", 1)[-1].lower()
    return name[:-4] if name.endswith(".exe") else name


# The programs a command line runs, heredoc bodies left out. Quoted text is masked while splitting, so a ; inside a
# commit message does not start a command.
def commands_run(command_line):
    quoted = []

    def mask(match):
        quoted.append(match.group(0))
        return f"\x00{len(quoted) - 1}\x00"

    def unmask(text):
        return re.sub(r"\x00(\d+)\x00", lambda match: quoted[int(match.group(1))], text)

    masked_line = QUOTED.sub(mask, HEREDOC.sub("\n", command_line))
    commands = []
    # split with a captured break alternates parts and breaks: part, break, part, ...
    pieces = COMMAND_BREAK.split(masked_line)
    for index in range(0, len(pieces), 2):
        part = pieces[index]
        masked_words = part.split()
        while masked_words and BEFORE_PROGRAM.match(masked_words[0]):
            masked_words.pop(0)
        if not masked_words:
            continue
        # The program's name from its original word: a quoted path names a program, not a message.
        words = [re.sub(r"\x00\d+\x00", '""', word) for word in masked_words]
        after_success = index > 0 and pieces[index - 1] == "&&"
        after_pipe = index > 0 and pieces[index - 1] == "|"
        commands.append(Command(program=program_name(unmask(masked_words[0])), words=words, text=unmask(part).strip(),
                                after_success=after_success, after_pipe=after_pipe))
    return commands


# Programs that run a heredoc's body as program text: python3.12, py and python.exe included.
INTERPRETER = re.compile(r"python[\d.]*|py|perl|node|ruby")

# A redirect writing a file and its target: >, >>, 1>, &>; 2>&1 writes none.
FILE_REDIRECT = re.compile(r"(?<![\w-])(?:\d*|&)>>?(?!&)\s*(\S+)")

# Redirect targets that are no file.
NO_FILE = {"/dev/null", "$null", "nul"}

# Stands where a heredoc's << was, so the command holding it can be found among the line's.
HEREDOC_MARK = "\x01"


# The commands a heredoc's text reaches: the one holding it and those reading it through pipes after.
def heredoc_readers(command_line, match):
    line_start = command_line.rfind("\n", 0, match.start()) + 1
    rest_of_line = match.group(0).split("\n", 1)[0]
    rest_of_line = rest_of_line[len(re.match(r"<<-?\s*['\"]?\w+['\"]?", rest_of_line).group(0)):]
    commands = commands_run(f"{command_line[line_start:match.start()]} {HEREDOC_MARK} {rest_of_line}")
    holder = next(index for index, command in enumerate(commands) if HEREDOC_MARK in command.words)
    readers = [commands[holder]]
    for command in commands[holder + 1:]:
        if not command.after_pipe:
            break
        readers.append(command)
    return readers


# Why a heredoc must not run, or None. The Bash tool turns \n in a heredoc's body into a real line break, which broke
# escapes in Caracal fourteen times; one feeding an interpreter or writing a file goes around Edit and Write, which
# docs edits did three times (docs/MISTAKES.md).
def heredoc_problem(command_line):
    for match in HEREDOC.finditer(command_line):
        if "\\" in match.group(0).partition("\n")[2]:
            return ("This heredoc's body holds a backslash, which the Bash tool may turn into something else (\\n into "
                    "a line break): write the script to a file with Write, or change the file with Edit.")
        for command in heredoc_readers(command_line, match):
            if INTERPRETER.fullmatch(command.program):
                return (f"This heredoc feeds {command.program} a script, whose escapes the Bash tool may change: "
                        "write the script to the scratchpad with Write and run it, or change the file with Edit.")
            targets = FILE_REDIRECT.findall(" ".join(command.words))
            if command.program == "tee" or any(target.lower() not in NO_FILE for target in targets):
                return ("This heredoc writes a file, around Edit and Write (tooling rule): write it with Write, or "
                        "change it with Edit.")
    return None


PYTHON = re.compile(r"python[\d.]*|py")

# Python's options naming what it runs (-c, -m, alone or in a group, the code in the same word or the next: -Ic"x") or
# asking about Python itself, after which it never waits at its prompt; and those whose value is the next word.
PYTHON_RUNS = re.compile(r"-[A-Za-z]*([cm].*|[Vh?])|--(version|help.*)")
PYTHON_OPTIONS_WITH_VALUE = {"-X", "-W"}

# A redirect, its target in the same word or the next; < reads from a file.
REDIRECT = re.compile(r"(?:\d|&)?(>>?|<)(.*)")


# Why a command line must not run, or None: Python with no script (or -), and no pipe or file to read one from, waits at
# its prompt until stopped, as it did four times (docs/MISTAKES_FIXED.md). Windows takes /dev/null for a console.
def python_prompt(command_line):
    for command in commands_run(command_line):
        if PYTHON.fullmatch(command.program) and not command.after_pipe and waits_at_prompt(command.words[1:]):
            return (f"'{command.text}' gives Python no script, so it waits at its prompt until stopped: write the "
                    "script to the scratchpad with Write and run that.")
    return None


# Whether Python, given these words, has no script and no file on its input.
def waits_at_prompt(words):
    words = iter(words)
    from_input = False
    for word in words:
        redirect = REDIRECT.fullmatch(word)
        if redirect is not None:
            target = redirect.group(2) or next(words, "")
            if redirect.group(1) == "<" and target.lower() not in NO_FILE:
                return False
        elif from_input:
            continue
        elif word == "-":
            from_input = True
        elif not word.startswith("-") or PYTHON_RUNS.fullmatch(word):
            return False
        elif word in PYTHON_OPTIONS_WITH_VALUE:
            next(words, None)
    return True


# Why a command line must not run, or None: cat with no file (or -), and no pipe, < or heredoc to read, waits for typing
# until stopped, as one did for two minutes (docs/MISTAKES_FIXED.md, at 3). A pipe may end its line.
def cat_waits(command_line):
    joined = re.sub(r"\|[ \t]*\n\s*", "| ", HEREDOC.sub(" < heredoc\n", command_line))
    for command in commands_run(joined):
        if command.program == "cat" and not command.after_pipe and reads_nothing(command.words[1:]):
            return f"'{command.text}' gives cat no file, so it waits for typing until stopped: name a file or drop it."
    return None


# Whether cat, given these words, has no file and no redirected input. --help and --version read nothing either, but
# end at once.
def reads_nothing(words):
    words = iter(words)
    for word in words:
        redirect = REDIRECT.fullmatch(word)
        if redirect is None:
            if word.startswith("--") or not word.startswith("-"):
                return False
        elif redirect.group(1) == "<":
            return False
        elif not redirect.group(2):
            next(words, None)
    return True


# A command's words with quoted text kept whole, and sed's options: in place, alone or in a group (-Ei, -i.bak); its
# script or script file given by an option.
WHOLE_WORD = re.compile(r"(?:\"[^\"]*\"|'[^']*'|[^\s\"'])+")
SED_IN_PLACE = re.compile(r"-[nErsuz]*i.*|--in-place(=.*)?")
SED_SCRIPT = re.compile(r"(?:-[nErsuz]*e|--expression=?)(.*)", re.DOTALL)
SED_SCRIPT_FILE = re.compile(r"-[nErsuz]*f.*|--file.*")

# A sed script starting at a line number, or at a range ending in one.
SED_LINE_NUMBER = re.compile(r"\s*(\d|/[^/]*/\s*,\s*\d)")


# The scripts in sed's words: each -e's, else the first word that is no option; none with a script file.
def sed_scripts(words):
    scripts = []
    plain = []
    words = iter(words)
    for word in words:
        script = SED_SCRIPT.fullmatch(word)
        if SED_SCRIPT_FILE.fullmatch(word):
            return []
        if script is not None:
            scripts.append(script.group(1) or next(words, ""))
        elif not word.startswith("-"):
            plain.append(word)
    return scripts or plain[:1]


# Why a command line must not run, or None: sed changing a file in place by line number, which hit the wrong lines
# (docs/MISTAKES_FIXED.md, at 3). Only a script's first address is read.
def sed_by_line(command_line):
    for command in commands_run(command_line):
        if command.program != "sed":
            continue
        words = [re.sub(r"[\"']", "", word) for word in WHOLE_WORD.findall(command.text)[1:]]
        if (any(SED_IN_PLACE.fullmatch(word) for word in words)
                and any(SED_LINE_NUMBER.match(script) for script in sed_scripts(words))):
            return (f"'{command.text}' changes a file by line number, which is easily the wrong line: change it with "
                    "Edit, by its text (tooling rule).")
    return None


GREP_MAX_COUNT = re.compile(r"-m\d*|--max-count(=\d+)?")


# The readers that stop early, closing the pipe: head, grep -m, Select-Object -First.
def cuts_short(command):
    words = [word.lower() for word in command.words[1:]]
    if command.program == "head":
        return True
    if command.program == "grep":
        return any(GREP_MAX_COUNT.fullmatch(word) for word in words)
    return command.program in ("select-object", "select") and "-first" in words


# A search for "error" without its colon, which every compile line's -Werror matches.
ERROR_WITHOUT_COLON = re.compile(r"error(?!:)", re.IGNORECASE)
SEARCHERS = {"grep", "select-string", "sls", "findstr"}


# Why a command line must not run, or None: make's output cut short by a reader that stops early (make dies before it
# links and a stale exe runs), or searched for "error" without its colon (docs/MISTAKES.md, both at 3).
def make_output_problem(command_line):
    in_make_pipeline = False
    for command in commands_run(command_line):
        if not command.after_pipe:
            in_make_pipeline = command.program == "make"
            continue
        if not in_make_pipeline:
            continue
        if cuts_short(command):
            return (f"'{command.text}' stops reading make's output early, so make can die before it links and a stale "
                    f"exe runs: write the output to a file and search that (tooling rule).")
        searched = command.text.split(None, 1)[1] if " " in command.text else ""
        if command.program in SEARCHERS and ERROR_WITHOUT_COLON.search(searched):
            return (f"'{command.text}' searches make's output for 'error' without its colon, which every compile line's "
                    f"-Werror matches: search for 'error:'.")
    return None


# Why a command line must not run, or None: a build with a flag that breaks the tests.
def forbidden_flags(command_line):
    for command in commands_run(command_line):
        flag = FORBIDDEN_FLAG.search(command.text)
        builds = command.program in BUILDERS or SETS_FLAGS.search(" ".join(command.words))
        if flag is not None and builds:
            return (f"{flag.group(0)} is never used here (CLAUDE.md rule 5): the tests rely on asserts and exact "
                    f"floating point.")
    return None


# Why text must not be written to a file, or None: a forbidden flag in a build file, outside a comment.
def forbidden_flags_in_build_file(path, text):
    name = Path(path).name
    if not BUILD_FILE.search(name):
        return None
    for line in text.splitlines():
        flag = FORBIDDEN_FLAG.search(line.split("#", 1)[0])
        if flag is not None:
            return f"{flag.group(0)} in {name} is never allowed (CLAUDE.md rule 5)."
    return None


# Why a command line needs the user's go first, or None for a routine one.
def slow_run(command_line):
    for command in commands_run(command_line):
        if command.program in BUILDERS and any(SLOW_TARGET.fullmatch(word) for word in command.words[1:]):
            return f"'{command.text}' runs a slow suite: the user asks for these themselves."
    return None


# A script that boots QEMU, the scratchpad's too (boots.ps1, bootplants.py), or a boot test named to a script; not its
# log, nor the runner's own tests (test_qemu_run.py), which start none.
BOOTS = re.compile(r"(?<![\w-])((boots?|qemu_run|visible_tests|\w*plants)\d*\.(ps1|py)|boot-([\w-]+-)?test(?![\w.-]))")


# The command of a line that boots QEMU or runs the suite, or None.
def boot_command(command_line):
    for command in commands_run(command_line):
        if command.program == "make":
            boots = any(word == "test" or BOOTS.fullmatch(word) for word in command.words[1:])
        elif command.program in LAUNCHERS or command.program.endswith((".ps1", ".py")):
            boots = BOOTS.search(command.text)
        else:
            boots = QEMU_PROGRAM.fullmatch(command.program)
        if boots:
            return command.text
    return None


def overwatch_runs():
    listed = subprocess.run(["tasklist", "/FI", "IMAGENAME eq Overwatch*", "/NH", "/FO", "CSV"], capture_output=True,
                            text=True).stdout
    return '"overwatch' in listed.lower()


# Why the user is asked before a boot, or None: it would take the machine from their game. Claude looked for the game in
# the same step as the boots three times (docs/MISTAKES_FIXED.md). runs is called only for a boot.
def game_question(command_line, runs):
    command = boot_command(command_line)
    if command is None or not runs():
        return None
    return f"Overwatch is running, and '{command}' boots QEMU: run it now?"


# Why a QEMU started by hand breaks rule 2, or None: it must run hidden, and be named as Claude's so the end-of-turn
# check finds it if it is left running.
def qemu_problem(command_line):
    for command in commands_run(command_line):
        if QEMU_PROGRAM.fullmatch(command.program) is None:
            continue
        if HIDDEN_DISPLAY.search(command.text) is None:
            return "QEMU runs hidden (CLAUDE.md rule 2): add -display none."
        if CLAUDE_QEMU_NAME.search(command.text) is None:
            return ("Name Claude's QEMU (-name claude or -name claude-<what>), so a copy left running is found at "
                    "the end of the turn (CLAUDE.md rule 2).")
    return None


# Whether a word names a disk writer: a program, a script (.ps1, .py) or a cmdlet.
def disk_writer(word):
    name = re.sub(r"\.(ps1|py|cmd|bat)$", "", program_name(word))
    return name in DISK_PROGRAMS or name.startswith("mkfs") or DISK_CMDLET.fullmatch(name) is not None


# Why a command line breaks rule 3, or None: Claude writes to no disk; only the user's own command writes, to the USB
# stick named by serial. A guard against Claude's mistakes, not a sandbox: a script Claude wrote could still call a
# writer, which Windows refuses without the administrator rights Claude does not have.
def disk_write(command_line):
    raw = RAW_DRIVE.search(command_line)
    if raw is not None:
        return f"'{raw.group(0)}' opens a disk raw: Claude writes to no disk (CLAUDE.md rule 3)."
    for command in commands_run(command_line):
        words = LAUNCHED_WORD.findall(command.text) if command.program in LAUNCHERS else [command.program]
        writer = next((word for word in words if disk_writer(word)), None)
        if writer is not None:
            return (f"'{writer}' changes disks, partitions or boot settings: Claude writes to no disk, the user runs it "
                    f"(CLAUDE.md rule 3). Get-Disk, Get-Partition and Get-Volume only read.")
    return None


# git's subcommand (commit, merge) and the words after it, or None when the command is not git.
def git_subcommand(command):
    if command.program != "git":
        return None
    words = command.words[1:]
    while words and words[0].startswith("-"):
        words = words[2:] if words[0] in GIT_OPTIONS_WITH_VALUE else words[1:]
    return (words[0], words[1:]) if words else None


# The git subcommands a command line runs, with their words.
def git_subcommands(command_line):
    found = [git_subcommand(command) for command in commands_run(command_line)]
    return [subcommand for subcommand in found if subcommand is not None]


# The branch a command makes and switches to (git switch -c x), or None.
def made_branch(command):
    subcommand = git_subcommand(command)
    if subcommand is None or subcommand[0] not in MAKES_BRANCH:
        return None
    name, words = subcommand
    for index, word in enumerate(words[:-1]):
        if word in MAKES_BRANCH[name]:
            return words[index + 1]
    return None


# Each git subcommand a line runs, with its words and the branch it runs on. The hook runs before the line, so it
# reads branch, the one checked out now; a branch made earlier in the line counts only through a chain of &&, which
# stops if making it failed.
def git_subcommands_on_branches(command_line, branch):
    found = []
    made = None
    for command in commands_run(command_line):
        if not command.after_success:
            made = None
        subcommand = git_subcommand(command)
        if subcommand is not None:
            found.append((*subcommand, made or branch))
        made = made_branch(command) or made
    return found


# The branch a line's first commit runs on; branch, the one checked out now, when it makes none.
def commit_branch(command_line, branch):
    for name, _, on_branch in git_subcommands_on_branches(command_line, branch):
        if name == "commit":
            return on_branch
    return branch


# Why git commands break the branch flow (CLAUDE.md rule 12), or None. On main, the only commit is the one finishing
# a merge (after resolving conflicts); merges keep the branch in the history with --no-ff.
def main_branch_problem(command_line, branch, merging):
    for name, words, on_branch in git_subcommands_on_branches(command_line, branch):
        if on_branch != "main":
            continue
        if name == "commit" and not merging:
            return ("Committing straight onto main: make a feature branch, commit there, merge with --no-ff (rule 12). "
                    "In one command, join them with && (git switch -c x && git commit), so the hook sees the branch.")
        stops_a_merge = any(word in ("--abort", "--continue", "--quit") for word in words)
        if name == "merge" and "--no-ff" not in words and not stops_a_merge:
            return "Merges into main use --no-ff, so the branch stays visible in the history (CLAUDE.md rule 12)."
    return None


# Why a commit on a feature branch skips the roadmap, or None. Each step's commit ticks or rewrites its line, and new
# work goes on the roadmap before its code (CLAUDE.md rule 4 and Docs), so code changed without ROADMAP.md is blocked.
# Merges bring commits that passed already; main has its own check (main_branch_problem).
def roadmap_problem(changed, branch, merging):
    if branch == "main" or merging or "ROADMAP.md" in changed:
        return None
    code = [path for path in changed if is_described_code(path, ())]
    if not code:
        return None
    return (f"This commit changes code ({', '.join(code[:MOST_NAMED])}) but not ROADMAP.md: tick or rewrite the "
            "step's line, or list the piece it finishes under its step first (CLAUDE.md rule 4 and Docs).")


# Runs git in the repo and returns its output, or "" when git fails.
def git(*arguments):
    # UTF-8 as the docs are, not the Windows code page.
    result = subprocess.run(["git", "-C", str(REPO_ROOT), *arguments], capture_output=True, encoding="utf-8",
                            errors="replace")
    return result.stdout.strip() if result.returncode == 0 else ""


# Shows the reason to Claude and stops the hook with exit code 2.
def block(reason):
    print(reason, file=sys.stderr)
    sys.exit(2)


# Asks the user before a PreToolUse call runs, with the reason shown in the permission question.
def ask(reason):
    print(json.dumps({"hookSpecificOutput": {"hookEventName": "PreToolUse", "permissionDecision": "ask",
                                             "permissionDecisionReason": reason}}))


# Tells Claude something before a PreToolUse call runs, and shows it to the user too; never blocks.
def remind(text):
    print(json.dumps({"systemMessage": text,
                      "hookSpecificOutput": {"hookEventName": "PreToolUse", "additionalContext": text}}))


# The facts in a doc's text (BACKTICKED, LINK, NUMBER), each once, in the order first met; code blocks count too.
def doc_facts(text):
    facts = {}
    for match in BACKTICKED.finditer(text):
        facts.setdefault("`" + match.group(1) + "`", None)
    for match in LINK.finditer(text):
        # A bare URL ends before its sentence's punctuation.
        facts.setdefault(match.group(1) or match.group(0).rstrip(".,;:"), None)
    for match in NUMBER.finditer(BACKTICKED.sub(" ", text)):
        number, unit = match.group(1), match.group(2) or ""
        if unit or "." in number or len(number) >= 2:
            facts.setdefault(number + (" " + unit if unit else ""), None)
    return list(facts)


# What vanished: (path, fact) for each fact a changed doc had (old_docs: path to its last committed text) that no doc
# has now (new_docs: every doc's text now, by path). A fact moved to another doc, or kept in the same one, is not
# named. A current doc's fact is kept only by a current doc: the build log naming it does not stand in for its
# description dropped from an architecture file (moving one there on purpose is named, a cheap false alarm).
def vanished_facts(old_docs, new_docs):
    in_current = set()
    in_records = set()
    for path, text in new_docs.items():
        (in_current if docs_check.is_current_doc(path) else in_records).update(doc_facts(text))
    vanished = []
    for path, text in old_docs.items():
        kept = in_current if docs_check.is_current_doc(path) else in_current | in_records
        vanished.extend((path, fact) for fact in doc_facts(text) if fact not in kept)
    return vanished


# The reminder for what vanished, or None when nothing did.
def vanished_reminder(vanished):
    if not vanished:
        return None
    named = "; ".join(f"{path}: {fact}" for path, fact in vanished[:MOST_NAMED])
    more = f" (and {len(vanished) - MOST_NAMED} more)" if len(vanished) > MOST_NAMED else ""
    return (f"Gone from every doc since HEAD: {named}{more}. Compact, never lose meaning: put back or move to its home "
            f"what still holds; tell the user what was dropped and why.")


# Whether a changed file is code an architecture file should describe: anything in a covered folder, the root build
# files, and anything a Covers: line claims (.claude/settings.json); never a doc.
def is_described_code(path, prefixes):
    if path.endswith(".md"):
        return False
    in_code_folder = path.split("/", 1)[0] in docs_check.COVERED_FOLDERS or path in docs_check.ROOT_CODE_FILES
    return in_code_folder or path.startswith(prefixes)


# The doc describing a path: the one with its longest covering prefix, or None.
def describing_doc(path, covering):
    prefixes = [prefix for prefix in covering if path.startswith(prefix)]
    return covering[max(prefixes, key=len)] if prefixes else None


# The reminder for changed code whose doc did not change (covering: prefix to doc), or None. A reminder, never a
# block: most commits (fixes, tuning) change nothing a doc describes.
def docs_reminder(changed, covering):
    stale = {}
    for path in changed:
        if not is_described_code(path, tuple(covering)):
            continue
        doc = describing_doc(path, covering)
        if doc not in changed:
            stale.setdefault(doc, []).append(path)
    if not stale:
        return None
    parts = []
    for doc, paths in stale.items():
        named = ", ".join(paths[:MOST_NAMED]) + (f" (and {len(paths) - MOST_NAMED} more)" if len(paths) > MOST_NAMED
                                                 else "")
        whose = f"{doc} did not" if doc else "no docs/architecture file's Covers: line claims it"
        parts.append(f"{named} changed; {whose}")
    return (f"Docs reminder: {'. '.join(parts)}. If behaviour changed, rewrite its section (do not append) and commit "
            f"that too.")


# The paths changed since HEAD, staged or not, and new files: `git add -A && git commit` stages in the same command.
def changed_paths():
    tracked = git("diff", "HEAD", "--name-only").splitlines()
    untracked = git("ls-files", "--others", "--exclude-standard").splitlines()
    return [line for line in tracked + untracked if line]


# Every doc's text now (tracked or new Markdown), by path from the repo's root; unreadable files left out.
def docs_now():
    docs = {}
    for path in git("ls-files", "--cached", "--others", "--exclude-standard", "*.md").splitlines():
        try:
            docs[path] = (REPO_ROOT / path).read_text(encoding="utf-8", errors="replace")
        except OSError:
            pass
    return docs


# The changed docs' last committed text, by path (none on a first commit).
def docs_at_head():
    docs = {}
    for path in git("diff", "HEAD", "--name-only", "--", "*.md").splitlines():
        text = git("show", f"HEAD:{path}")
        if text:
            docs[path] = text
    return docs


# The reminders before a commit, joined, or None when there are none.
def commit_reminders():
    reminders = [vanished_reminder(vanished_facts(docs_at_head(), docs_now())),
                 docs_reminder(changed_paths(), docs_check.covering_docs(REPO_ROOT))]
    reminders = [reminder for reminder in reminders if reminder is not None]
    return " ".join(reminders) if reminders else None


# The process ids among (pid, command line) pairs that are Claude's own QEMUs.
def claudes_qemus(processes):
    return [pid for pid, command_line in processes if CLAUDE_QEMU_NAME.search(command_line or "")]


# (pid, command line) of every running QEMU. tasklist first, since it is quick and almost always finds nothing; only
# then PowerShell, slower, for the command lines.
def qemu_processes():
    listed = subprocess.run(["tasklist", "/FI", "IMAGENAME eq qemu-system-*", "/NH", "/FO", "CSV"],
                            capture_output=True, text=True).stdout
    if '"qemu-system-' not in listed.lower():
        return []
    query = ("Get-CimInstance Win32_Process -Filter \"name like 'qemu-system-%'\" | "
             "ForEach-Object { \"$($_.ProcessId)`t$($_.CommandLine)\" }")
    output = subprocess.run(["powershell", "-NoProfile", "-Command", query], capture_output=True, text=True).stdout
    processes = []
    for line in output.splitlines():
        pid, _, command_line = line.partition("\t")
        if pid.strip().isdigit():
            processes.append((int(pid), command_line))
    return processes


# The QEMU check (Stop): keeps the turn going while one of Claude's QEMUs runs (CLAUDE.md rule 2). Every time, whether
# or not a Stop hook already fired: a QEMU Claude started, Claude can stop.
def check_qemu(event):
    pids = claudes_qemus(qemu_processes())
    if pids:
        block(f"Your QEMU is still running (process {', '.join(map(str, pids))}). Send it quit over QMP, or "
              f"Stop-Process -Id it, then check Get-Process qemu-system-* (CLAUDE.md rule 2).")


# The commands check (PreToolUse, Bash and PowerShell): blocks forbidden flags, disk writes, QEMU shown or unnamed, a
# heredoc with a backslash, feeding an interpreter or writing a file, Python left at its prompt, cat without a file, sed
# by line number, make's output cut short, breaks of the branch flow and code committed without the roadmap; asks before
# slow runs, and before a boot while Overwatch runs; reminds of the docs before a commit.
def check_commands(event):
    command_line = event.get("tool_input", {}).get("command", "")
    problem = (forbidden_flags(command_line) or disk_write(command_line) or qemu_problem(command_line)
               or heredoc_problem(command_line) or python_prompt(command_line) or cat_waits(command_line)
               or sed_by_line(command_line) or make_output_problem(command_line))
    subcommands = [name for name, _ in git_subcommands(command_line)]
    if problem is None and ("commit" in subcommands or "merge" in subcommands):
        branch = git("rev-parse", "--abbrev-ref", "HEAD")
        merging = git("rev-parse", "-q", "--verify", "MERGE_HEAD") != ""
        problem = main_branch_problem(command_line, branch, merging)
        if problem is None and "commit" in subcommands:
            problem = roadmap_problem(changed_paths(), commit_branch(command_line, branch), merging)
    if problem is not None:
        block(problem)
    question = slow_run(command_line) or game_question(command_line, overwatch_runs)
    if question is not None:
        ask(question)
    elif "commit" in subcommands:
        reminder = commit_reminders()
        if reminder is not None:
            remind(reminder)


# The build-files check (PreToolUse, Edit and Write): the text an edit would put in a build file.
def check_build_files(event):
    tool_input = event.get("tool_input", {})
    text = tool_input.get("new_string") or tool_input.get("content") or ""
    problem = forbidden_flags_in_build_file(tool_input.get("file_path", ""), text)
    if problem is not None:
        block(problem)


# The format hook (PostToolUse, Edit and Write): formats a just-written C file in place with the repo's
# .clang-format. A failure is shown to Claude (exit 2 after the tool ran), so an unformatted file is never silent.
# Two string literals joined, on one line or across lines: "a" "b".
LITERAL_JOIN = re.compile(r'"\s+"')


# The joins of adjacent string literals in a C text.
def literal_joins(text):
    return len(LITERAL_JOIN.findall(text))


# Why a formatted file needs a look, or None: clang-format splits adjacent string literals mid-word on a long line
# ("wai" "t"), three times in this repo (docs/MISTAKES.md), so more joins after formatting than before are told.
def split_literal_problem(name, before, after):
    if literal_joins(after) <= literal_joins(before):
        return None
    return (f"clang-format split a string literal in {name} (more adjacent literals than were written): put the call "
            "between // clang-format off and // clang-format on, or shorten its line.")


def check_format(event):
    path = Path(event.get("tool_input", {}).get("file_path", ""))
    # The project's root, not the event's cwd: that is the shell's folder after a cd.
    root = Path(os.environ.get("CLAUDE_PROJECT_DIR") or REPO_ROOT)
    if not path.is_file() or not wants_format(path, root):
        return
    program = clang_format()
    if program is None:
        block(f"clang-format was not found, so {path.name} is not formatted: install it with MSYS2 (pacman).")
    before = path.read_text(encoding="utf-8", errors="replace")
    result = subprocess.run([program, "-i", f"--style=file:{root / '.clang-format'}", str(path)], capture_output=True,
                            text=True)
    if result.returncode != 0:
        block(f"clang-format failed on {path.name}: {result.stderr.strip()}")
    problem = split_literal_problem(path.name, before, path.read_text(encoding="utf-8", errors="replace"))
    if problem is not None:
        block(problem)


CHECKS = {"commands": check_commands, "build-files": check_build_files, "format": check_format, "qemu": check_qemu}


# The hook event Claude Code writes on stdin. utf-8-sig: a PowerShell pipe puts a byte-order mark first.
def read_event(stream):
    return json.loads(stream.read().decode("utf-8-sig") or "{}")


if __name__ == "__main__":
    CHECKS[sys.argv[1]](read_event(sys.stdin.buffer))
