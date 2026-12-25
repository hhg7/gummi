/**
 * @file   docstat.c
 * @brief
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

#include "docstat.h"

#include <stdlib.h>
#include <string.h>

#ifndef WIN32
#include <sys/resource.h>
#endif

#include "completion.h"
#include "utils.h"

/*Word counts from texcount (https://app.uio.no/ifi/texcount/).

The option -sub=subsection makes texcount list a count for each \part, \chapter,
\section and \subsection after its totals, one line for each:

  4+2+0 (1/0/0/0) Section: Introduction

These are words in text, headers and captions, and in parentheses the numbers of
headers, floats, inline and displayed formulas. The format is that of texcount
3.1.1, which prints it in _print_count_brief().*/

/*Put before the document. texcount lists the counts only if there are two or
more, so a document that is a single section would have none. The unknown
instruction is an error, and texcount lists an empty count that has an error;
the break then starts the count of the text before the first heading. Neither
changes a count.*/
#define TOP_TITLE "_gummi_top_"
static const gchar preamble[] = "%TC:gummi\n%TC:break " TOP_TITLE "\n";

#ifndef WIN32
/*texcount's limit of memory, in bytes. A file that inputs itself makes it grow
by 140 MB a second without end, and it reaches the limit in about 2 s. A
document of 210,000 words took 36 MB, a seventh of the limit.*/
#define TEXCOUNT_MEMORY_MAX (256 * 1024 * 1024)
#endif

/*How the lines start whose numbers make up each total, by GuDocStatTotal.*/
static const gchar* const total_lines[DOCSTAT_N_TOTALS][2] = {
    [DOCSTAT_WORDS_TEXT] = { "Words in text", NULL },
    [DOCSTAT_WORDS_HEADERS] = { "Words in headers", NULL },
    [DOCSTAT_WORDS_CAPTIONS] = {
        "Words outside text",
        "Words in float captions" // in its place in an older texcount
    },
    [DOCSTAT_N_HEADERS] = { "Number of headers", NULL },
    [DOCSTAT_N_FLOATS] = { "Number of floats", NULL },
    [DOCSTAT_N_MATH] = { "Number of math inlines", "Number of math displayed" }
};

/*What texcount calls each heading, by GuDocStatLevel.*/
static const gchar* const level_names[] = {
    [DOCSTAT_PART] = "Part",
    [DOCSTAT_CHAPTER] = "Chapter",
    [DOCSTAT_SECTION] = "Section",
    [DOCSTAT_SUBSECTION] = "Subsection"
};

static void section_free (gpointer data) {
    GuDocStatSection* section = data;

    g_free (section->title);
    g_free (section);
}

void docstat_free (GuDocStat* stat) {
    if (!stat) return;
    g_ptr_array_free (stat->sections, TRUE);
    g_free (stat);
}

static gboolean join_lines (const GMatchInfo* match, GString* out,
                            gpointer user) {
    gchar* heading = g_match_info_fetch (match, 0);

    g_string_append (out, g_strdelimit (heading, "\r\n", ' '));
    g_free (heading);
    return FALSE;
}

/*Return text with each heading on one line, since texcount reports no title for
one that is wrapped. A heading with a comment in it is left as it is: the comment
would take in the rest of the title.*/
static gchar* join_headings (const gchar* text) {
    static GRegex* heading = NULL;

    /*The command, an optional short title, and the title with any braces nested
    in it. The possessive *+ keeps an unclosed brace from being tried again at
    every length.*/
    if (!heading)
        heading = g_regex_new ("\\\\(?:part|chapter|section|subsection)\\*?\\s*"
                               "(?:\\[[^]%]*\\]\\s*)?"
                               "(\\{(?:[^{}%\\\\]|\\\\.|(?1))*+\\})",
                               G_REGEX_DOTALL | G_REGEX_OPTIMIZE, 0, NULL);

    gchar* joined = g_regex_replace_eval (heading, text, -1, 0, 0, join_lines,
                                          NULL, NULL);
    /*NULL if the match ran out of stack; the titles are then incomplete.*/
    return joined ? joined : g_strdup (text);
}

/*Return the section that a line of the list describes, or NULL if line is not
one.*/
static GuDocStatSection* parse_section (const gchar* line) {
    static GRegex* format = NULL;
    GuDocStatSection* section = NULL;
    GMatchInfo* match = NULL;

    /*Counters that a document adds with %TC:newcounter follow the first three
    numbers, hence the \S*.*/
    if (!format)
        format = g_regex_new ("^ *(\\d+)\\+\\d+\\+\\d+\\S* "
                              "\\(\\d+/\\d+/\\d+/\\d+\\) ?(.*)$",
                              G_REGEX_OPTIMIZE, 0, NULL);

    if (g_regex_match (format, line, 0, &match)) {
        gchar* words = g_match_info_fetch (match, 1);
        gchar* title = g_match_info_fetch (match, 2);
        const gchar* text = title;

        section = g_new0 (GuDocStatSection, 1);
        section->words = atoi (words);
        section->level = STR_EQU (title, TOP_TITLE) ? DOCSTAT_TOP : DOCSTAT_BREAK;
        for (guint i = DOCSTAT_PART; i <= DOCSTAT_SUBSECTION; ++i) {
            const gsize length = strlen (level_names[i]);

            /*Without a colon, texcount did not find the title.*/
            if (g_str_has_prefix (title, level_names[i])
                    && (!title[length] || title[length] == ':')) {
                section->level = i;
                text += length + (title[length] == ':');
                break;
            }
        }
        if (section->level != DOCSTAT_TOP)
            section->title = completion_title_text (text);
        g_free (words);
        g_free (title);
    }
    g_match_info_free (match);
    return section;
}

/*Add to each section the words of those it contains.*/
static void add_contained (GPtrArray* sections) {
    for (guint i = 0; i < sections->len; ++i) {
        GuDocStatSection* section = g_ptr_array_index (sections, i);

        if (section->level == DOCSTAT_TOP) continue;
        for (guint j = i + 1; j < sections->len; ++j) {
            const GuDocStatSection* next = g_ptr_array_index (sections, j);

            if (next->level <= section->level) break;
            section->words += next->words; // still its own words only
        }
    }
}

/*Return the counts in texcount's output, or NULL if it has no word count.*/
static GuDocStat* parse_output (const gchar* output) {
    GuDocStat* stat = g_new0 (GuDocStat, 1);
    gchar** lines = g_strsplit (output, "\n", -1);

    stat->sections = g_ptr_array_new_with_free_func (section_free);
    for (guint i = 0; i < DOCSTAT_N_TOTALS; ++i) stat->totals[i] = -1;

    for (gchar** line = lines; *line; ++line) {
        GuDocStatSection* section = parse_section (*line);
        const gchar* colon = strrchr (*line, ':');

        if (section) {
            /*The first is the empty count that preamble is there to add. A
            document may have no text before its first heading either.*/
            if (section->words == 0 && (section->level == DOCSTAT_TOP
                        || STR_EQU (section->title, "_top_")))
                section_free (section);
            else
                g_ptr_array_add (stat->sections, section);
            continue;
        }
        for (guint i = 0; colon && i < DOCSTAT_N_TOTALS; ++i)
            if (g_str_has_prefix (*line, total_lines[i][0])
                    || (total_lines[i][1]
                        && g_str_has_prefix (*line, total_lines[i][1])))
                stat->totals[i] = MAX (stat->totals[i], 0) + atoi (colon + 1);
    }
    g_strfreev (lines);
    add_contained (stat->sections);

    if (stat->totals[DOCSTAT_WORDS_TEXT] >= 0) return stat;
    docstat_free (stat);
    return NULL;
}

#ifndef WIN32
static void limit_memory (gpointer user) {
    const struct rlimit limit = { TEXCOUNT_MEMORY_MAX, TEXCOUNT_MEMORY_MAX };

    setrlimit (RLIMIT_AS, &limit);
}
#endif

static void on_texcount_done (GObject* source, GAsyncResult* result,
                              gpointer user) {
    GSubprocess* texcount = G_SUBPROCESS (source);
    GTask* task = user;
    GBytes* output = NULL;
    GError* error = NULL;
    GuDocStat* stat = NULL;

    if (!g_subprocess_communicate_finish (texcount, result, &output, NULL,
                                          &error)) {
        /*Canceled, most likely. texcount would go on by itself.*/
        g_subprocess_force_exit (texcount);
        g_task_return_error (task, error);
        g_object_unref (task);
        return;
    }

    /*NULL if texcount printed nothing, as when it ran out of memory.*/
    const gchar* data = g_bytes_get_data (output, NULL);
    /*texcount writes UTF-8, but a file in another encoding can get bytes past
    it that are not.*/
    gchar* text = g_utf8_make_valid (data ? data : "",
                                     g_bytes_get_size (output));
    /*Its exit status is not checked: it is 0 or not by version when there are
    errors in the document, and the counts are printed all the same.*/
    stat = parse_output (text);
    if (stat)
        g_task_return_pointer (task, stat, (GDestroyNotify) docstat_free);
    else
        g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_FAILED,
                                 "texcount printed no word count");
    g_free (text);
    g_bytes_unref (output);
    g_object_unref (task);
}

/*A GSubprocess rather than utils_popen_r(), which blocks the window and stores
its child as the typesetter that motion_kill_typesetter() ends.*/
void docstat_count_async (const gchar* text, const gchar* dir,
                          GCancellable* cancellable,
                          GAsyncReadyCallback callback, gpointer user) {
    GTask* task = g_task_new (NULL, cancellable, callback, user);
    GError* error = NULL;
    GPtrArray* argv = g_ptr_array_new_with_free_func (g_free);

    g_ptr_array_add (argv, g_strdup ("texcount"));
    g_ptr_array_add (argv, g_strdup ("-sub=subsection"));
    if (dir) {
        g_ptr_array_add (argv, g_strdup ("-merge"));
        /*texcount puts the names right after dir, so it has to end in a slash.*/
        g_ptr_array_add (argv, g_strdup_printf ("-dir=%s/", dir));
    }
    g_ptr_array_add (argv, g_strdup ("-")); // read the document from stdin
    g_ptr_array_add (argv, NULL);

    GSubprocessLauncher* launcher = g_subprocess_launcher_new (
            G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE
            | G_SUBPROCESS_FLAGS_STDERR_SILENCE);
#ifndef WIN32
    g_subprocess_launcher_set_child_setup (launcher, limit_memory, NULL, NULL);
#endif
    GSubprocess* texcount = g_subprocess_launcher_spawnv (
            launcher, (const gchar* const*) argv->pdata, &error);
    g_object_unref (launcher);
    g_ptr_array_free (argv, TRUE);
    if (!texcount) {
        g_task_return_error (task, error);
        g_object_unref (task);
        return;
    }

    gchar* joined = join_headings (text);
    gchar* input = g_strconcat (preamble, joined, NULL);
    GBytes* bytes = g_bytes_new_take (input, strlen (input));

    g_subprocess_communicate_async (texcount, bytes, cancellable,
                                    on_texcount_done, task);
    g_bytes_unref (bytes);
    g_free (joined);
    g_object_unref (texcount);
}

GuDocStat* docstat_count_finish (GAsyncResult* result, GError** error) {
    return g_task_propagate_pointer (G_TASK (result), error);
}
