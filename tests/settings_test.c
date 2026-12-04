#include "lib/errno.h"
#include "lib/format.h"
#include "settings/settings.h"
#include "test.h"

#include <string.h>

// Settings applied from a command line as Linux applies its own (kernel/params.c parse_args, init/main.c
// unknown_bootoption and print_unknown_bootoptions; docs/research/SETTINGS.md).

static bool flag;
static int number;
static uint64_t size;
static int colour;
static char text[8];
static int level;

static const char *const COLOURS[] = {"red", "green", "blue"};

static const struct Setting FIRST[] = {
    {.name = "flag", .type = SETTING_BOOL, .variable = &flag},
    {.name = "number", .type = SETTING_INTEGER, .variable = &number, .minimum = -5, .maximum = 100},
    {.name = "part.size", .type = SETTING_SIZE, .variable = &size, .maximum = 1 << 20},
    {.name = "colour", .type = SETTING_CHOICE, .variable = &colour, .choices = COLOURS, .choiceCount = 3},
    {.name = "some_text", .type = SETTING_STRING, .variable = text, .size = sizeof(text)},
};

// What the handler saw, each value after a space, "-" for none.
static char words[64];

static int takeWord(void *variable, const char *value, size_t length) {
    char *seen = variable;
    if (value != nullptr && length == 3 && strncmp(value, "bad", 3) == 0) {
        return -EINVAL;
    }
    size_t at = strlen(seen);
    formatText(seen + at, sizeof(words) - at, " %.*s", value != nullptr ? (int)length : 1,
               value != nullptr ? value : "-");
    return 0;
}

static const struct Setting SECOND[] = {
    {.name = "quiet", .type = SETTING_PRESET, .variable = &level, .preset = 4},
    {.name = "debug", .type = SETTING_PRESET, .variable = &level, .preset = 10},
    {.name = "words", .type = SETTING_HANDLER, .variable = words, .handler = takeWord},
};

static const struct SettingsTable TABLES[] = {SETTINGS_TABLE(FIRST), SETTINGS_TABLE(SECOND)};

// What was reported, a line each, "E " before an error and "N " before a notice.
static char lines[8][256];
static size_t lineCount;

static void collect(const char *kind, const char *format, va_list arguments) {
    if (lineCount == sizeof(lines) / sizeof(lines[0])) {
        return;
    }
    size_t length = formatText(lines[lineCount], sizeof(lines[0]), "%s", kind);
    formatTextList(lines[lineCount] + length, sizeof(lines[0]) - length, format, arguments);
    lineCount++;
}

static void collectError(void *context, const char *format, va_list arguments) {
    (void)context;
    collect("E ", format, arguments);
}

static void collectNotice(void *context, const char *format, va_list arguments) {
    (void)context;
    collect("N ", format, arguments);
}

static const struct SettingsReport REPORT = {.error = collectError, .notice = collectNotice};
static struct SettingsUnknown unknown;

// The defaults, then the line applied; what it returned.
static int apply(const char *line) {
    flag = false;
    number = 7;
    size = 0;
    colour = 0;
    strcpy(text, "none");
    level = 7;
    words[0] = '\0';
    lineCount = 0;
    return settingsApply(line, TABLES, sizeof(TABLES) / sizeof(TABLES[0]), &REPORT, &unknown);
}

// parse_args's words for a value it refuses: "Booting kernel: `<value>' invalid for parameter `<name>'".
static const char *invalid(const char *value, const char *name) {
    static char line[256];
    formatText(line, sizeof(line), "E Booting kernel: `%s' invalid for parameter `%s'", value, name);
    return line;
}

static const char NOTICE_START[] = "N Unknown kernel command line parameters \"";
static const char NOTICE_END[] = "\", will be passed to user space.";

// The list a notice line names, or "not a notice".
static const char *noticeList(const char *line) {
    static char list[256];
    size_t length = strlen(line);
    size_t start = strlen(NOTICE_START);
    size_t end = strlen(NOTICE_END);
    if (length < start + end || strncmp(line, NOTICE_START, start) != 0 || strcmp(line + length - end, NOTICE_END)) {
        return "not a notice";
    }
    memcpy(list, line + start, length - start - end);
    list[length - start - end] = '\0';
    return list;
}

TEST(eachTypeTakesItsValue) {
    CHECK_EQUAL(apply("flag number=-5 part.size=4K colour=blue some_text=hello quiet"), 0);
    CHECK_EQUAL(flag, true);
    CHECK_EQUAL(number, -5);
    CHECK_EQUAL(size, 4096u);
    CHECK_EQUAL(colour, 2);
    CHECK_EQUAL(text, "hello");
    CHECK_EQUAL(level, 4);
    CHECK_EQUAL(lineCount, 0u);
}

// param_set_bool: no '=' means set; otherwise kstrtobool's rules.
TEST(aBareBooleanIsTrue) {
    apply("flag");
    CHECK_EQUAL(flag, true);
    apply("flag=yes flag=off");
    CHECK_EQUAL(flag, false);
}

// Each set overwrites: the last one wins; names match with dashes as underscores. A preset ignores its value, as
// Linux's quiet and debug do.
TEST(theLastValueWins) {
    apply("number=1 number=2 colour=red colour=green");
    CHECK_EQUAL(number, 2);
    CHECK_EQUAL(colour, 1);
    apply("quiet debug=whatever");
    CHECK_EQUAL(level, 10);
    apply("some-text=dash");
    CHECK_EQUAL(text, "dash");
}

// A handler sees every word of its name, in order, without a value too, as Linux's __setup functions (mce=): nothing
// is overwritten unless it does so; a value it refuses is reported as any refused value.
TEST(aHandlerSeesEachWord) {
    CHECK_EQUAL(apply("words=a words words=b words=bad words="), 0);
    CHECK_EQUAL(words, " a - b ");
    REQUIRE_EQUAL(lineCount, 1u);
    CHECK_EQUAL(lines[0], invalid("bad", "words"));
}

// A string up to its room less the end byte; quotes keep its spaces.
TEST(aStringIsCopiedWhole) {
    apply("some_text=\"a b c\"");
    CHECK_EQUAL(text, "a b c");
    apply("some_text=1234567");
    CHECK_EQUAL(text, "1234567");
    apply("some_text=");
    CHECK_EQUAL(text, "");
}

// A refused value is an error, the default kept, the boot going on; a missing one is an empty one.
TEST(aBadValueIsAnErrorAndTheDefaultStays) {
    CHECK_EQUAL(apply("number=abc flag=maybe colour=pink part.size=1MB number flag="), 0);
    REQUIRE_EQUAL(lineCount, 6u);
    CHECK_EQUAL(lines[0], invalid("abc", "number"));
    CHECK_EQUAL(lines[1], invalid("maybe", "flag"));
    CHECK_EQUAL(lines[2], invalid("pink", "colour"));
    CHECK_EQUAL(lines[3], invalid("1MB", "part.size"));
    CHECK_EQUAL(lines[4], invalid("", "number"));
    CHECK_EQUAL(lines[5], invalid("", "flag"));
    CHECK_EQUAL(number, 7);
    CHECK_EQUAL(flag, false);
    CHECK_EQUAL(colour, 0);
    CHECK_EQUAL(size, 0u);
}

// Outside its range a value is invalid too, as kstrtoint's -ERANGE is; a string past its room is "too large".
TEST(aValueOutsideItsRangeIsRefused) {
    apply("number=101 number=-6 part.size=2M some_text=12345678");
    REQUIRE_EQUAL(lineCount, 4u);
    CHECK_EQUAL(lines[0], invalid("101", "number"));
    CHECK_EQUAL(lines[1], invalid("-6", "number"));
    CHECK_EQUAL(lines[2], invalid("2M", "part.size"));
    CHECK_EQUAL(lines[3], "E Booting kernel: `12345678' too large for parameter `some_text'");
    CHECK_EQUAL(number, 7);
    CHECK_EQUAL(text, "none");
    apply("number=100 part.size=1M");
    CHECK_EQUAL(number, 100);
    CHECK_EQUAL(size, 1u << 20);
}

// Unknown words are init's: without '=' its arguments, with one its environment; listed once, the arguments first,
// as print_unknown_bootoptions does.
TEST(unknownWordsGoToInit) {
    CHECK_EQUAL(apply("single flag x=1 \"two words\" y=\"a b\" emergency"), 0);
    REQUIRE_EQUAL(lineCount, 1u);
    CHECK_EQUAL(noticeList(lines[0]), "single two words emergency x=1 y=a b");
    CHECK_EQUAL(unknown.argumentCount, 3u);
    CHECK_EQUAL(unknown.environmentCount, 2u);
    CHECK(unknown.afterDashes == nullptr);
}

// A repeated name in the environment keeps its first place with the new value; arguments repeat.
TEST(aRepeatedEnvironmentNameIsReplaced) {
    apply("x=1 a y=2 x=3 a");
    REQUIRE_EQUAL(lineCount, 1u);
    CHECK_EQUAL(noticeList(lines[0]), "a a x=3 y=2");
}

// Not init's: a name with a dot (a module's, for its loader), and the boot loaders' "BOOT_IMAGE=..." and "kexec...".
TEST(modulesAndBootLoadersWordsAreDropped) {
    CHECK_EQUAL(apply("nvidia.NVreg_X=1 usbcore.y BOOT_IMAGE=/vmlinuz kexec kexec_jump=1 BOOT_IMAGE"), 0);
    REQUIRE_EQUAL(lineCount, 1u);
    CHECK_EQUAL(noticeList(lines[0]), "BOOT_IMAGE");
    CHECK_EQUAL(unknown.environmentCount, 0u);
}

// What follows "--" is init's, not read here.
TEST(wordsAfterTwoDashesAreLeftForInit) {
    apply("flag -- number=3 x");
    CHECK_EQUAL(flag, true);
    CHECK_EQUAL(number, 7);
    CHECK_EQUAL(unknown.afterDashes, "number=3 x");
    CHECK_EQUAL(lineCount, 0u);
}

// MAX_INIT_ARGS (32) arguments besides init's name; MAX_INIT_ENVS (32) less HOME and TERM, 31. Past either, Linux
// panics ("Too many boot %s vars at `%s'"): -E2BIG names the kind and the word, later unknown words are dropped
// and nothing is listed; settings still apply.
TEST(pastInitsLimitsTheBootStops) {
    char line[1024] = "";
    for (int index = 0; index < 32; index++) {
        formatText(line + strlen(line), sizeof(line) - strlen(line), "a%d ", index);
    }
    CHECK_EQUAL(apply(line), 0);
    CHECK_EQUAL(unknown.argumentCount, 32u);
    strcat(line, "extra laterword flag");
    CHECK_EQUAL(apply(line), -E2BIG);
    CHECK_EQUAL(unknown.tooManyKind, "init");
    CHECK_EQUAL(unknown.tooMany.nameLength, 5u);
    CHECK_EQUAL(unknown.argumentCount, 32u);
    CHECK_EQUAL(flag, true);
    CHECK_EQUAL(lineCount, 0u);
    line[0] = '\0';
    for (int index = 0; index < 32; index++) {
        formatText(line + strlen(line), sizeof(line) - strlen(line), "e%d=1 ", index);
    }
    CHECK_EQUAL(apply(line), -E2BIG);
    CHECK_EQUAL(unknown.tooManyKind, "env");
    CHECK_EQUAL(unknown.environmentCount, 31u);
}

static const struct Setting TWICE[] = {
    {.name = "flag", .type = SETTING_BOOL, .variable = &flag},
    {.name = "flag", .type = SETTING_BOOL, .variable = &flag},
};
static const struct Setting NUMBER_AGAIN[] = {
    {.name = "number", .type = SETTING_INTEGER, .variable = &number, .minimum = 0, .maximum = 1},
};
static const struct Setting DASHED[] = {
    {.name = "a-b", .type = SETTING_BOOL, .variable = &flag},
    {.name = "a_b", .type = SETTING_BOOL, .variable = &flag},
};

// One named place each: a name in two tables, or twice in one (dashes as underscores), is a mistake.
TEST(eachNameHasOnePlace) {
    CHECK_EQUAL(settingsCheckTables(TABLES, 2), 0);
    const struct SettingsTable both[] = {SETTINGS_TABLE(FIRST), SETTINGS_TABLE(NUMBER_AGAIN)};
    CHECK_EQUAL(settingsCheckTables(both, 2), -EINVAL);
    const struct SettingsTable twice[] = {SETTINGS_TABLE(TWICE)};
    CHECK_EQUAL(settingsCheckTables(twice, 1), -EINVAL);
    const struct SettingsTable dashed[] = {SETTINGS_TABLE(DASHED)};
    CHECK_EQUAL(settingsCheckTables(dashed, 1), -EINVAL);
}

// A setting's value as text, for the serial command `settings`: a boolean as Linux's param_get_bool ("Y", "N"), a
// choice by its name. A preset or a handler holds no value of its own.
TEST(aSettingsValueIsFormattedByItsType) {
    char value[16];
    flag = true;
    CHECK_EQUAL(settingsFormat(&FIRST[0], value, sizeof(value)), 0);
    CHECK_EQUAL(value, "Y");
    flag = false;
    settingsFormat(&FIRST[0], value, sizeof(value));
    CHECK_EQUAL(value, "N");
    number = -5;
    settingsFormat(&FIRST[1], value, sizeof(value));
    CHECK_EQUAL(value, "-5");
    size = 1 << 20;
    settingsFormat(&FIRST[2], value, sizeof(value));
    CHECK_EQUAL(value, "1048576");
    colour = 2;
    settingsFormat(&FIRST[3], value, sizeof(value));
    CHECK_EQUAL(value, "blue");
    strcpy(text, "cat");
    settingsFormat(&FIRST[4], value, sizeof(value));
    CHECK_EQUAL(value, "cat");
    CHECK_EQUAL(settingsFormat(&SECOND[0], value, sizeof(value)), -EOPNOTSUPP);
    CHECK_EQUAL(settingsFormat(&SECOND[2], value, sizeof(value)), -EOPNOTSUPP);
}

// A text too long for the room is cut, still ended.
TEST(aFormattedValueFitsItsRoom) {
    char value[3];
    strcpy(text, "kitten");
    CHECK_EQUAL(settingsFormat(&FIRST[4], value, sizeof(value)), 0);
    CHECK_EQUAL(value, "ki");
}
