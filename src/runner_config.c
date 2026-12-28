/*
 * runner_config.c — the Key = value settings reader.
 *
 * New config.conf files use plain assignments. The restricted parser is kept
 * only for legacy config.py files; neither format is executed as Python.
 *
 * The names it understands, whole:
 *
 *     Prompt = "Run:"                       a word on the screen
 *     Placeholder = "..."                   the line before anything is typed
 *     EmptyMessage = "..."                  the line when nothing matches
 *     FontFamily = "monospace"              the font the window is drawn in
 *     FontSize = 12
 *     Width = 520                           the window's size
 *     Rows = 8                              how many matches fit at once
 *     Position = "center"                   where it sits, "top" or "bottom"
 *     CaseSensitive = False                 whether a capital letter matters
 *     Fuzzy = True                          whether "xte" finds "xterm"
 *     CommandMode = "typed"                 "off" / "typed" / "always"
 *     ShowNoDisplay = False                 whether hidden entries are listed
 *     ShowHidden = False
 *     Background / Panel / PanelEdge / Field / Text / TextMuted / Accent
 *
 *     DesktopDir = "/opt/my-programs"
 *     TerminalProgram = "GnuChanTop"
 *     Program = "System Monitor|GnuChanTop|terminal"
 *
 * A name that is not one of these is not a mistake worth refusing the file
 * for: a settings file is written while it is being lived with, and a value the
 * launcher does not use is a value it does not use. That is different from a
 * statement that cannot be READ — an unclosed bracket, a missing quote —
 * which is refused, because a half-read file is a file nobody can trust.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "runner_config.h"

/* --- the launcher a machine with no settings file gets -------------------- */

void runner_config_defaults(RunnerConfig *config) {
    memset(config, 0, sizeof(*config));

    snprintf(config->prompt, sizeof(config->prompt), "›");
    snprintf(config->placeholder, sizeof(config->placeholder),
             "Search apps and commands...");
    snprintf(config->empty_message, sizeof(config->empty_message),
             "No matching applications");

    snprintf(config->font_family, sizeof(config->font_family),
             "Sans:pixelsize=14");
    config->font_size = 14;

    /* A comfortable default size: wide enough for names/descriptions and tall
       enough to scan results without dominating the screen. */
    config->width = 720;
    config->rows = 10;
    snprintf(config->position, sizeof(config->position), "center");

    /* Neutral fallback; apply_system_theme() applies GnuChanSettings ThemeColor. */
    snprintf(config->background, sizeof(config->background), "#101010");
    snprintf(config->panel, sizeof(config->panel), "#202020");
    snprintf(config->panel_edge, sizeof(config->panel_edge), "#666666");
    snprintf(config->field, sizeof(config->field), "#292929");
    snprintf(config->text, sizeof(config->text), "#f5f5f5");
    snprintf(config->text_muted, sizeof(config->text_muted), "#b8b8b8");
    snprintf(config->accent, sizeof(config->accent), "#c4c4c4");

    /* Forgiving by default. A capital letter is not something a person
       remembers about a program's name, and a launcher that missed a program
       for one would be a launcher nobody uses twice. */
    config->case_sensitive = 0;
    config->fuzzy = 1;

    /* A command line is offered when what was typed matches no program: that
       is the moment a person wants one, and offering it on every query would
       put a line that runs anything above the programs they meant. */
    config->command_mode = RUNNER_COMMAND_TYPED;

    config->desktop_dir_count = 0;
    config->terminal_program_count = 0;
    config->extra_program_count = 0;
    config->show_no_display = 0;
    config->show_hidden = 0;
    config->error[0] = '\0';
}

/* --- reading one call ----------------------------------------------------- */

/* If the call passed an argument called `name`, copy its text into out and
   return 1. Returns 0 when the call did not pass it, which is what lets a
   caller keep the value it already has.

   There is no fallback parameter, and that is deliberate: a caller that
   already has a value passes the same buffer it wants filled, and a helper
   that copied that buffer onto itself would be calling snprintf with its
   source and destination overlapping — which glibc answers by emptying the
   string. So the caller keeps what it has, and this only ever writes a value
   it read. */
static int argument_text(const RunnerStatement *statement, const char *name,
                         char *out, unsigned int size) {
    const RunnerValue *value = runner_argument(statement, name);
    if (!value) {
        return 0;
    }
    runner_value_text(value, out, size);
    return out[0] != '\0';
}

/* One program the script adds itself. It needs a name to be found by and a
   command to run; a call missing either is not a program and is skipped, which
   a launcher can do without refusing the whole file. */
static void read_add_program(RunnerConfig *config,
                             const RunnerStatement *statement) {
    if (config->extra_program_count >= RUNNER_MAX_EXTRA_PROGRAMS) {
        return;
    }

    /* Both spellings work: the named pair, and two positional ones —
       `add_program("Calculator", "galculator")` reads the way a person would
       write it. `terminal=True` opts a custom command into the terminal path. */
    char name[RUNNER_TEXT_LENGTH];
    char command[RUNNER_TEXT_LENGTH];
    int in_terminal = 0;
    name[0] = '\0';
    command[0] = '\0';

    const RunnerValue *first = runner_argument_first(statement);
    if (first) {
        runner_value_text(first, name, sizeof(name));
    }

    /* The second positional, which is the one after the first: the parser
       keeps them in order, so it is found by walking past the first. */
    int seen = 0;
    for (int i = 0; i < statement->arg_count; i++) {
        if (statement->args[i].name[0] != '\0') {
            continue;
        }
        if (seen == 1) {
            runner_value_text(&statement->args[i].value, command,
                              sizeof(command));
            break;
        }
        seen++;
    }

    /* A named argument wins over the positional one it would otherwise stand
       for, because it is the one that says which is which. */
    argument_text(statement, "name", name, sizeof(name));
    argument_text(statement, "command", command, sizeof(command));
    const RunnerValue *terminal = runner_argument(statement, "terminal");
    if (terminal) {
        in_terminal = runner_value_bool(terminal, 0);
    }

    if (name[0] == '\0' || command[0] == '\0') {
        return;
    }

    snprintf(config->extra_programs[config->extra_program_count].name,
             sizeof(config->extra_programs[0].name), "%s", name);
    snprintf(config->extra_programs[config->extra_program_count].command,
             sizeof(config->extra_programs[0].command), "%s", command);
    config->extra_programs[config->extra_program_count].in_terminal =
        in_terminal;
    config->extra_program_count++;
}

/* One directory the scan reads. The default is left in place when the script
   names none, so a machine that never mentions it reads where programs are
   installed. */
static void read_add_desktop_dir(RunnerConfig *config,
                                 const RunnerStatement *statement) {
    if (config->desktop_dir_count >= RUNNER_MAX_LIST_ITEMS) {
        return;
    }

    char path[RUNNER_TEXT_LENGTH];
    path[0] = '\0';

    const RunnerValue *first = runner_argument_first(statement);
    if (first) {
        runner_value_text(first, path, sizeof(path));
    }
    argument_text(statement, "path", path, sizeof(path));

    if (path[0] == '\0') {
        return;
    }

    snprintf(config->desktop_dirs[config->desktop_dir_count],
             sizeof(config->desktop_dirs[0]), "%s", path);
    config->desktop_dir_count++;
}

/* A directory named as a plain assignment — `DesktopDirs = ["/a", "/b"]` —
   read item by item. A list is the one assignment whose value is more than
   one thing, and the only one that needs its items walked. */
static void read_desktop_dirs_list(RunnerConfig *config,
                                   const RunnerValue *value) {
    if (!value || value->kind != RUNNER_VALUE_LIST) {
        return;
    }
    config->desktop_dir_count = 0;
    for (int i = 0; i < value->item_count; i++) {
        if (config->desktop_dir_count >= RUNNER_MAX_LIST_ITEMS) {
            return;
        }
        char path[RUNNER_TEXT_LENGTH];
        runner_value_text(&value->items[i], path, sizeof(path));
        if (path[0] == '\0') {
            continue;
        }
        snprintf(config->desktop_dirs[config->desktop_dir_count],
                 sizeof(config->desktop_dirs[0]), "%s", path);
        config->desktop_dir_count++;
    }
}

static void read_terminal_programs(RunnerConfig *config,
                                   const RunnerValue *value) {
    if (!value || value->kind != RUNNER_VALUE_LIST) {
        return;
    }
    config->terminal_program_count = 0;
    for (int i = 0; i < value->item_count &&
                    config->terminal_program_count <
                        RUNNER_MAX_TERMINAL_PROGRAMS; i++) {
        char name[RUNNER_TEXT_LENGTH];
        runner_value_text(&value->items[i], name, sizeof(name));
        if (!name[0]) {
            continue;
        }
        snprintf(config->terminal_programs[config->terminal_program_count],
                 sizeof(config->terminal_programs[0]), "%s", name);
        config->terminal_program_count++;
    }
}

static void add_desktop_dir(RunnerConfig *config, const char *path) {
    if (!path[0] || config->desktop_dir_count >= RUNNER_MAX_LIST_ITEMS) {
        return;
    }
    snprintf(config->desktop_dirs[config->desktop_dir_count],
             sizeof(config->desktop_dirs[0]), "%s", path);
    config->desktop_dir_count++;
}

static void add_terminal_program(RunnerConfig *config, const char *name) {
    if (!name[0] ||
        config->terminal_program_count >= RUNNER_MAX_TERMINAL_PROGRAMS) {
        return;
    }
    snprintf(config->terminal_programs[config->terminal_program_count],
             sizeof(config->terminal_programs[0]), "%s", name);
    config->terminal_program_count++;
}

static void add_program_line(RunnerConfig *config, const char *value) {
    if (config->extra_program_count >= RUNNER_MAX_EXTRA_PROGRAMS) {
        return;
    }
    const char *separator = strchr(value, '|');
    if (!separator || separator == value || separator[1] == '\0') {
        return;
    }
    size_t name_length = (size_t)(separator - value);
    if (name_length >= RUNNER_TEXT_LENGTH) {
        name_length = RUNNER_TEXT_LENGTH - 1;
    }
    int in_terminal = 0;
    const char *command_end = strchr(separator + 1, '|');
    size_t command_length = command_end
                                ? (size_t)(command_end - (separator + 1))
                                : strlen(separator + 1);
    if (command_end && strcmp(command_end + 1, "terminal") == 0) {
        in_terminal = 1;
    }
    if (command_length == 0) {
        return;
    }
    int index = config->extra_program_count++;
    snprintf(config->extra_programs[index].name,
             sizeof(config->extra_programs[index].name), "%.*s",
             (int)name_length, value);
    snprintf(config->extra_programs[index].command,
             sizeof(config->extra_programs[index].command), "%.*s",
             (int)command_length, separator + 1);
    config->extra_programs[index].in_terminal = in_terminal;
}

/* --- the walk ------------------------------------------------------------- */

/* One assignment. The target is compared whole: `Prompt` is the prompt, and
   anything else — a name a script kept for its own use, a word the launcher
   does not have — is left alone rather than reported. */
static void apply_assignment(RunnerConfig *config,
                             const RunnerStatement *statement) {
    const char *target = statement->target;
    char text[RUNNER_TEXT_LENGTH];
    text[0] = '\0';

    if (strcmp(target, "Prompt") == 0) {
        runner_value_text(&statement->value, text, sizeof(text));
        if (text[0]) snprintf(config->prompt, sizeof(config->prompt), "%s", text);
    } else if (strcmp(target, "Placeholder") == 0) {
        runner_value_text(&statement->value, text, sizeof(text));
        if (text[0]) snprintf(config->placeholder, sizeof(config->placeholder), "%s", text);
    } else if (strcmp(target, "EmptyMessage") == 0) {
        runner_value_text(&statement->value, text, sizeof(text));
        if (text[0]) snprintf(config->empty_message, sizeof(config->empty_message), "%s", text);
    } else if (strcmp(target, "FontFamily") == 0) {
        runner_value_text(&statement->value, text, sizeof(text));
        if (text[0]) snprintf(config->font_family, sizeof(config->font_family), "%s", text);
    } else if (strcmp(target, "FontSize") == 0) {
        config->font_size = runner_value_number(&statement->value, config->font_size);
    } else if (strcmp(target, "Width") == 0) {
        config->width = runner_value_number(&statement->value, config->width);
    } else if (strcmp(target, "Rows") == 0) {
        config->rows = runner_value_number(&statement->value, config->rows);
    } else if (strcmp(target, "Position") == 0) {
        runner_value_text(&statement->value, text, sizeof(text));
        if (text[0]) snprintf(config->position, sizeof(config->position), "%s", text);
    } else if (strcmp(target, "Background") == 0) {
        runner_value_text(&statement->value, text, sizeof(text));
        if (text[0]) snprintf(config->background, sizeof(config->background), "%s", text);
    } else if (strcmp(target, "Panel") == 0) {
        runner_value_text(&statement->value, text, sizeof(text));
        if (text[0]) snprintf(config->panel, sizeof(config->panel), "%s", text);
    } else if (strcmp(target, "PanelEdge") == 0) {
        runner_value_text(&statement->value, text, sizeof(text));
        if (text[0]) snprintf(config->panel_edge, sizeof(config->panel_edge), "%s", text);
    } else if (strcmp(target, "Field") == 0) {
        runner_value_text(&statement->value, text, sizeof(text));
        if (text[0]) snprintf(config->field, sizeof(config->field), "%s", text);
    } else if (strcmp(target, "Text") == 0) {
        runner_value_text(&statement->value, text, sizeof(text));
        if (text[0]) snprintf(config->text, sizeof(config->text), "%s", text);
    } else if (strcmp(target, "TextMuted") == 0) {
        runner_value_text(&statement->value, text, sizeof(text));
        if (text[0]) snprintf(config->text_muted, sizeof(config->text_muted), "%s", text);
    } else if (strcmp(target, "Accent") == 0) {
        runner_value_text(&statement->value, text, sizeof(text));
        if (text[0]) snprintf(config->accent, sizeof(config->accent), "%s", text);
    } else if (strcmp(target, "CaseSensitive") == 0) {
        config->case_sensitive = runner_value_bool(&statement->value,
                                                   config->case_sensitive);
    } else if (strcmp(target, "Fuzzy") == 0) {
        config->fuzzy = runner_value_bool(&statement->value, config->fuzzy);
    } else if (strcmp(target, "ShowNoDisplay") == 0) {
        config->show_no_display = runner_value_bool(&statement->value,
                                                    config->show_no_display);
    } else if (strcmp(target, "ShowHidden") == 0) {
        config->show_hidden = runner_value_bool(&statement->value,
                                                config->show_hidden);
    } else if (strcmp(target, "DesktopDirs") == 0) {
        read_desktop_dirs_list(config, &statement->value);
    } else if (strcmp(target, "TerminalPrograms") == 0) {
        read_terminal_programs(config, &statement->value);
    } else if (strcmp(target, "DesktopDir") == 0) {
        runner_value_text(&statement->value, text, sizeof(text));
        add_desktop_dir(config, text);
    } else if (strcmp(target, "TerminalProgram") == 0) {
        runner_value_text(&statement->value, text, sizeof(text));
        add_terminal_program(config, text);
    } else if (strcmp(target, "Program") == 0) {
        runner_value_text(&statement->value, text, sizeof(text));
        add_program_line(config, text);
    } else if (strcmp(target, "CommandMode") == 0) {
        runner_value_text(&statement->value, text, sizeof(text));
        if (strcmp(text, "always") == 0) {
            config->command_mode = RUNNER_COMMAND_ALWAYS;
        } else if (strcmp(text, "off") == 0) {
            config->command_mode = RUNNER_COMMAND_OFF;
        } else if (strcmp(text, "typed") == 0) {
            config->command_mode = RUNNER_COMMAND_TYPED;
        }
    }
    /* Anything else is a name this launcher does not have. It is left alone:
       a script is lived in, and not every name in it is meant for here. */
}

/* One call. Only the two the launcher offers are acted on; the rest are
   names the script used for its own arrangement. */
static void apply_call(RunnerConfig *config,
                       const RunnerStatement *statement) {
    const char *target = statement->target;

    if (strcmp(target, "GnuChanRunner.add_program") == 0 ||
        strcmp(target, "add_program") == 0) {
        read_add_program(config, statement);
    } else if (strcmp(target, "GnuChanRunner.add_desktop_dir") == 0 ||
               strcmp(target, "add_desktop_dir") == 0) {
        read_add_desktop_dir(config, statement);
    }
}

/* --- the public entry points ---------------------------------------------- */

char *runner_config_path(char *buffer, unsigned int size) {
    if (!buffer || size == 0) {
        return NULL;
    }
    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    const char *base = xdg && xdg[0] == '/' ? xdg : NULL;
    int length;
    if (base) {
        length = snprintf(buffer, size, "%s/GnuChanRunner/config.conf", base);
        if (length < 0 || (unsigned int)length >= size) goto path_too_long;
        if (access(buffer, R_OK) == 0) return buffer;
        length = snprintf(buffer, size, "%s/GnuChanRunner/config.py", base);
        if (length < 0 || (unsigned int)length >= size) goto path_too_long;
        if (access(buffer, R_OK) == 0) return buffer;
        return buffer;
    }
    if (home && home[0] == '/') {
        length = snprintf(buffer, size,
                          "%s/.config/GnuChanRunner/config.conf", home);
        if (length < 0 || (unsigned int)length >= size) goto path_too_long;
        if (access(buffer, R_OK) == 0) return buffer;
        length = snprintf(buffer, size,
                          "%s/.config/GnuChanRunner/config.py", home);
        if (length < 0 || (unsigned int)length >= size) goto path_too_long;
        if (access(buffer, R_OK) == 0) return buffer;
        return buffer;
    }
    /* No home and no XDG directory: there is nowhere to look, and the caller
       reads that as "no script" rather than as an error. */
    buffer[0] = '\0';
    return buffer;

path_too_long:
    buffer[0] = '\0';
    return NULL;
}


static void apply_system_theme(RunnerConfig *config) {
    typedef struct { const char *name; const char *bg; const char *panel; const char *edge; const char *field; const char *text; const char *muted; const char *accent; } P;
    static const P presets[] = {
        {"Purple","#1a0b2e","#241033","#7b2cbf","#2d1b3d","#e0c3fc","#9d7bba","#c77dff"},
        {"Black","#101010","#202020","#666666","#292929","#f5f5f5","#b8b8b8","#c4c4c4"},
        {"White","#ffffff","#e8e8e8","#666666","#ffffff","#171717","#5a5a5a","#414141"},
        {"Gray","#101010","#202020","#666666","#292929","#f5f5f5","#b8b8b8","#a0a0a0"},
        {"Blue","#161e27","#27323f","#5e82aa","#303c4b","#ebf0f5","#a4b4c6","#55a5ff"},
        {"Green","#17231a","#28382c","#61966f","#314435","#ebf2ed","#a5bdab","#5bd27a"},
        {"Orange","#271e16","#3f3127","#aa7e5d","#4b3b2f","#f5efeb","#c6b2a3","#ff9c52"},
        {"Yellow","#252214","#3b3623","#a09053","#47412c","#f4f2e9","#c1ba9f","#e7c43c"},
        {"Red","#27181a","#3f292c","#aa666e","#4b3235","#f5eced","#c6a7ab","#ff6678"},
        {"Pink","#271a20","#3f2c35","#aa6e8a","#4b353f","#f5edf1","#c6abb7","#ff78b7"},
    };
    char sys[1024]=""; const char *xdg=getenv("XDG_CONFIG_HOME"), *home=getenv("HOME");
    if(xdg&&*xdg) snprintf(sys,sizeof(sys),"%s/GnuChanSettings/system.conf",xdg);
    else if(home&&*home) snprintf(sys,sizeof(sys),"%s/.config/GnuChanSettings/system.conf",home);
    char name[64]="Purple";
    FILE *f = sys[0] ? fopen(sys,"r") : NULL;
    if(f){
        char line[512];
        while(fgets(line,sizeof(line),f)){char *q=line; while(*q==' '||*q=='\t')q++; if(strncmp(q,"ThemeColor",10)!=0) continue; char *eq=strchr(q,'='); if(!eq) continue; char *v=eq+1; while(*v==' '||*v=='\t'||*v=='"'||*v=='\'')v++; size_t n=strcspn(v," \t\r\n\"'#;,"); if(n>0&&n<sizeof(name)){memcpy(name,v,n);name[n]='\0';} break;}
        fclose(f);
    }
    for(size_t i=0;i<sizeof(presets)/sizeof(presets[0]);i++){ if(strcasecmp(presets[i].name,name)!=0) continue;
        snprintf(config->background,sizeof(config->background),"%s",presets[i].bg);
        snprintf(config->panel,sizeof(config->panel),"%s",presets[i].panel);
        snprintf(config->panel_edge,sizeof(config->panel_edge),"%s",presets[i].edge);
        snprintf(config->field,sizeof(config->field),"%s",presets[i].field);
        snprintf(config->text,sizeof(config->text),"%s",presets[i].text);
        snprintf(config->text_muted,sizeof(config->text_muted),"%s",presets[i].muted);
        snprintf(config->accent,sizeof(config->accent),"%s",presets[i].accent);
        return; }
}
int runner_config_load(RunnerConfig *config, const char *path) {
    if (!config) {
        return -1;
    }
    /* System theme supplies the palette defaults first. Explicit values in
       this launcher's own config are applied afterwards and therefore win. */
    runner_config_defaults(config);
    apply_system_theme(config);

    if (!path || !path[0]) {
        snprintf(config->error, sizeof(config->error),
                 "no settings file was found");
        return -1;
    }

    RunnerStatement *statements = NULL;
    int count = 0;
    if (runner_parse_file(path, &statements, &count) != 0) {
        snprintf(config->error, sizeof(config->error), "%s",
                 runner_parse_last_error());
        return -1;
    }

    const char *extension = strrchr(path, '.');
    int is_conf = extension && strcmp(extension, ".conf") == 0;
    for (int i = 0; is_conf && i < count; i++) {
        if (statements[i].kind != RUNNER_STMT_ASSIGN ||
            strchr(statements[i].target, '.') != NULL) {
            runner_parse_free(statements, count);
            runner_config_defaults(config);
            snprintf(config->error, sizeof(config->error),
                     "config.conf accepts scalar Key = value lines only");
            return -1;
        }
        RunnerValueKind kind = statements[i].value.kind;
        if (kind == RUNNER_VALUE_CALL) {
            runner_parse_free(statements, count);
            runner_config_defaults(config);
            snprintf(config->error, sizeof(config->error),
                     "config.conf accepts scalar Key = value or list assignments only");
            return -1;
        }
    }

    for (int i = 0; i < count; i++) {
        if (statements[i].kind == RUNNER_STMT_ASSIGN) {
            apply_assignment(config, &statements[i]);
        } else {
            apply_call(config, &statements[i]);
        }
    }
    runner_parse_free(statements, count);

    /* Two settings with a sensible floor, clamped here rather than at every
       use: a window narrower than a word or a font of no size is a window
       nobody can read, and the file may say so by mistake. */
    if (config->width < 160) {
        config->width = 160;
    }
    if (config->rows < 1) {
        config->rows = 1;
    }
    if (config->font_size <= 0) {
        config->font_size = 13;
    }
    if (config->font_family[0] == '\0') {
        snprintf(config->font_family, sizeof(config->font_family), "monospace");
    }

    return 0;
}
