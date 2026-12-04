// Kernel settings, each declared once in its system's table and set from the command line as Linux sets its own
// (kernel/params.c parse_args, init/main.c unknown_bootoption; docs/architecture/settings.md). Below every system
// that declares settings, so problems go out through the caller's report, not the log.
#pragma once

#include "lib/command_line.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

enum SettingType : uint8_t {
    SETTING_BOOL,    // bool; a bare name is true, as Linux's param_set_bool
    SETTING_INTEGER, // int, from minimum to maximum
    SETTING_SIZE,    // uint64_t, a size with K, M, G...; up to maximum
    SETTING_CHOICE,  // int, the index of the value among choices
    SETTING_STRING,  // char[size], copied
    SETTING_PRESET,  // int, set to preset whatever the value, as Linux's quiet and debug
    SETTING_HANDLER, // handler's, called for each word of the name, as Linux's __setup functions (mce=)
};

struct Setting {
    const char *name;
    enum SettingType type;
    void *variable;
    int64_t minimum;
    int64_t maximum;
    int preset;
    const char *const *choices;
    size_t choiceCount;
    size_t size;
    // A handler's word: value nullptr when it has none; 0, or a negative error code to report it refused.
    int (*handler)(void *variable, const char *value, size_t length);
};

struct SettingsTable {
    const struct Setting *settings;
    size_t count;
};

#define SETTINGS_TABLE(array) {.settings = (array), .count = sizeof(array) / sizeof((array)[0])}

// From Linux's MAX_INIT_ARGS and MAX_INIT_ENVS (CONFIG_INIT_ENV_ARG_LIMIT, 32): its argv_init holds init's name and
// 32 more before the next one panics; its envp_init "HOME=/", "TERM=linux" and 31 more.
static constexpr size_t SETTINGS_INIT_ARGUMENTS_MAX = 32;
static constexpr size_t SETTINGS_INIT_ENVIRONMENT_MAX = 31;

// Where problems go, each a printf format and its arguments: errors are Linux's pr_err, the unknown words' notice its
// pr_notice.
struct SettingsReport {
    void (*error)(void *context, const char *format, va_list arguments);
    void (*notice)(void *context, const char *format, va_list arguments);
    void *context;
};

// The words no setting took, init's once there is one: without '=' its arguments, with one its environment, a
// repeated name keeping its first place; then what follows "--" (nullptr without one). Past either limit, tooMany is
// the word and tooManyKind Linux's "init" or "env".
struct SettingsUnknown {
    struct CommandLineWord arguments[SETTINGS_INIT_ARGUMENTS_MAX];
    size_t argumentCount;
    struct CommandLineWord environment[SETTINGS_INIT_ENVIRONMENT_MAX];
    size_t environmentCount;
    const char *afterDashes;
    struct CommandLineWord tooMany;
    const char *tooManyKind;
};

// Sets each table's settings from line, the last of a name winning; a refused value is reported and leaves the
// default; unknown words are kept in unknown and listed in one notice. 0, or -E2BIG past init's limits, where Linux
// panics ("Too many boot %s vars at `%s'"); the settings are applied either way.
int settingsApply(const char *line, const struct SettingsTable *tables, size_t tableCount,
                  const struct SettingsReport *report, struct SettingsUnknown *unknown);

// -EINVAL when a name is declared twice, dashes counting as underscores: each setting has one named place.
int settingsCheckTables(const struct SettingsTable *tables, size_t tableCount);

// The setting's value as text in size bytes, cut to fit: a boolean "Y" or "N" as Linux's param_get_bool, a number in
// decimal, a size in bytes, a choice by its name. 0, or -EOPNOTSUPP for a preset or a handler, which hold no value of
// their own.
int settingsFormat(const struct Setting *setting, char *text, size_t size);
