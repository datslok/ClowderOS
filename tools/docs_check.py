"""Checks that keep the docs true and small (docs/architecture/docs-check.md).

Run from the repo root: python -I tools/docs_check.py. Prints each problem and exits 1 if there are any.
The limits are the ones .claude/rules/docs.md states; each is named once, here.
"""

import os
import re
import sys
from pathlib import Path
from urllib.parse import unquote

KILOBYTE = 1024

# What loads into every session stays small; a reference file past its budget splits into narrower topics.
ROOT_CLAUDE_KILOBYTES = 8
RULE_FILE_KILOBYTES = 4
README_KILOBYTES = 20
REFERENCE_FILE_KILOBYTES = 20
LOG_PART_KILOBYTES = 30

# Longer than about four sentences is a wall of prose in a file Claude reads as rules. Table rows are exempt.
LONGEST_RULE_LINE = 400

# A roadmap step is one short line; code and link targets do not count, so long branch names cost nothing.
LONGEST_ROADMAP_STEP = 120

# Folders that hold no docs of ours: build output, git's own, and others' code vendored unmodified.
SKIPPED_FOLDERS = {"build", ".git", "external"}

# Files that are code or docs: a bare name with one of these is looked for in the repo.
CODE_EXTENSIONS = (".md", ".h", ".c", ".S", ".ld", ".py", ".ps1")

# Build outputs a doc may name: they need not exist.
UNVERSIONED_PREFIXES = ("build/",)

# Characters no repo path holds: placeholders (<name>), wildcards, commands, Windows paths, links, assignments, home
# folders (~/).
NOT_IN_PATHS = set(' <>*{}\\:$="~')

# Twelve identical words in a row are almost never a coincidence, while shorter runs catch stock phrases.
REPEATED_RUN_WORDS = 12

# Where every code file needs an architecture file's Covers: line.
COVERED_FOLDERS = ("src", "tests", "tools")

# Build files at the root whose names docs may mention, besides the code in COVERED_FOLDERS.
ROOT_CODE_FILES = ("Makefile", ".clang-format")

# A date as the docs write them ("2026-11-25", "Nov 25"): history, which belongs in the build log or roadmap.
DATE = re.compile(r"\b(19|20)\d\d-\d\d-\d\d\b|\b(Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Oct|Nov|Dec)[a-z]* \d{1,2}\b")

# A timing ("16 ms", "60 fps"): measured, it belongs in the build log; a budget may stay.
MEASUREMENT = re.compile(r"\b\d+(\.\d+)? ?(ms|us|fps|FPS)\b")

# Vendored headers each included by one src/ folder only, so the code behind it can be swapped (CLAUDE.md, Decisions):
# Limine's hand-over by boot/, uACPI by acpi/. Lowercase: Windows file names ignore case.
VENDORED_HEADERS = {
    "boot": re.compile(r"limine(\.h$|/)"),
    "acpi": re.compile(r"uacpi(\.h$|/)"),
}


def relative(root, file):
    return file.relative_to(root).as_posix()


def is_skipped(root, file):
    return bool(SKIPPED_FOLDERS.intersection(file.relative_to(root).parts))


def markdown_files(root):
    return [file for file in sorted(root.rglob("*.md")) if not is_skipped(root, file)]


# The files Claude reads as instructions: CLAUDE.md files, rules and skills.
def is_rule_file(path):
    return bool(path == "CLAUDE.md" or path.endswith("/CLAUDE.md") or re.fullmatch(r"\.claude/rules/[^/]+\.md", path)
                or re.fullmatch(r"\.claude/skills/[^/]+/SKILL\.md", path))


# A file's budget in kilobytes, or None when it has none.
def budget_of(path):
    if path == "CLAUDE.md":
        return ROOT_CLAUDE_KILOBYTES
    if is_rule_file(path):
        return RULE_FILE_KILOBYTES
    if path == "README.md":
        return README_KILOBYTES
    if re.fullmatch(r"docs/(architecture|research)/[^/]+\.md", path):
        return REFERENCE_FILE_KILOBYTES
    # The build log and its parts (docs/buildlog/), each at most a part's size.
    if path == "docs/BUILDLOG.md" or re.fullmatch(r"docs/buildlog/[^/]+\.md", path):
        return LOG_PART_KILOBYTES
    return None


# A doc's lines with their numbers, leaving out fenced code blocks: commands and examples there are not prose.
def prose_lines(text):
    lines = []
    in_code = False
    for number, line in enumerate(text.split("\n"), start=1):
        if line.lstrip().startswith("```"):
            in_code = not in_code
            continue
        if not in_code:
            lines.append((number, line))
    return lines


def backticked(line):
    return re.findall(r"`([^`]+)`", line)


# ---- Sizes ----


def check_budgets(root):
    problems = []
    for file in markdown_files(root):
        path = relative(root, file)
        budget = budget_of(path)
        size = file.stat().st_size
        if budget is not None and size > budget * KILOBYTE:
            problems.append(f"{path}: {size / KILOBYTE:.1f} KB, over its budget of {budget} KB")
    return problems


def check_rule_lines(root):
    problems = []
    for file in markdown_files(root):
        path = relative(root, file)
        if not is_rule_file(path):
            continue
        for number, line in prose_lines(file.read_text(encoding="utf-8")):
            if len(line) > LONGEST_RULE_LINE and not line.lstrip().startswith("|"):
                problems.append(f"{path}:{number}: a line of {len(line)} characters (at most {LONGEST_RULE_LINE})")
    return problems


# A step's prose: the text after its checkbox, without `code` spans and without link targets.
def step_prose(text):
    text = re.sub(r"`[^`]*`", "", text)
    return re.sub(r"\]\([^)]*\)", "]", text)


def check_roadmap_steps(root):
    roadmap = root / "ROADMAP.md"
    if not roadmap.exists():
        return []
    problems = []
    for number, line in prose_lines(roadmap.read_text(encoding="utf-8")):
        step = re.match(r"\s*- \[[ x]\] (.*)", line)
        if step is None:
            continue
        length = len(step_prose(step.group(1)))
        if length > LONGEST_ROADMAP_STEP:
            problems.append(f"ROADMAP.md:{number}: a step of {length} characters of prose "
                            f"(at most {LONGEST_ROADMAP_STEP})")
    return problems


# ---- Status ----


# A doc's status line and the phase it is at: the highest it names, as a status names the phase done and the one
# begun. None when it has no status line naming a phase.
def status_phase(file):
    for number, line in prose_lines(file.read_text(encoding="utf-8")):
        if line.startswith("**Status:**"):
            phases = [int(phase) for phase in re.findall(r"\bphase (\d+)", line, re.IGNORECASE)]
            if phases:
                return number, max(phases)
    return None


# README's status names the phase the roadmap's does, so finishing a phase cannot leave the README behind.
def check_status(root):
    readme, roadmap = root / "README.md", root / "ROADMAP.md"
    if not (readme.exists() and roadmap.exists()):
        return []
    statuses = {}
    for file in (readme, roadmap):
        statuses[file.name] = status_phase(file)
        if statuses[file.name] is None:
            return [f"{file.name}: no **Status:** line naming a phase"]
    number, readme_phase = statuses["README.md"]
    roadmap_phase = statuses["ROADMAP.md"][1]
    if readme_phase == roadmap_phase:
        return []
    return [f"README.md:{number}: the status is at phase {readme_phase}, the roadmap's at phase {roadmap_phase}"]


# ---- Make targets ----


# A make command in code: `make` as a word, then its words up to a shell separator or a redirect.
MAKE_COMMAND = re.compile(r"(?:^|[\s;&|(])make(?=[\s;&|)>]|$)((?:[ \t]+[^\s;&|()>]+)*)")


# The makefile's targets: the names on its rule lines and its .PHONY line. On .PHONY, a variable set once to plain
# words (BOOT_TESTS := ...) stands for its words, as targets made in a loop are listed so. Other targets named by a
# variable ($(KERNEL)) or a pattern (%) are left out: a doc names the phony ones. A line ending in a backslash goes on
# with the next, as make reads it.
def makefile_targets(makefile):
    lines = re.sub(r"\\\n\s*", " ", makefile.read_text(encoding="utf-8")).split("\n")
    lists = dict(re.fullmatch(r"([A-Z_]+) := ([^$]*)", line).groups() for line in lines
                 if re.fullmatch(r"[A-Z_]+ := [^$]*", line))
    names = []
    for line in lines:
        # A rule line, not a recipe (a tab), a comment, an assignment (:=) or an -include.
        rule = re.match(r"([^\s:=#-][^:=]*)::?(?!=)(.*)", line)
        if rule is None:
            continue
        if rule.group(1).strip() != ".PHONY":
            names.extend(rule.group(1).split())
            continue
        for name in rule.group(2).split():
            listed = re.fullmatch(r"\$\(([A-Z_]+)\)", name)
            names.extend(lists.get(listed.group(1), "").split() if listed else [name])
    return {name for name in names if "$" not in name and "%" not in name}


# A doc's code with line numbers: its code spans, and whole lines in fenced blocks, where commands are written.
def code_pieces(text):
    pieces = []
    in_code = False
    for number, line in enumerate(text.split("\n"), start=1):
        if line.lstrip().startswith("```"):
            in_code = not in_code
        elif in_code:
            pieces.append((number, line))
        else:
            pieces.extend((number, span) for span in backticked(line))
    return pieces


# The targets a make command names: not flags (-B), settings (V=1), numbers (-j 8) or placeholders (<target>).
def named_targets(arguments):
    return [word for word in arguments.split()
            if not (word.startswith("-") or word.isdigit() or any(character in word for character in "=<$`'\""))]


# Every `make <target>` in a current doc is a target of the makefile, so a renamed target cannot leave a doc behind.
def check_make_targets(root):
    makefile = root / "Makefile"
    if not makefile.exists():
        return []
    targets = makefile_targets(makefile)
    problems = []
    for file in markdown_files(root):
        path = relative(root, file)
        if not is_current_doc(path):
            continue
        for number, piece in code_pieces(file.read_text(encoding="utf-8")):
            for command in MAKE_COMMAND.finditer(piece):
                for target in named_targets(command.group(1)):
                    if target not in targets:
                        problems.append(f"{path}:{number}: `make {target}`: the makefile has no such target")
    return problems


# ---- Links ----


# An inline link or image, [text](target "title"), its target in <> when it holds spaces; and a reference
# definition, [name]: target.
INLINE_LINK = re.compile(r"\[[^\]]*\]\(\s*(<[^>]*>|[^)\s]+)")
REFERENCE_LINK = re.compile(r"^ {0,3}\[[^\]]+\]:\s*(<[^>]*>|\S+)")

# A scheme (https:, mailto:): a link out of the repo, not checked.
SCHEME = re.compile(r"[A-Za-z][A-Za-z0-9+.-]*:")


def link_targets(line):
    prose = without_code(line)
    targets = INLINE_LINK.findall(prose)
    reference = REFERENCE_LINK.match(prose)
    if reference is not None:
        targets.append(reference.group(1))
    return [target.strip("<>") for target in targets]


# Whether a path below the root exists with exactly this case: Windows ignores case, GitHub does not.
def exists_exactly(root, relative_path):
    folder = root
    for part in Path(relative_path).parts:
        if not folder.is_dir() or part not in os.listdir(folder):
            return False
        folder = folder / part
    return True


# What is wrong with a link from a doc, or None: found from the doc's own folder, or from the root with a leading /,
# as GitHub does.
def link_problem(root, doc, target):
    if target.startswith("#") or SCHEME.match(target):
        return None
    file_part = unquote(re.split(r"[#?]", target)[0])
    base = root if file_part.startswith("/") else doc.parent
    relative_path = os.path.relpath(os.path.normpath(base / file_part.lstrip("/")), root)
    if relative_path == ".." or relative_path.startswith(".." + os.sep):
        return "is outside the repo"
    return None if exists_exactly(root, relative_path) else "does not exist (the case counts)"


# Every Markdown link to a repo file points to one that exists, in every doc: a broken link is broken anywhere.
def check_links(root):
    problems = []
    for file in markdown_files(root):
        path = relative(root, file)
        for number, line in prose_lines(file.read_text(encoding="utf-8")):
            for target in link_targets(line):
                problem = link_problem(root, file, target)
                if problem is not None:
                    problems.append(f"{path}:{number}: the link to {target} {problem}")
    return problems


# ---- Done phases ----


# This check's own tests hold made-up names and stale wording as data: read as code, they would count.
CHECKS_OWN_TESTS = "tools/test_docs_check.py"

# A phase the roadmap marks done, with its dates or without: "## Phase 0: Foundations (done, Nov 25 2026)".
DONE_HEADING = re.compile(r"## Phase (\d+):.*\(done\b[^()]*\)\s*$")
PHASE = re.compile(r"\bphase (\d+)\b", re.IGNORECASE)
BRACKETED_PHASE = re.compile(r"\([^()]*\bphase (\d+)\b[^()]*\)", re.IGNORECASE)

# Wording that waits for something to be built. \s+ between the words, so this file does not match itself.
FUTURE_WORDING = re.compile(r"\bonce\s+built\b|\bnot\s+yet\s+built\b|\buntil\s+(it|they|this)\s+(is\s+|are\s+)?"
                            r"(built|exists?)\b", re.IGNORECASE)


# The code files in src/, tests/ and tools/, without this check's own tests.
def code_files(root):
    files = []
    for folder in COVERED_FOLDERS:
        files.extend(file for file in sorted((root / folder).rglob("*"))
                     if file.is_file() and not is_skipped(root, file) and relative(root, file) != CHECKS_OWN_TESTS)
    return files


def done_phases(root):
    roadmap = root / "ROADMAP.md"
    if not roadmap.exists():
        return set()
    return {int(heading.group(1)) for line in roadmap.read_text(encoding="utf-8").split("\n")
            if (heading := DONE_HEADING.match(line)) is not None}


# What is stale on a line, or None: future wording names a phase still ahead, so it can be found once that phase is
# done; a bracketed phase that is done was a promise kept.
def done_phase_problem(line, done):
    future = FUTURE_WORDING.search(line)
    if future is not None:
        phases = {int(phase) for phase in PHASE.findall(line)}
        if not phases:
            return f'"{future.group()}" names no phase: name the one it waits for'
        if phases <= done:
            return f'"{future.group()}" is about phase {min(phases)}, which is done'
    for bracket in BRACKETED_PHASE.finditer(line):
        if int(bracket.group(1)) in done:
            return f'"{bracket.group()}": phase {bracket.group(1)} is done'
    return None


# Current docs and code comments name no done phase as to come, so finishing a phase cannot leave a promise behind.
def check_done_phases(root):
    done = done_phases(root)
    files = [file for file in markdown_files(root) if is_current_doc(relative(root, file))] + code_files(root)
    problems = []
    for file in files:
        for number, line in prose_lines(file.read_text(encoding="utf-8", errors="replace")):
            # Code spans are examples, as in this check's own doc.
            problem = done_phase_problem(without_code(line), done)
            if problem is not None:
                problems.append(f"{relative(root, file)}:{number}: {problem}")
    return problems


# ---- Paths named in docs ----


# Docs saying how things are now. The roadmap, build log and research may name what is planned or gone.
def is_current_doc(path):
    return bool(is_rule_file(path) or path in ("README.md", "docs/INDEX.md", "docs/LAYOUT.md")
                or re.fullmatch(r"docs/architecture/[^/]+\.md", path))


# Whether a code span names a file or folder of the repo, rather than a command, a placeholder or another name.
def is_repo_path(span):
    # A leading / is the system's own path (/proc, /dev/null): what the kernel serves, not a file of the repo.
    if NOT_IN_PATHS.intersection(span) or span.startswith(("-", "/")):
        return False
    if "/" not in span and (span.startswith(".") or not span.endswith(CODE_EXTENSIONS)):
        return False
    return not span.startswith(UNVERSIONED_PREFIXES)


def repo_file_names(root):
    return {file.name for file in root.rglob("*") if file.is_file() and not is_skipped(root, file)}


# A path is looked for from the repo root, src/ and the doc's own folder, with or without .h or .c (docs name a
# module by its stem: mm/page).
def path_exists(root, span, doc):
    for base in (root, root / "src", doc.parent):
        for suffix in ("", ".h", ".c"):
            if (base / (span + suffix)).exists():
                return True
    return False


def check_paths(root):
    names = repo_file_names(root)
    # The layout table is the plan for src/: its folders may be named before they exist, with or without src/ (rules
    # name acpi/ and src/acpi/).
    layers = layout_layers(root)
    planned_folders = {f"{folder}/" for folder in layers} | {f"src/{folder}/" for folder in layers}
    problems = []
    for file in markdown_files(root):
        path = relative(root, file)
        if not is_current_doc(path):
            continue
        for number, line in prose_lines(file.read_text(encoding="utf-8")):
            for span in backticked(line):
                if not is_repo_path(span) or span in planned_folders:
                    continue
                found = path_exists(root, span, file) if "/" in span else span in names
                if not found:
                    problems.append(f"{path}:{number}: `{span}` does not exist")
    return problems


# ---- The index ----


# Every doc under docs/ is listed in docs/INDEX.md, as a code span.
def check_index(root):
    index_file = root / "docs" / "INDEX.md"
    index = index_file.read_text(encoding="utf-8") if index_file.exists() else ""
    problems = []
    for file in markdown_files(root):
        path = relative(root, file)
        if path.startswith("docs/") and path != "docs/INDEX.md" and f"`{path}`" not in index:
            problems.append(f"{path} is missing from docs/INDEX.md")
    return problems


# ---- Coverage ----


# The prefixes architecture files claim on their "Covers:" line, each with the doc claiming it.
def covering_docs(root):
    docs = {}
    for file in sorted((root / "docs" / "architecture").glob("*.md")):
        for line in file.read_text(encoding="utf-8").split("\n"):
            if line.startswith("Covers:"):
                docs.update((prefix, relative(root, file)) for prefix in backticked(line))
                break
    return docs


# The prefixes architecture files claim on their "Covers:" line.
def covered_prefixes(root):
    return tuple(covering_docs(root))


# Every code file in src/, tests/ and tools/ is claimed by an architecture file's Covers: line, so each has one
# place that says how it works.
def check_coverage(root):
    prefixes = covered_prefixes(root)
    problems = []
    for folder in COVERED_FOLDERS:
        for file in sorted((root / folder).rglob("*")):
            path = relative(root, file)
            if file.is_file() and path.endswith(CODE_EXTENSIONS) and not path.startswith(prefixes):
                problems.append(f"{path} is on no docs/architecture file's Covers: line")
    return problems


# ---- Layers ----


# Each src/ folder's layer, from the table in docs/LAYOUT.md: rows like "| 0 | `lib/` | Basics |".
def layout_layers(root):
    layout = root / "docs" / "LAYOUT.md"
    if not layout.exists():
        return {}
    layers = {}
    for line in layout.read_text(encoding="utf-8").split("\n"):
        row = re.match(r"\|\s*(\d+)\s*\|\s*`([^`/]+)/`\s*\|", line)
        if row is not None:
            layers[row.group(2)] = int(row.group(1))
    return layers


# Why an include breaks the layers (CLAUDE.md rule 7), or None when it keeps them.
def include_problem(target, folder, layers):
    if "/" not in target or target.startswith("."):
        return "includes are written from the src root with their folder, never ../"
    target_folder = target.split("/")[0]
    if target_folder == folder:
        return None
    if target_folder not in layers:
        return f"its folder {target_folder}/ is not in docs/LAYOUT.md"
    if layers[target_folder] >= layers[folder]:
        return f"layer {layers[target_folder]} from layer {layers[folder]}: only lower layers may be included"
    return None


# Each C and assembly file in src/, sorted: (the file, its repo path, its src/ folder).
def src_code_files(root):
    for file in sorted((root / "src").rglob("*")):
        if file.is_file() and file.suffix in (".h", ".c", ".S"):
            yield file, relative(root, file), file.relative_to(root / "src").parts[0]


# Each #include of a file: (its line number, the opening quote or bracket, the included name).
def includes_of(file):
    for number, line in enumerate(file.read_text(encoding="utf-8").split("\n"), start=1):
        include = re.match(r'\s*#\s*include\s*([<"])([^>"]+)[>"]', line)
        if include is not None:
            yield number, include.group(1), include.group(2)


# Every quoted #include in src/ comes from the file's own folder or a folder of a lower layer.
def check_layers(root):
    layers = layout_layers(root)
    problems = []
    for file, path, folder in src_code_files(root):
        if folder not in layers:
            problems.append(f"{path}: its folder src/{folder}/ is not in docs/LAYOUT.md")
            continue
        for number, opening, target in includes_of(file):
            reason = include_problem(target, folder, layers) if opening == '"' else None
            if reason is not None:
                problems.append(f"{path}:{number}: includes `{target}`: {reason}")
    return problems


# The src/ folder that alone may include this header, or None when any may.
def vendored_owner(target):
    for folder, header in VENDORED_HEADERS.items():
        if header.match(target.lower()) is not None:
            return folder
    return None


# Limine's header only in boot/ and uACPI's only in acpi/, in either kind of include, so each sits behind our own
# small interface and can be replaced.
def check_vendored_headers(root):
    problems = []
    for file, path, folder in src_code_files(root):
        for number, _, target in includes_of(file):
            owner = vendored_owner(target)
            if owner is not None and owner != folder:
                problems.append(f"{path}:{number}: includes `{target}`: only src/{owner}/ may")
    return problems


# ---- Repeated text ----


# A doc's prose as lowercase words: letters and digits, everything else a separator.
def doc_words(text):
    words = []
    for _, line in prose_lines(text):
        words.extend(re.findall(r"[a-z0-9]+", line.lower()))
    return words


# The same fact written in two places, found by shingling (Broder 1997, how search engines spot copied pages): every
# run of twelve words is looked up in a dictionary keyed by the run (Python hashes it), so the cost grows with the
# words read, not with pairs of docs. Reported once per pair of docs, with the first run they share.
def check_repeats(root):
    first_doc_of_run = {}
    pairs_reported = set()
    problems = []
    for file in markdown_files(root):
        path = relative(root, file)
        if not is_current_doc(path):
            continue
        words = doc_words(file.read_text(encoding="utf-8"))
        for first in range(len(words) - REPEATED_RUN_WORDS + 1):
            run = tuple(words[first:first + REPEATED_RUN_WORDS])
            seen = first_doc_of_run.setdefault(run, path)
            if seen == path or (seen, path) in pairs_reported:
                continue
            pairs_reported.add((seen, path))
            problems.append(f'{seen} and {path} repeat "{" ".join(run)}": keep it in one, link to it from the other')
    return problems


def all_problems(root):
    return (check_budgets(root) + check_rule_lines(root) + check_roadmap_steps(root) + check_status(root)
            + check_make_targets(root) + check_links(root) + check_done_phases(root) + check_paths(root)
            + check_index(root) + check_coverage(root) + check_layers(root) + check_vendored_headers(root)
            + check_repeats(root))


# ---- The docs report (warnings, never a failure) ----


# A line without its `code` spans: a path or command may hold digits that are not dates or timings.
def without_code(line):
    return re.sub(r"`[^`]*`", "", line)


# Every name in the code, its build files and its tools, in lowercase: the names a doc may put in backticks.
def code_identifiers(root):
    files = [root / name for name in ROOT_CODE_FILES if (root / name).exists()] + code_files(root)
    names = set()
    for file in files:
        names.add(file.stem.lower())
        text = file.read_text(encoding="utf-8", errors="replace")
        names.update(name.lower() for name in re.findall(r"[A-Za-z0-9_]+", text))
    return names


# Whether the code has a name, in any case, whole or as underscore-separated parts of a longer one (`RUN_WORDS` in
# REPEATED_RUN_WORDS).
def code_has(identifiers, name):
    wanted = name.lower()
    if wanted in identifiers:
        return True
    pattern = re.compile(rf"(^|_){re.escape(wanted)}(_|$)")
    return any(pattern.search(identifier) for identifier in identifiers)


# The parts of a backticked span that name code: `Type`, `function()`, `Type::member`. Only spans that look like code
# (a capital past the first letter, an underscore, :: or a call) count, so plain words (`make`, `quit`) are not names.
def code_names(span):
    # Hex numbers in capitals (bytes like `BF` and `ED`) are values, not names.
    if re.fullmatch(r"[0-9A-F]+", span):
        return []
    looks_like_code = "(" in span or "::" in span
    parts = span.split("(")[0].split("::")
    for part in parts:
        if not re.fullmatch(r"[A-Za-z][A-Za-z0-9_]*", part):
            return []
        if "_" in part or any(character.isupper() for character in part[1:]):
            looks_like_code = True
    return parts if looks_like_code else []


# What the docs-review skill reads at the end of a phase: dates and measurements that belong in the build log or the
# roadmap, and backticked names the code no longer has. Warnings, not failures: a budget ("16 ms a frame") is a
# measurement-shaped fact that belongs where it is, and a rule may name what a later branch builds.
def docs_warnings(root):
    identifiers = code_identifiers(root)
    warnings = []
    for file in markdown_files(root):
        path = relative(root, file)
        if not is_current_doc(path):
            continue
        spans_warned = set()
        for number, line in prose_lines(file.read_text(encoding="utf-8")):
            where = f"{path}:{number}"
            prose = without_code(line)
            date = DATE.search(prose)
            if date is not None:
                warnings.append(f'{where} has a date ("{date.group()}"): history goes in the build log')
            measurement = MEASUREMENT.search(prose)
            if measurement is not None:
                warnings.append(f'{where} has a measurement ("{measurement.group()}"): if it was measured, '
                                f"not a budget, it goes in the build log")
            # Once per span in a doc, however many of its parts are missing (a type and its member both planned).
            for span in backticked(line):
                if span in spans_warned:
                    continue
                if any(not code_has(identifiers, name) for name in code_names(span)):
                    spans_warned.add(span)
                    warnings.append(f"{where} names `{span}`, which the code no longer has")
    return warnings


# tools/docs_check.py [--report]: the check fails on any problem; --report prints the warnings and never fails.
def main(arguments, root):
    if "--report" in arguments:
        warnings = docs_warnings(root)
        for warning in warnings:
            print(warning)
        print(f"{len(warnings)} docs warnings")
        return 0
    problems = all_problems(root)
    for problem in problems:
        print(f"docs: {problem}")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:], Path.cwd()))
