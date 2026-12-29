/**
 * @file    commands.c
 * @brief   the LaTeX commands of each package, for completion.c
 *
 * Copyright (C) 2009 Gummi Developers
 * All Rights reserved.
 *
 * Permission is hereby granted, free of charge, to any person
 * obtaining a copy of this software and associated documentation
 * files (the "Software"), to deal in the Software without
 * restriction, including without limitation the rights to use,
 * copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following
 * conditions:
 *
 * The above copyright notice and this permission notice shall be
 * included in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
 * EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES
 * OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
 * NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT
 * HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
 * WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
 * OTHER DEALINGS IN THE SOFTWARE.
 */

#include "commands.h"

#include <string.h>

#include "utils.h"

/*What is always loaded, last: a package that redefines a command of LaTeX's,
as amsmath does \dots, is then the one named beside it.*/
static const gchar* const base_packages[] = {
    "latex-document", "latex-dev", "tex",
    NULL
};

/*The text of data/commands/commands.txt, each line ended by a NUL, and the
first line of each package in it. The header of that file describes its lines.
Both stay in memory: a session that completes one command completes more.*/
static GHashTable* sections = NULL; // package name -> const gchar*
static const gchar* text_end = NULL;

static void load_sections (void) {
    gchar* path = NULL;
    gchar* text = NULL;
    gsize length = 0;
    GError* err = NULL;

    if (sections) return;
    sections = g_hash_table_new (g_str_hash, g_str_equal);
    path = g_build_filename (GUMMI_DATA, "commands", "commands.txt", NULL);
    if (g_file_get_contents (path, &text, &length, &err)) {
        text_end = text + length;
        for (gchar* line = text; line < text_end; line += strlen (line) + 1) {
            gchar* end = strchr (line, '\n');

            if (end) *end = '\0';
            if (*line == '@')
                g_hash_table_insert (sections, line + 1,
                                     line + strlen (line) + 1);
        }
    } else {
        slog (L_WARNING, "Cannot complete commands: %s\n", err->message);
        g_error_free (err);
    }
    g_free (path);
}

gboolean commands_has_package (const gchar* name) {
    load_sections ();
    return g_hash_table_contains (sections, name);
}

void commands_package_free (gpointer data) {
    GuPackage* package = data;

    g_free (package->name);
    g_free (package->options);
    g_free (package);
}

/*Whether option is one of the comma-separated options.*/
static gboolean has_option (const gchar* options, const gchar* option) {
    gchar** list = g_strsplit (options, ",", -1);
    gboolean found = FALSE;

    for (gchar** l = list; *l && !found; ++l)
        found = STR_EQU (g_strstrip (*l), option);
    g_strfreev (list);
    return found;
}

/*Whether one of packages that is called name, or the class, has option. LaTeX
hands the options of the class to every package.*/
static gboolean is_option_given (const GPtrArray* packages, const gchar* name,
        const gchar* option) {
    for (guint i = 0; i < packages->len; ++i) {
        const GuPackage* package = g_ptr_array_index (packages, i);

        if (package->options
                && (STR_EQU (package->name, name)
                    || g_str_has_prefix (package->name, "class-"))
                && has_option (package->options, option)) return TRUE;
    }
    return FALSE;
}

/*Add name to queue, unless it is in it or has no commands in the file.*/
static void enqueue (GPtrArray* queue, GHashTable* queued, const gchar* name) {
    gpointer key = NULL;

    if (!g_hash_table_lookup_extended (sections, name, &key, NULL)
            || !g_hash_table_add (queued, key)) return;
    g_ptr_array_add (queue, key);
}

/*Add the commands of the package called name to commands, and to queue the
packages that it loads.*/
static void read_section (GArray* commands, GPtrArray* queue,
        GHashTable* queued, const GPtrArray* packages, const gchar* name) {
    const gchar* line = g_hash_table_lookup (sections, name);
    const gchar* shown = name;
    gboolean skip = FALSE;

    if (g_str_has_prefix (name, "class-")) shown = name + strlen ("class-");
    if (g_str_has_prefix (name, "latex-d")) shown = "LaTeX"; // -document, -dev
    if (STR_EQU (name, "tex")) shown = "TeX";
    /*The parts that beamer is made of say nothing to those who use it.*/
    if (g_str_has_prefix (name, "beamerbase")) shown = "beamer";
    for (; line < text_end && *line != '@'; line += strlen (line) + 1) {
        if (*line == '?') {
            skip = !is_option_given (packages, name, line + 1);
        } else if (*line == '.') {
            skip = FALSE;
        } else if (skip) {
            continue;
        } else if (*line == '<') {
            enqueue (queue, queued, line + 1);
        } else {
            GuCommand command = { line, shown, *line == '*' };

            if (command.unusual) ++command.text;
            g_array_append_val (commands, command);
        }
    }
}

const GArray* commands_of_packages (const GPtrArray* packages) {
    /*The last answer, which is the next one too until a package is added.*/
    static GArray* commands = NULL;
    static gchar* key = NULL;
    GString* now = g_string_new (NULL);
    GPtrArray* queue = NULL;
    GHashTable* queued = NULL;

    for (guint i = 0; i < packages->len; ++i) {
        const GuPackage* package = g_ptr_array_index (packages, i);
        g_string_append_printf (now, "%s\n%s\n", package->name,
                                package->options ? package->options : "");
    }
    if (commands && STR_EQU (key, now->str)) {
        g_string_free (now, TRUE);
        return commands;
    }
    g_free (key);
    key = g_string_free (now, FALSE);
    if (commands) g_array_unref (commands);
    commands = g_array_new (FALSE, FALSE, sizeof (GuCommand));

    load_sections ();
    queue = g_ptr_array_new ();
    queued = g_hash_table_new (g_str_hash, g_str_equal);
    for (guint i = 0; i < packages->len; ++i) {
        const GuPackage* package = g_ptr_array_index (packages, i);
        enqueue (queue, queued, package->name);
    }
    /*The queue grows while it is read.*/
    for (guint i = 0; i < queue->len; ++i)
        read_section (commands, queue, queued, packages,
                      g_ptr_array_index (queue, i));
    for (guint i = 0; base_packages[i]; ++i) {
        guint next = queue->len;

        enqueue (queue, queued, base_packages[i]);
        for (; next < queue->len; ++next)
            read_section (commands, queue, queued, packages,
                          g_ptr_array_index (queue, next));
    }
    g_ptr_array_free (queue, TRUE);
    g_hash_table_destroy (queued);
    return commands;
}
