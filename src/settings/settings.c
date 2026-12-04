#include "settings/settings.h"

#include "lib/errno.h"
#include "lib/format.h"
#include "lib/value.h"

// Linux's parse_args names its pass so (init/main.c, start_kernel).
static const char DOING[] = "Booting kernel";

static void reportError(const struct SettingsReport *report, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    report->error(report->context, format, arguments);
    va_end(arguments);
}

static void reportNotice(const struct SettingsReport *report, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    report->notice(report->context, format, arguments);
    va_end(arguments);
}

static const struct Setting *find(const struct SettingsTable *tables, size_t tableCount,
                                  const struct CommandLineWord *word) {
    for (size_t table = 0; table < tableCount; table++) {
        for (size_t index = 0; index < tables[table].count; index++) {
            if (commandLineNameIs(word, tables[table].settings[index].name)) {
                return &tables[table].settings[index];
            }
        }
    }
    return nullptr;
}

static bool sameText(const char *text, size_t length, const char *other) {
    size_t index = 0;
    while (index < length && other[index] != '\0' && text[index] == other[index]) {
        index++;
    }
    return index == length && other[index] == '\0';
}

static int setChoice(const struct Setting *setting, const char *value, size_t length) {
    for (size_t index = 0; index < setting->choiceCount; index++) {
        if (sameText(value, length, setting->choices[index])) {
            *(int *)setting->variable = (int)index;
            return 0;
        }
    }
    return -EINVAL;
}

static int setString(const struct Setting *setting, const char *value, size_t length) {
    if (length >= setting->size) {
        return -ENOSPC;
    }
    char *text = setting->variable;
    for (size_t index = 0; index < length; index++) {
        text[index] = value[index];
    }
    text[length] = '\0';
    return 0;
}

static int setInteger(const struct Setting *setting, const char *value, size_t length) {
    int64_t number;
    int error = valueParseSigned(value, length, &number);
    if (error != 0) {
        return error;
    }
    if (number < setting->minimum || number > setting->maximum) {
        return -ERANGE;
    }
    *(int *)setting->variable = (int)number;
    return 0;
}

static int setSize(const struct Setting *setting, const char *value, size_t length) {
    uint64_t size;
    int error = valueParseSize(value, length, &size);
    if (error != 0) {
        return error;
    }
    if (size > (uint64_t)setting->maximum) {
        return -ERANGE;
    }
    *(uint64_t *)setting->variable = size;
    return 0;
}

// The setting from the word's value; an error leaves it as it was. Only a boolean, a preset or a handler takes no
// value.
static int set(const struct Setting *setting, const struct CommandLineWord *word) {
    if (setting->type == SETTING_HANDLER) {
        return setting->handler(setting->variable, word->value, word->valueLength);
    }
    if (setting->type == SETTING_PRESET) {
        *(int *)setting->variable = setting->preset;
        return 0;
    }
    if (setting->type == SETTING_BOOL && word->value == nullptr) {
        *(bool *)setting->variable = true;
        return 0;
    }
    if (word->value == nullptr) {
        return -EINVAL;
    }
    switch (setting->type) {
    case SETTING_BOOL:
        return valueParseBool(word->value, word->valueLength, setting->variable);
    case SETTING_INTEGER:
        return setInteger(setting, word->value, word->valueLength);
    case SETTING_SIZE:
        return setSize(setting, word->value, word->valueLength);
    case SETTING_CHOICE:
        return setChoice(setting, word->value, word->valueLength);
    case SETTING_STRING:
        return setString(setting, word->value, word->valueLength);
    default:
        return -EINVAL;
    }
}

// parse_args's words, the value as written (empty when there is none).
static void reportRefused(const struct SettingsReport *report, const struct CommandLineWord *word, int error) {
    int valueLength = (int)word->valueLength;
    const char *value = word->value != nullptr ? word->value : "";
    int nameLength = (int)word->nameLength;
    if (error == -ENOSPC) {
        reportError(report, "%s: `%.*s' too large for parameter `%.*s'", DOING, valueLength, value, nameLength,
                    word->name);
        return;
    }
    reportError(report, "%s: `%.*s' invalid for parameter `%.*s'", DOING, valueLength, value, nameLength, word->name);
}

static bool startsWith(const struct CommandLineWord *word, const char *start) {
    size_t index = 0;
    while (start[index] != '\0' && index < word->nameLength && word->name[index] == start[index]) {
        index++;
    }
    return start[index] == '\0';
}

static bool hasDot(const struct CommandLineWord *word) {
    for (size_t index = 0; index < word->nameLength; index++) {
        if (word->name[index] == '.') {
            return true;
        }
    }
    return false;
}

// Linux's unknown_bootoption: not init's are the boot loaders' words ("BOOT_IMAGE=..." from LILO and GRUB, "kexec"
// from kexec-tools) and a name with a dot (a module's, left for its loader).
static bool isInits(const struct CommandLineWord *word) {
    bool bootImage = sameText(word->name, word->nameLength, "BOOT_IMAGE") && word->value != nullptr;
    return !bootImage && !startsWith(word, "kexec") && !hasDot(word);
}

// Byte for byte, as Linux's strncmp: no dashes as underscores here.
static bool sameName(const struct CommandLineWord *a, const struct CommandLineWord *b) {
    if (a->nameLength != b->nameLength) {
        return false;
    }
    for (size_t index = 0; index < a->nameLength; index++) {
        if (a->name[index] != b->name[index]) {
            return false;
        }
    }
    return true;
}

static void tooMany(struct SettingsUnknown *unknown, const struct CommandLineWord *word, const char *kind) {
    unknown->tooMany = *word;
    unknown->tooManyKind = kind;
}

// Kept for init as Linux keeps them: a repeated environment name takes its first place, by its exact name; past a
// limit the word is noted and later ones dropped.
static void keepForInit(struct SettingsUnknown *unknown, const struct CommandLineWord *word) {
    if (!isInits(word) || unknown->tooManyKind != nullptr) {
        return;
    }
    if (word->value == nullptr) {
        if (unknown->argumentCount == SETTINGS_INIT_ARGUMENTS_MAX) {
            tooMany(unknown, word, "init");
            return;
        }
        unknown->arguments[unknown->argumentCount++] = *word;
        return;
    }
    for (size_t index = 0; index < unknown->environmentCount; index++) {
        if (sameName(&unknown->environment[index], word)) {
            unknown->environment[index] = *word;
            return;
        }
    }
    if (unknown->environmentCount == SETTINGS_INIT_ENVIRONMENT_MAX) {
        tooMany(unknown, word, "env");
        return;
    }
    unknown->environment[unknown->environmentCount++] = *word;
}

static size_t append(char *buffer, size_t length, const char *text, size_t textLength) {
    for (size_t index = 0; index < textLength && length + 1 < COMMAND_LINE_SIZE; index++) {
        buffer[length++] = text[index];
    }
    return length;
}

// print_unknown_bootoptions: the arguments, then the environment as "name=value", a space between; none when past a
// limit. Static, as the line's own size: every word comes from it, quotes taken off.
static void reportUnknown(const struct SettingsReport *report, const struct SettingsUnknown *unknown) {
    static char list[COMMAND_LINE_SIZE];
    if (unknown->tooManyKind != nullptr || unknown->argumentCount + unknown->environmentCount == 0) {
        return;
    }
    size_t length = 0;
    for (size_t index = 0; index < unknown->argumentCount; index++) {
        length = append(list, length, " ", length == 0 ? 0 : 1);
        length = append(list, length, unknown->arguments[index].name, unknown->arguments[index].nameLength);
    }
    for (size_t index = 0; index < unknown->environmentCount; index++) {
        const struct CommandLineWord *word = &unknown->environment[index];
        length = append(list, length, " ", length == 0 ? 0 : 1);
        length = append(list, length, word->name, word->nameLength);
        length = append(list, length, "=", 1);
        length = append(list, length, word->value, word->valueLength);
    }
    list[length] = '\0';
    reportNotice(report, "Unknown kernel command line parameters \"%s\", will be passed to user space.", list);
}

int settingsApply(const char *line, const struct SettingsTable *tables, size_t tableCount,
                  const struct SettingsReport *report, struct SettingsUnknown *unknown) {
    // Field by field: the counts say which entries hold words, so clearing the whole struct (2 KB) would be wasted.
    unknown->argumentCount = 0;
    unknown->environmentCount = 0;
    unknown->afterDashes = nullptr;
    unknown->tooMany = (struct CommandLineWord){};
    unknown->tooManyKind = nullptr;
    const char *at = line;
    struct CommandLineWord word;
    while (commandLineNext(&at, &word)) {
        const struct Setting *setting = find(tables, tableCount, &word);
        if (setting == nullptr) {
            keepForInit(unknown, &word);
            continue;
        }
        int error = set(setting, &word);
        if (error != 0) {
            reportRefused(report, &word, error);
        }
    }
    unknown->afterDashes = word.name != nullptr ? at : nullptr;
    reportUnknown(report, unknown);
    return unknown->tooManyKind != nullptr ? -E2BIG : 0;
}

int settingsCheckTables(const struct SettingsTable *tables, size_t tableCount) {
    for (size_t table = 0; table < tableCount; table++) {
        for (size_t index = 0; index < tables[table].count; index++) {
            const char *name = tables[table].settings[index].name;
            size_t length = 0;
            while (name[length] != '\0') {
                length++;
            }
            struct CommandLineWord word = {.name = name, .nameLength = length};
            if (find(tables, tableCount, &word) != &tables[table].settings[index]) {
                return -EINVAL;
            }
        }
    }
    return 0;
}

int settingsFormat(const struct Setting *setting, char *text, size_t size) {
    switch (setting->type) {
    case SETTING_BOOL:
        formatText(text, size, "%s", *(const bool *)setting->variable ? "Y" : "N");
        return 0;
    case SETTING_INTEGER:
        formatText(text, size, "%d", *(const int *)setting->variable);
        return 0;
    case SETTING_SIZE:
        formatText(text, size, "%llu", (unsigned long long)*(const uint64_t *)setting->variable);
        return 0;
    case SETTING_CHOICE:
        formatText(text, size, "%s", setting->choices[*(const int *)setting->variable]);
        return 0;
    case SETTING_STRING:
        formatText(text, size, "%s", (const char *)setting->variable);
        return 0;
    default:
        return -EOPNOTSUPP;
    }
}
