/**
 * @file    completion.c
 * @brief   complete commands, labels in \ref{} and bibliography keys in \cite{}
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

#include "completion.h"

#include <stdlib.h>
#include <string.h>

#include <glib/gstdio.h>
#include <gtksourceview/gtksource.h>

#include "commands.h"
#include "environment.h"
#include "snippets.h"
#include "utils.h"

#define N_(T) T // marks T for translation; _() translates it when shown

/*Completion of commands, labels and bibliography keys, on GtkSourceView's own
popup.

The popup asks the providers below for proposals at every character typed: the
command provider in the name of a command, the label provider inside the braces
of a reference or citation command. They then read the packages, macros, labels
and keys afresh from the text of the open tabs and from the files it names with
\input or \bibliography, so that one can be used before the document is saved or
compiled.*/

/*Commands whose argument is one label, in which a comma is a character like
any other. A starred form is recognized too, here and in the lists below.*/
static const gchar* const reference_commands[] = {
    "ref", "pageref", "nameref", "autoref", "subref", // LaTeX, hyperref
    "namecref", // cleveref
    NULL
};

/*Commands whose argument is a list of labels separated by commas. Those of
varioref take a list only with cleveref loaded, and one label without it.*/
static const gchar* const list_commands[] = {
    "cref", "Cref", "cpageref", "Cpageref", "labelcref", // cleveref
    "vref", "Vref", "vpageref", // varioref
    NULL
};

/*Commands whose argument is the label of an equation. \eq is no command of
LaTeX's: it is short for \eqref, which replaces it when a label is chosen,
unless the document defines an \eq of its own.*/
static const gchar* const equation_commands[] = {
    "eqref", "eq",
    NULL
};

/*Commands whose argument is a list of bibliography keys separated by commas.
Options may come before it, as in \cite[p.~5]{key}.*/
static const gchar* const citation_commands[] = {
    "cite", "nocite", // LaTeX
    "citep", "citet", "citealp", "citealt", "citeauthor", "citeyear", // natbib
    "citeyearpar", "citenum", "citefullauthor",
    "Citep", "Citet", "Citealp", "Citealt", "Citeauthor",
    "parencite", "textcite", "autocite", "footcite", "footcitetext", // biblatex
    "smartcite", "supercite", "fullcite", "footfullcite", "citetitle",
    "citedate", "citeurl",
    "Cite", "Parencite", "Textcite", "Autocite", "Smartcite",
    "onlinecite", // REVTeX, cite
    "bibentry", // bibentry
    NULL
};

/*Commands that plain_text() drops: they change the font or the spacing, and
have no argument to show.*/
static const gchar* const silent_commands[] = {
    "newblock", "em", "it", "bf", "sc", "sl", "tt", "rm",
    "itshape", "bfseries", "scshape", "slshape", "ttfamily",
    NULL
};

/*Commands whose first argument is a URL or a path, in which % starts no
comment.*/
static const gchar* const url_commands[] = {
    "url", "nolinkurl", "href", "path",
    NULL
};

/*Longest caption or title shown beside a label, in characters. A judgment:
enough to recognize a caption by, without a popup wider than the editor.*/
#define LABEL_TEXT_MAX 60

/*Longest command shown with its arguments, in characters. The usual ones fit:
\includegraphics[keyvals]{imagefile} has 36. A longer one is cut in the popup
only.*/
#define COMMAND_TEXT_MAX 40

/*Characters typed before commands that merely contain them are offered. One
letter is in most commands.*/
#define CONTAINS_MIN 2

typedef struct {
    const gchar* name;
    const gchar* kind; // what to call it in the popup, untranslated
} GuKind;

/*Compared by address, to tell the labels of equations from the others.*/
static const gchar equation_kind[] = N_("Equation");

/*Environments whose labels take their kind. A label in any other environment
takes the kind of the next one outwards, and in the end the section's.*/
static const GuKind environment_kinds[] = {
    { "figure", N_("Figure") }, { "wrapfigure", N_("Figure") },
    { "sidewaysfigure", N_("Figure") }, { "SCfigure", N_("Figure") },
    { "marginfigure", N_("Figure") }, { "subfigure", N_("Subfigure") },
    { "table", N_("Table") }, { "wraptable", N_("Table") },
    { "sidewaystable", N_("Table") }, { "SCtable", N_("Table") },
    { "margintable", N_("Table") }, { "longtable", N_("Table") },
    { "subtable", N_("Subtable") },
    { "equation", equation_kind }, { "subequations", equation_kind },
    { "align", equation_kind }, { "alignat", equation_kind },
    { "flalign", equation_kind }, { "gather", equation_kind },
    { "multline", equation_kind }, { "eqnarray", equation_kind },
    { "IEEEeqnarray", equation_kind },
    { "lstlisting", N_("Listing") }, { "listing", N_("Listing") },
    { "algorithm", N_("Algorithm") }, { "enumerate", N_("Item") },
    { "theorem", N_("Theorem") }, { "lemma", N_("Lemma") },
    { "corollary", N_("Corollary") }, { "proposition", N_("Proposition") },
    { "definition", N_("Definition") },
    { NULL, NULL }
};

static const GuKind section_kinds[] = {
    { "part", N_("Part") }, { "chapter", N_("Chapter") },
    { "section", N_("Section") }, { "subsection", N_("Subsection") },
    { "subsubsection", N_("Subsubsection") },
    { "paragraph", N_("Paragraph") }, { "subparagraph", N_("Subparagraph") },
    { NULL, NULL }
};

/*Environments whose body is not LaTeX, so that a \label in it is no label.*/
static const gchar* const verbatim_environments[] = {
    "verbatim", "Verbatim", "lstlisting", "minted", "comment", "filecontents",
    NULL
};

/*A label, or an entry of the bibliography.*/
typedef struct {
    gchar* name;
    const gchar* kind; // NULL for a label before any section, and for an entry
    gchar* text; // caption, title or equation, NULL = none
    guint env; // id of the environment that gave the kind, 0 = none
} GuLabel;

typedef struct {
    gchar* name; // without the star
    const gchar* kind; // NULL for an environment not in environment_kinds
    gchar* text; // its last caption, NULL = none so far
    guint id;
    guint depth; // the scan's depth where it was opened
    /*Where the current row of an equation starts, in the text being read at
    depth. NULL in any other environment, and once that text is freed.*/
    const gchar* row;
} GuEnvironment;

/*A command or environment that the document defines.*/
typedef struct {
    gchar* text; // as in GuCommand
    gchar* source; // the file or package that defines it, NULL = the document
} GuMacro;

/*The state of reading one document: its own text and what it inputs.*/
typedef struct {
    GPtrArray* packages; // GuPackage, in the order they are loaded
    GPtrArray* macros; // GuMacro, in document order
    gchar* source; // of the macros being read, see GuMacro
    /*The commands and environments that occur, by the name that name_length()
    describes.*/
    GHashTable* used;
    GPtrArray* labels; // GuLabel, in document order
    GHashTable* names; // names in labels, which owns them
    GPtrArray* entries; // GuLabel, the bibliography, in its own order
    GHashTable* keys; // names in entries, which owns them
    GHashTable* files; // canonical paths read, so that each is read once
    GPtrArray* envs; // GuEnvironment, the innermost last
    guint env_count; // environments opened so far
    const gchar* section_kind; // NULL before the first section
    gchar* section;
    gchar* dir; // where \input looks, NULL for a document never saved
    guint depth; // 0 in the document itself, 1 in a file it inputs, ...
    gboolean complete; // the document has a \documentclass of its own
    gboolean defines_eq; // the document defines a command \eq
} GuScan;

static void scan_text (GuScan* scan, const gchar* text);

/*Whether c can be in the name of an environment, for completion. LaTeX allows
almost any character.*/
static gboolean is_environment_char (gchar c) {
    return g_ascii_isalnum (c) || c == '*' || c == '-';
}

static void label_free (gpointer data) {
    GuLabel* label = data;

    g_free (label->name);
    g_free (label->text);
    g_free (label);
}

static void environment_free (gpointer data) {
    GuEnvironment* env = data;

    g_free (env->name);
    g_free (env->text);
    g_free (env);
}

static void macro_free (gpointer data) {
    GuMacro* macro = data;

    g_free (macro->text);
    g_free (macro->source);
    g_free (macro);
}

/*Return a copy of label for another scan, which knows nothing of its env.*/
static GuLabel* label_copy (const GuLabel* label) {
    GuLabel* copy = g_new0 (GuLabel, 1);

    copy->name = g_strdup (label->name);
    copy->kind = label->kind;
    copy->text = g_strdup (label->text);
    return copy;
}

/*Add copies of the labels in from to labels, but for names it already has.*/
static void add_copies (GPtrArray* labels, GHashTable* names,
        const GPtrArray* from) {
    for (guint i = 0; i < from->len; ++i) {
        const GuLabel* label = g_ptr_array_index (from, i);
        GuLabel* copy = NULL;

        if (g_hash_table_contains (names, label->name)) continue;
        copy = label_copy (label);
        g_ptr_array_add (labels, copy);
        g_hash_table_add (names, copy->name);
    }
}

static const gchar* find_kind (const GuKind* kinds, const gchar* name) {
    for (; kinds->name; ++kinds)
        if (STR_EQU (kinds->name, name)) return kinds->kind;
    return NULL;
}

static const gchar* skip_line (const gchar* p) {
    return p + strcspn (p, "\n");
}

/*Return the close that ends the argument p starts in, or NULL if there is none
in this paragraph. An argument that is still being typed has no end, and the
paragraph bounds how much text it can swallow.*/
static const gchar* find_close (const gchar* p, gchar close) {
    gint depth = 0;

    while (*p) {
        if (*p == close && depth == 0) return p;
        if (*p == '\\' && p[1]) {
            p += 2;
        } else if (*p == '%') {
            p = skip_line (p);
        } else if (*p == '\n') {
            ++p;
            p += strspn (p, " \t\r");
            if (*p == '\n') return NULL;
        } else {
            if (*p == '{') ++depth;
            if (*p == '}' && --depth < 0) return NULL;
            ++p;
        }
    }
    return NULL;
}

/*Return a copy of the argument that opens at *p, after any space, and move *p
past it. Returns NULL, and leaves *p, if there is no such argument.*/
static gchar* read_argument (const gchar** p, gchar open, gchar close) {
    const gchar* start = *p + strspn (*p, " \t\r\n");
    const gchar* end = NULL;

    if (*start != open || !(end = find_close (start + 1, close))) return NULL;
    *p = end + 1;
    return g_strndup (start + 1, end - start - 1);
}

static void skip_option (const gchar** p) {
    g_free (read_argument (p, '[', ']'));
}

/*Return the end of what the command name, whose arguments start at p, takes
literally, or p if that is nothing. A % in it starts no comment. Such text ends
on the line it starts on; without an end there it is taken to be ordinary.*/
static const gchar* skip_literal (const gchar* name, const gchar* p) {
    const gchar* line_end = skip_line (p);
    const gchar* start = p;
    const gchar* end = NULL;

    if (STR_EQU (name, "verb") || STR_EQU (name, "lstinline")) {
        if (STR_EQU (name, "lstinline")) skip_option (&start);
        if (*start && *start != '\n' && *start != '{')
            end = strchr (start + 1, *start);
        return end && end < line_end ? end + 1 : start;
    }
    if (g_strv_contains (url_commands, name)) {
        gint depth = 0;

        skip_option (&start);
        if (*start != '{') return start;
        for (end = start; end < line_end; ++end) {
            if (*end == '{') ++depth;
            if (*end == '}' && --depth == 0) return end + 1;
        }
        return start;
    }
    return p;
}

static void append_space (GString* out) {
    if (out->len && out->str[out->len - 1] != ' ') g_string_append_c (out, ' ');
}

/*Free out and return its text cut to LABEL_TEXT_MAX, or NULL if it is blank.*/
static gchar* shorten (GString* out) {
    gchar* text = g_strstrip (g_string_free (out, FALSE));

    if (g_utf8_strlen (text, -1) > LABEL_TEXT_MAX) {
        gchar* cut = g_utf8_substring (text, 0, LABEL_TEXT_MAX - 1);
        g_free (text);
        text = g_strconcat (cut, "\xe2\x80\xa6", NULL); // an ellipsis
        g_free (cut);
    }
    if (*text) return text;
    g_free (text);
    return NULL;
}

/*Return LaTeX text as it would roughly read on the page, on one line and cut
to LABEL_TEXT_MAX, or NULL if nothing is left. Math is kept as written.*/
static gchar* plain_text (const gchar* p) {
    GString* out = g_string_new (NULL);
    gboolean math = FALSE;

    while (*p) {
        if (*p == '%') {
            p = skip_line (p);
        } else if (*p == '\\' && math) {
            g_string_append_c (out, *p++);
            if (*p) g_string_append_c (out, *p++);
        } else if (*p == '\\' && g_ascii_isalpha (p[1])) {
            const gchar* start = ++p;
            gchar* name = NULL;

            while (g_ascii_isalpha (*p)) ++p;
            name = g_strndup (start, p - start);
            if (*p == '*') ++p;
            skip_option (&p);
            if (STR_EQU (name, "label"))
                g_free (read_argument (&p, '{', '}'));
            /*A command without an argument is mostly a symbol or a logo, such
            as \LaTeX, and its name stands for it.*/
            else if (*p != '{' && !g_strv_contains (silent_commands, name))
                g_string_append (out, name);
            g_free (name);
        } else if (*p == '\\') {
            ++p;
            if (*p && strchr ("%&_#${}", *p))
                g_string_append_c (out, *p);
            else if (*p && !strchr ("'`\"^~=.-/", *p)) // accents and hyphens
                g_string_append_c (out, ' ');
            /*A character of more than one byte is not an escape.*/
            if (*p && !(*p & 0x80)) ++p;
        } else if (*p == '~' || g_ascii_isspace (*p)) {
            append_space (out);
            ++p;
        } else if (!math && (*p == '{' || *p == '}')) {
            ++p;
        } else {
            if (*p == '$') math = !math;
            g_string_append_c (out, *p++);
        }
    }
    return shorten (out);
}

gchar* completion_title_text (const gchar* p) {
    const gchar* end = find_close (p, '}');
    gchar* title = end ? g_strndup (p, end - p) : g_strdup (p);
    gchar* text = plain_text (title);

    g_free (title);
    return text;
}

/*Return the row of an equation that starts at p as written, on one line and cut
to LABEL_TEXT_MAX, without its label, its alignment marks and the \begin and
\end of what it nests. That is enough to recognize an equation by.*/
static gchar* equation_text (const gchar* p) {
    GString* out = g_string_new (NULL);
    guint nested = 0;

    while (*p) {
        if (*p == '%') {
            p = skip_line (p);
        } else if (*p == '\\' && p[1] == '\\') {
            if (nested == 0) break;
            append_space (out);
            p += 2;
        } else if (*p == '\\' && g_ascii_isalpha (p[1])) {
            const gchar* start = p++;
            gchar* name = NULL;
            gchar* argument = NULL;

            while (g_ascii_isalpha (*p)) ++p;
            name = g_strndup (start + 1, p - start - 1);
            if (STR_EQU (name, "begin")) {
                ++nested;
                argument = read_argument (&p, '{', '}');
                if (STR_EQU (argument, "array")
                        || STR_EQU (argument, "alignedat")) { // columns
                    skip_option (&p);
                    g_free (read_argument (&p, '{', '}'));
                }
            } else if (STR_EQU (name, "end")) {
                if (nested-- == 0) {
                    g_free (name);
                    break;
                }
                argument = read_argument (&p, '{', '}');
            } else if (STR_EQU (name, "label") || STR_EQU (name, "tag")) {
                if (*p == '*') ++p;
                argument = read_argument (&p, '{', '}');
            } else if (!STR_EQU (name, "nonumber") && !STR_EQU (name, "notag")) {
                g_string_append_len (out, start, p - start);
            }
            g_free (name);
            g_free (argument);
        } else if (*p == '\\' && g_ascii_isspace (p[1])) { // a space
            append_space (out);
            p += 2;
        } else if (*p == '\\') {
            g_string_append_c (out, *p++);
            /*The rest of a character of more than one byte follows by itself.*/
            if (*p) g_string_append_c (out, *p++);
        } else if (g_ascii_isspace (*p)) {
            /*No equation goes past a paragraph. One still being typed does.*/
            if (*p == '\n' && p[1 + strspn (p + 1, " \t\r")] == '\n') break;
            append_space (out);
            ++p;
        } else {
            if (*p != '&') g_string_append_c (out, *p);
            ++p;
        }
    }
    return shorten (out);
}

/*Return the innermost open environment that gives labels their kind, or NULL.*/
static GuEnvironment* scan_environment (GuScan* scan) {
    for (guint i = scan->envs->len; i > 0; --i) {
        GuEnvironment* env = g_ptr_array_index (scan->envs, i - 1);
        if (env->kind) return env;
    }
    return NULL;
}

static void scan_add_label (GuScan* scan, const gchar* name) {
    GuEnvironment* env = scan_environment (scan);
    GuLabel* label = NULL;

    /*A # is the parameter of a macro that makes labels. The others show that
    the closing brace has not been typed yet.*/
    if (*name == '\0' || strpbrk (name, "#\\{\n")) return;
    if (g_hash_table_contains (scan->names, name)) return;

    label = g_new0 (GuLabel, 1);
    label->name = g_strdup (name);
    label->kind = env ? env->kind : scan->section_kind;
    label->text = env && env->row ? equation_text (env->row)
                                  : g_strdup (env ? env->text : scan->section);
    label->env = env ? env->id : 0;
    g_ptr_array_add (scan->labels, label);
    g_hash_table_add (scan->names, label->name);
}

/*Give env a caption, and with it the labels in env that came before it.*/
static void scan_add_caption (GuScan* scan, GuEnvironment* env,
        const gchar* caption) {
    g_free (env->text);
    env->text = plain_text (caption);
    for (guint i = scan->labels->len; i > 0; --i) {
        GuLabel* label = g_ptr_array_index (scan->labels, i - 1);
        if (label->env == env->id && !label->text)
            label->text = g_strdup (env->text);
    }
}

/*Take the label and caption from the options of a listing, such as
[language=C, label=lst:loop, caption={The loop}].*/
static void scan_listing_options (GuScan* scan, const gchar* options) {
    GuEnvironment* env = scan_environment (scan);

    while (env && *options) {
        /*find_close() finds the next comma outside braces.*/
        const gchar* comma = find_close (options, ',');
        gchar* option = comma ? g_strndup (options, comma - options)
                              : g_strdup (options);
        gchar* value = strchr (option, '=');

        if (value) {
            *value++ = '\0';
            g_strstrip (option);
            g_strstrip (value);
            if (*value == '{' && g_str_has_suffix (value, "}")) {
                value[strlen (value) - 1] = '\0';
                ++value;
            }
            if (STR_EQU (option, "label")) scan_add_label (scan, value);
            if (STR_EQU (option, "caption")) scan_add_caption (scan, env, value);
        }
        g_free (option);
        if (!comma) break;
        options = comma + 1;
    }
}

static void scan_open_environment (GuScan* scan, const gchar* name) {
    GuEnvironment* env = g_new0 (GuEnvironment, 1);

    env->name = g_strdup (name);
    if (g_str_has_suffix (name, "*")) env->name[strlen (name) - 1] = '\0';
    env->kind = find_kind (environment_kinds, env->name);
    env->id = ++scan->env_count;
    env->depth = scan->depth;
    g_ptr_array_add (scan->envs, env);
}

/*Close the innermost environment of this name, with any left open inside it.
An \end without a \begin, as while typing one, closes nothing.*/
static void scan_close_environment (GuScan* scan, const gchar* name) {
    gchar* plain = g_strdup (name);

    if (g_str_has_suffix (plain, "*")) plain[strlen (plain) - 1] = '\0';
    for (guint i = scan->envs->len; i > 0; --i) {
        GuEnvironment* env = g_ptr_array_index (scan->envs, i - 1);
        if (STR_EQU (env->name, plain)) {
            g_ptr_array_set_size (scan->envs, i - 1);
            break;
        }
    }
    g_free (plain);
}

/*Note that a row of the innermost environment ended at p, after its \\. A row
of what an equation nests, such as a matrix, is not one of the equation's.*/
static void scan_end_row (GuScan* scan, const gchar* p) {
    GuEnvironment* env = NULL;

    if (scan->envs->len == 0) return;
    env = g_ptr_array_index (scan->envs, scan->envs->len - 1);
    /*The rows of a multline are one equation.*/
    if (!env->row || env->depth != scan->depth
            || STR_EQU (env->name, "multline")) return;
    if (*p == '*') ++p;
    if (*p == '[') skip_option (&p);
    env->row = p;
}

/*Return the canonical path of ec's file, or NULL if it has none.*/
static gchar* editor_path (GuEditor* ec) {
    return ec->filename ? g_canonicalize_filename (ec->filename, NULL) : NULL;
}

/*Return the text of the tab that has the file at path open, with its unsaved
edits, or NULL if none has.*/
static gchar* read_tab (const gchar* path) {
    for (GList* l = gummi_get_all_tabs (); l; l = l->next) {
        GuEditor* ec = GU_TAB_CONTEXT (l->data)->editor;
        gchar* open = editor_path (ec);
        gboolean same = STR_EQU (open, path);

        g_free (open);
        if (same) return editor_grab_buffer (ec);
    }
    return NULL;
}

/*Return the text of the file at path, or NULL if there is none.*/
static gchar* read_file (const gchar* path) {
    gchar* data = NULL;
    gchar* text = NULL;

    /*Reading a FIFO or a device could block.*/
    if (!g_file_test (path, G_FILE_TEST_IS_REGULAR)) return NULL;
    if (!g_file_get_contents (path, &data, NULL, NULL)) return NULL;
    /*As iofunctions_decode_text() does on loading, but without its log line,
    which would come at every character typed.*/
    text = g_locale_to_utf8 (data, -1, NULL, NULL, NULL);
    if (!text)
        text = g_convert (data, -1, "UTF-8", "ISO-8859-1", NULL, NULL, NULL);
    g_free (data);
    return text;
}

static gchar* read_source (const gchar* path) {
    gchar* text = read_tab (path);
    return text ? text : read_file (path);
}

static const gchar* skip_space (const gchar* p) {
    return p + strspn (p, " \t\r\n");
}

/*Return the close that ends the BibTeX group p starts in, or NULL if there is
none before limit. BibTeX counts braces only: \ does not escape one, and % is an
ordinary character, as in a URL.*/
static const gchar* find_bib_close (const gchar* p, const gchar* limit,
        gchar close) {
    gint depth = 0;

    for (; p < limit; ++p) {
        if (*p == close && depth == 0) return p;
        if (*p == '{') ++depth;
        if (*p == '}' && --depth < 0) return NULL;
    }
    return NULL;
}

/*Return a copy of the field value at *p, its parts joined by # included, and
move *p past it. Returns NULL if it does not end before limit.*/
static gchar* read_bib_value (const gchar** p, const gchar* limit) {
    GString* value = g_string_new (NULL);

    while (TRUE) {
        const gchar* start = skip_space (*p);
        const gchar* end = NULL;

        if (*start == '{' || *start == '"') {
            end = find_bib_close (start + 1, limit, *start == '{' ? '}' : '"');
            if (!end) {
                g_string_free (value, TRUE);
                return NULL;
            }
            ++start;
            *p = end + 1;
        } else { // a number, or the name of an @string, which is kept as it is
            end = start + strcspn (start, " \t\r\n,#{}()\"");
            *p = end;
        }
        g_string_append_len (value, start, end - start);
        *p = skip_space (*p);
        if (**p != '#') return g_string_free (value, FALSE);
        ++*p;
    }
}

/*Return the last name in one name of an author field: Curie for "Curie, Marie"
and for "Marie Curie", and all of a name in braces. The von of a name written
without a comma is left out.*/
static gchar* last_name (const gchar* name) {
    const gchar* word = name;
    gint depth = 0;

    for (const gchar* p = name; *p; ++p) {
        if (*p == '{') ++depth;
        if (*p == '}') --depth;
        if (depth == 0 && *p == ',') return g_strndup (name, p - name);
        if (depth == 0 && *p == ' ' && p[1] && p[1] != ' ') word = p + 1;
    }
    return g_strdup (word);
}

/*Return the authors as a citation would name them: "A", "A & B" or "A et al."*/
static gchar* short_authors (const gchar* field) {
    gchar* names = g_strstrip (g_strdelimit (g_strdup (field), "\t\r\n", ' '));
    gchar *first, *second = NULL;
    gchar *a, *b = NULL;
    gchar* text = NULL;
    guint count = 1;
    gint depth = 0;

    first = names;
    for (gchar* p = names; *p; ++p) {
        if (*p == '{') ++depth;
        if (*p == '}') --depth;
        if (depth == 0 && g_ascii_strncasecmp (p, " and ", 5) == 0) {
            *p = '\0';
            p += 4; // the space after "and", which may also precede the next one
            if (++count == 2) second = p + 1;
        }
    }
    a = last_name (g_strstrip (first));
    if (count == 2) b = last_name (g_strstrip (second));
    if (count > 2 || STR_EQU (b, "others"))
        text = g_strconcat (a, " et al.", NULL);
    else if (b)
        text = g_strconcat (a, " \\& ", b, NULL);
    else
        text = g_strdup (a);
    g_free (a);
    g_free (b);
    g_free (names);
    return text;
}

/*Return what to show beside an entry's key, such as "Curie 1911: Radium", or
NULL. Each argument is NULL if the entry has no such field.*/
static gchar* bib_entry_text (const gchar* people, const gchar* year,
        const gchar* title) {
    GString* text = g_string_new (NULL);
    gchar* authors = people ? short_authors (people) : NULL;
    gchar* plain = NULL;

    if (authors) g_string_append (text, authors);
    if (year) {
        append_space (text);
        /*A date is 2012-05-31, or 2012/2013 for a range.*/
        g_string_append_len (text, year, strcspn (year, "-/"));
    }
    if (title) {
        if (text->len) g_string_append (text, ": ");
        g_string_append (text, title);
    }
    plain = plain_text (text->str);
    g_string_free (text, TRUE);
    g_free (authors);
    return plain;
}

/*Read the BibTeX entry whose key starts at p into entries. Returns the end of
the entry, or limit if it has none before that.*/
static const gchar* parse_bib_entry (GPtrArray* entries, const gchar* p,
        const gchar* limit, gchar close) {
    const gchar* end = p + strcspn (p, ",})");
    gchar *key, *people = NULL, *editors = NULL, *title = NULL, *year = NULL;
    GuLabel* entry = NULL;

    if (end >= limit) return limit;
    key = g_strstrip (g_strndup (p, end - p));
    if (*key == '\0' || strpbrk (key, " \t\r\n{")) {
        g_free (key);
        return limit;
    }
    p = end;
    while (*p == ',') {
        const gchar* start = skip_space (p + 1);
        gchar *name, *value = NULL;
        gchar** field = NULL;

        for (p = start; g_ascii_isalnum (*p) || (*p && strchr ("-_", *p)); ++p);
        name = g_ascii_strdown (start, p - start);
        p = skip_space (p);
        if (*p == '=') {
            ++p;
            value = read_bib_value (&p, limit);
        }
        if (STR_EQU (name, "author")) field = &people;
        else if (STR_EQU (name, "editor")) field = &editors;
        else if (STR_EQU (name, "title")) field = &title;
        else if (STR_EQU (name, "year") || STR_EQU (name, "date")) field = &year;
        if (field && value && !*field) *field = g_steal_pointer (&value);
        g_free (name);
        g_free (value);
    }

    entry = g_new0 (GuLabel, 1);
    entry->name = key;
    entry->text = bib_entry_text (people ? people : editors, year, title);
    g_ptr_array_add (entries, entry);
    g_free (people);
    g_free (editors);
    g_free (title);
    g_free (year);
    return p < limit && *p == close ? p + 1 : limit;
}

/*Return the next line after p that opens a BibTeX entry, or the end of the
text. An entry with a brace missing, as while typing one, is taken to end there
instead of swallowing those after it.*/
static const gchar* find_bib_limit (const gchar* p) {
    while (*(p = skip_line (p))) {
        const gchar* line = skip_space (p);
        const gchar* type = line + 1;

        p = line;
        if (*line != '@') continue;
        while (g_ascii_isalpha (*type)) ++type;
        if (type > line + 1 && (*type == '{' || *type == '(')) return line;
    }
    return p;
}

static GPtrArray* parse_bib (const gchar* text) {
    GPtrArray* entries = g_ptr_array_new_with_free_func (label_free);
    const gchar* p = text;

    while ((p = strchr (p, '@'))) {
        const gchar* start = ++p;
        const gchar* limit = NULL;
        gchar* type = NULL;
        gchar close = 0;

        while (g_ascii_isalpha (*p)) ++p;
        if (p == start) continue;
        type = g_ascii_strdown (start, p - start);
        p = skip_space (p);
        if (*p == '{' || *p == '(') {
            close = *p++ == '{' ? '}' : ')';
            limit = find_bib_limit (p);
            if (STR_EQU (type, "string") || STR_EQU (type, "preamble")
                    || STR_EQU (type, "comment")) {
                const gchar* end = find_bib_close (p, limit, close);
                p = end ? end + 1 : limit;
            } else {
                p = parse_bib_entry (entries, p, limit, close);
            }
        }
        g_free (type);
    }
    return entries;
}

/*A .bib file as last read, with what tells whether it has changed since.*/
typedef struct {
    GStatBuf stat;
    GPtrArray* entries; // GuLabel
} GuBibFile;

static void bib_file_free (gpointer data) {
    GuBibFile* bib = data;

    g_ptr_array_unref (bib->entries);
    g_free (bib);
}

/*Return the entries of the .bib file at path, or NULL if there is no such file.
Free with g_ptr_array_unref().

A file is parsed again only when it changes, since a bibliography can be larger
than the document. The cache is never emptied: it holds the few files that the
documents opened in this session name.*/
static GPtrArray* read_bib (const gchar* path) {
    static GHashTable* cache = NULL; // canonical path -> GuBibFile
    GuBibFile* bib = NULL;
    GStatBuf now;
    gchar* text = read_tab (path);

    if (text) {
        GPtrArray* entries = parse_bib (text);
        g_free (text);
        return entries;
    }
    if (!cache)
        cache = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                       bib_file_free);
    /*The state before reading: a change during it is then seen next time.*/
    if (g_stat (path, &now) != 0) return NULL;
    bib = g_hash_table_lookup (cache, path);
    if (!bib || bib->stat.st_size != now.st_size
            || bib->stat.st_ino != now.st_ino
            || bib->stat.st_mtim.tv_sec != now.st_mtim.tv_sec
            || bib->stat.st_mtim.tv_nsec != now.st_mtim.tv_nsec) {
        if (!(text = read_file (path))) return NULL;
        bib = g_new0 (GuBibFile, 1);
        bib->stat = now;
        bib->entries = parse_bib (text);
        g_hash_table_replace (cache, g_strdup (path), bib);
        g_free (text);
    }
    return g_ptr_array_ref (bib->entries);
}

/*Read the files that \bibliography{names} or \addbibresource{names} names,
which are relative to the directory of the main document.*/
static void scan_bibliography (GuScan* scan, const gchar* names) {
    gchar** list = g_strsplit (names, ",", -1);

    for (gchar** name = list; *name; ++name) {
        gchar *file, *path;
        GPtrArray* entries = NULL;

        g_strstrip (*name);
        if (**name == '\0' || (!scan->dir && !g_path_is_absolute (*name)))
            continue;
        file = g_strconcat (*name,
                            g_str_has_suffix (*name, ".bib") ? NULL : ".bib",
                            NULL);
        path = g_canonicalize_filename (file, scan->dir);
        if ((entries = read_bib (path))) {
            add_copies (scan->entries, scan->keys, entries);
            g_ptr_array_unref (entries);
        }
        g_free (path);
        g_free (file);
    }
    g_strfreev (list);
}

/*Add the entry of a thebibliography that \bibitem{key} starts, with the text
from p up to the next one.*/
static void scan_add_bibitem (GuScan* scan, const gchar* key, const gchar* p) {
    const gchar* end = p;
    GuLabel* entry = NULL;
    gchar* text = NULL;

    if (*key == '\0' || strpbrk (key, "#\\{\n")) return;
    if (g_hash_table_contains (scan->keys, key)) return;
    while (*end && !g_str_has_prefix (end, "\\bibitem")
            && !g_str_has_prefix (end, "\\end{")
            && !g_str_has_prefix (end, "\n\n")) ++end;
    text = g_strndup (p, end - p);
    entry = g_new0 (GuLabel, 1);
    entry->name = g_strdup (key);
    entry->text = plain_text (text);
    g_ptr_array_add (scan->entries, entry);
    g_hash_table_add (scan->keys, entry->name);
    g_free (text);
}

/*Whether p, after a command such as \newcommand or \def, names \eq.*/
static gboolean names_eq (const gchar* p) {
    p = skip_space (p);
    if (*p == '{') p = skip_space (p + 1);
    return g_str_has_prefix (p, "\\eq") && !g_ascii_isalpha (p[3]);
}

/*Add the arguments that an xparse specification such as "s o m" describes.*/
static void append_xparse (GString* text, const gchar* spec) {
    guint count = 0;

    for (const gchar* p = spec; *p; ++p) {
        if (*p == '{') { // the default of an optional argument
            const gchar* end = find_close (p + 1, '}');
            if (!end) return;
            p = end;
        } else if (*p == 'm') {
            g_string_append_printf (text, "{arg%u}", ++count);
        } else if (*p == 'o' || *p == 'O') {
            g_string_append_printf (text, "[arg%u]", ++count);
        }
    }
}

/*Add the arguments that [count][default] at p describes, as \newcommand has
them. The first is optional if there is a default.*/
static void append_counted (GString* text, const gchar* p) {
    gchar* number = read_argument (&p, '[', ']');
    gchar* value = number ? read_argument (&p, '[', ']') : NULL;
    gint count = number ? CLAMP (atoi (number), 0, 9) : 0; // TeX allows 9

    for (gint i = 1; i <= count; ++i)
        g_string_append_printf (text, i == 1 && value ? "[arg%d]" : "{arg%d}",
                                i);
    g_free (number);
    g_free (value);
}

/*Note the command or environment that the command name, whose arguments start
at p, defines, if it is one that defines any.*/
static void scan_definition (GuScan* scan, const gchar* name, const gchar* p) {
    gboolean environment = STR_EQU (name, "newenvironment")
        || STR_EQU (name, "renewenvironment") || STR_EQU (name, "newtheorem")
        || STR_EQU (name, "NewDocumentEnvironment");
    gboolean xparse = g_str_has_suffix (name, "DocumentCommand")
        || STR_EQU (name, "NewDocumentEnvironment");
    gboolean def = STR_EQU (name, "def") || STR_EQU (name, "gdef")
        || STR_EQU (name, "edef") || STR_EQU (name, "xdef");
    gboolean plain = STR_EQU (name, "let")
        || STR_EQU (name, "DeclareMathOperator");
    gchar* defined = NULL;
    const gchar* letter = NULL;
    GString* text = NULL;
    GuMacro* macro = NULL;

    if (!environment && !xparse && !def && !plain
            && !STR_EQU (name, "newcommand") && !STR_EQU (name, "renewcommand")
            && !STR_EQU (name, "providecommand")
            && !STR_EQU (name, "DeclareRobustCommand")) return;

    defined = read_argument (&p, '{', '}');
    if (!defined && !environment) {
        const gchar* start = p = skip_space (p);
        if (*p == '\\') ++p;
        while (g_ascii_isalpha (*p) || *p == '@') ++p;
        defined = g_strndup (start, p - start);
    }
    if (!defined) return;
    g_strstrip (defined);

    letter = defined;
    if (!environment && *letter++ != '\\') goto cleanup;
    /*This leaves out names with @, which a document cannot use.*/
    if (*letter == '\0') goto cleanup;
    for (const gchar* l = letter; *l; ++l)
        if (!g_ascii_isalpha (*l) && !(environment && is_environment_char (*l)))
            goto cleanup;

    text = g_string_new (NULL);
    if (environment) g_string_printf (text, "\\begin{%s}", defined);
    else g_string_assign (text, defined);
    if (def) {
        /*Only undelimited parameters are arguments in braces.*/
        for (gint i = 1; p[0] == '#' && p[1] == '0' + i; ++i, p += 2)
            g_string_append_printf (text, "{arg%d}", i);
    } else if (xparse) {
        gchar* spec = read_argument (&p, '{', '}');
        if (spec) append_xparse (text, spec);
        g_free (spec);
    } else if (!plain) { // a \newtheorem may have a counter there: no number
        append_counted (text, p);
    }
    macro = g_new0 (GuMacro, 1);
    macro->text = g_string_free (text, FALSE);
    macro->source = g_strdup (scan->source);
    g_ptr_array_add (scan->macros, macro);

cleanup:
    g_free (defined);
}

/*Read text, that of the file at path, which source names in the popup.*/
static void scan_file (GuScan* scan, const gchar* path, const gchar* text,
        const gchar* source) {
    gchar* outer = scan->source;

    g_hash_table_add (scan->files, g_strdup (path));
    scan->source = g_strdup (source);
    ++scan->depth;
    scan_text (scan, text);
    for (guint i = 0; i < scan->envs->len; ++i) {
        GuEnvironment* env = g_ptr_array_index (scan->envs, i);
        if (env->depth == scan->depth) env->row = NULL; // text goes
    }
    --scan->depth;
    g_free (scan->source);
    scan->source = outer;
}

/*Note the packages that names lists, each called prefix and its name in
commands.txt. One that is not there, but is a file beside the document, is read
for its macros; extension is that of the file.*/
static void scan_packages (GuScan* scan, const gchar* names,
        const gchar* options, const gchar* prefix, const gchar* extension) {
    gchar** list = g_strsplit (names, ",", -1);

    for (gchar** name = list; *name; ++name) {
        GuPackage* package = NULL;
        gchar *file, *path, *text = NULL;

        g_strstrip (*name);
        if (**name == '\0') continue;
        package = g_new0 (GuPackage, 1);
        package->name = g_strconcat (prefix, *name, NULL);
        package->options = g_strdup (options);
        g_ptr_array_add (scan->packages, package);
        if (!scan->dir || commands_has_package (package->name)) continue;
        file = g_strconcat (*name, extension, NULL);
        path = g_canonicalize_filename (file, scan->dir);
        if (!g_hash_table_contains (scan->files, path))
            text = read_source (path);
        if (text) scan_file (scan, path, text, *name);
        g_free (text);
        g_free (path);
        g_free (file);
    }
    g_strfreev (list);
}

/*Read the file that \input{name} names. TeX tries name.tex before name, and
looks in the directory of the main document, also from a file in another.*/
static void scan_input (GuScan* scan, gchar* name) {
    g_strstrip (name);
    if (*name == '\0' || (!scan->dir && !g_path_is_absolute (name))) return;

    for (gint i = 0; i < 2; ++i) {
        gchar* file = g_strconcat (name, i == 0 ? ".tex" : NULL, NULL);
        gchar* path = g_canonicalize_filename (file, scan->dir);
        gboolean known = g_hash_table_contains (scan->files, path);
        gchar* text = known ? NULL : read_source (path);

        g_free (file);
        if (text) {
            gchar* source = g_path_get_basename (path);
            scan_file (scan, path, text, source);
            g_free (source);
        }
        g_free (path);
        g_free (text);
        if (known || text) return;
    }
}

/*Act on the command name, whose arguments start at p. Returns where to go on
reading: a caption or title is read again for the labels inside it, but no
other argument is.*/
static const gchar* scan_command (GuScan* scan, const gchar* name,
        const gchar* p) {
    const gchar* kind = NULL;
    gchar* argument = NULL;

    scan_definition (scan, name, p);
    if (STR_EQU (name, "begin") || STR_EQU (name, "end")) {
        gboolean begin = STR_EQU (name, "begin");
        GuEnvironment* env = NULL;

        if (!(argument = read_argument (&p, '{', '}'))) return p;
        if (!begin) {
            scan_close_environment (scan, argument);
            if (STR_EQU (argument, "document")) p += strlen (p);
            g_free (argument);
            return p;
        }
        g_hash_table_add (scan->used, g_strconcat ("begin{", argument, NULL));
        scan_open_environment (scan, argument);
        env = g_ptr_array_index (scan->envs, scan->envs->len - 1);
        if (STR_EQU (env->name, "lstlisting")) {
            gchar* options = read_argument (&p, '[', ']');
            if (options) scan_listing_options (scan, options);
            g_free (options);
        } else if (env->kind == equation_kind
                && !STR_EQU (env->name, "subequations")) {
            if (STR_EQU (env->name, "alignat")
                    || STR_EQU (env->name, "IEEEeqnarray")) { // columns
                skip_option (&p);
                g_free (read_argument (&p, '{', '}'));
            }
            env->row = p;
        }
        if (g_strv_contains (verbatim_environments, env->name)) {
            gchar* end = g_strdup_printf ("\\end{%s}", argument);
            const gchar* found = strstr (p, end);
            p = found ? found : p + strlen (p);
            g_free (end);
        }
    } else if (STR_EQU (name, "label")) {
        if ((argument = read_argument (&p, '{', '}')))
            scan_add_label (scan, argument);
    } else if (STR_EQU (name, "caption") || STR_EQU (name, "captionof")) {
        GuEnvironment* env = NULL;
        const gchar* rest = NULL;

        if (STR_EQU (name, "captionof")) {
            gchar* type = read_argument (&p, '{', '}');
            /*It captions whatever encloses it, such as a minipage.*/
            if (type && scan->envs->len) {
                env = g_ptr_array_index (scan->envs, scan->envs->len - 1);
                if (STR_EQU (env->name, "document")) env = NULL;
                else env->kind = find_kind (environment_kinds, type);
            }
            g_free (type);
        } else {
            env = scan_environment (scan);
        }
        skip_option (&p);
        rest = p;
        argument = read_argument (&rest, '{', '}');
        if (env && argument) scan_add_caption (scan, env, argument);
    } else if ((kind = find_kind (section_kinds, name))) {
        const gchar* rest = NULL;

        skip_option (&p);
        rest = p;
        if ((argument = read_argument (&rest, '{', '}'))) {
            scan->section_kind = kind;
            g_free (scan->section);
            scan->section = plain_text (argument);
        }
    } else if (STR_EQU (name, "input") || STR_EQU (name, "include")
            || STR_EQU (name, "subfile")) {
        if ((argument = read_argument (&p, '{', '}')))
            scan_input (scan, argument);
    } else if (STR_EQU (name, "bibliography")
            || STR_EQU (name, "nobibliography")
            || STR_EQU (name, "addbibresource")
            || STR_EQU (name, "addglobalbib")
            || STR_EQU (name, "addsectionbib")) {
        skip_option (&p);
        if ((argument = read_argument (&p, '{', '}')))
            scan_bibliography (scan, argument);
    } else if (STR_EQU (name, "bibitem")) {
        skip_option (&p);
        if ((argument = read_argument (&p, '{', '}')))
            scan_add_bibitem (scan, argument, p);
    } else if (STR_EQU (name, "newcommand") || STR_EQU (name, "renewcommand")
            || STR_EQU (name, "providecommand") || STR_EQU (name, "def")
            || STR_EQU (name, "let") || STR_EQU (name, "DeclareRobustCommand")
            || STR_EQU (name, "NewDocumentCommand")
            || STR_EQU (name, "DeclareDocumentCommand")) {
        if (names_eq (p)) scan->defines_eq = TRUE;
    } else if (STR_EQU (name, "lstinputlisting")) {
        if ((argument = read_argument (&p, '[', ']'))) {
            scan_open_environment (scan, "lstlisting");
            scan_listing_options (scan, argument);
            scan_close_environment (scan, "lstlisting");
        }
    } else if (STR_EQU (name, "usepackage")
            || STR_EQU (name, "RequirePackage")
            || STR_EQU (name, "usetikzlibrary")) {
        gchar* options = read_argument (&p, '[', ']');
        gboolean tikz = STR_EQU (name, "usetikzlibrary");

        if ((argument = read_argument (&p, '{', '}')))
            scan_packages (scan, argument, options,
                           tikz ? "tikzlibrary" : "", ".sty");
        g_free (options);
    } else if (STR_EQU (name, "documentclass")
            || STR_EQU (name, "LoadClass")) {
        gchar* options = read_argument (&p, '[', ']');

        argument = read_argument (&p, '{', '}');
        if (argument)
            scan_packages (scan, argument, options, "class-", ".cls");
        g_free (options);
        /*The subfiles class marks a part of another document.*/
        if (scan->depth == 0 && STR_EQU (name, "documentclass")
                && !STR_EQU (argument, "subfiles"))
            scan->complete = TRUE;
    } else if (STR_EQU (name, "endinput")) {
        p += strlen (p);
    } else {
        p = skip_literal (name, p);
    }
    g_free (argument);
    return p;
}

static void scan_text (GuScan* scan, const gchar* text) {
    const gchar* p = text;

    while (*(p += strcspn (p, "\\%"))) {
        const gchar* start = p + 1;
        gchar* name = NULL;

        if (*p == '%') {
            p = skip_line (p);
            continue;
        }
        for (p = start; g_ascii_isalpha (*p) || *p == '@'; ++p);
        if (p == start) { // an escaped character, such as \% or a second backslash
            if (*p == '\\') scan_end_row (scan, p + 1);
            if (*p) ++p;
            continue;
        }
        name = g_strndup (start, p - start);
        if (*p == '*') ++p;
        p = scan_command (scan, name, p);
        g_hash_table_add (scan->used, name);
    }
}

/*Read the document in ec and the files it inputs. Free with scan_free().*/
static GuScan* scan_editor (GuEditor* ec) {
    GuScan* scan = g_new0 (GuScan, 1);
    gchar* path = editor_path (ec);
    gchar* text = editor_grab_buffer (ec);

    scan->packages = g_ptr_array_new_with_free_func (commands_package_free);
    scan->macros = g_ptr_array_new_with_free_func (macro_free);
    scan->used = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
    scan->labels = g_ptr_array_new_with_free_func (label_free);
    scan->names = g_hash_table_new (g_str_hash, g_str_equal);
    scan->entries = g_ptr_array_new_with_free_func (label_free);
    scan->keys = g_hash_table_new (g_str_hash, g_str_equal);
    scan->files = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
    scan->envs = g_ptr_array_new_with_free_func (environment_free);
    if (path) {
        scan->dir = g_path_get_dirname (path);
        g_hash_table_add (scan->files, path);
    }
    scan_text (scan, text);
    g_free (text);
    return scan;
}

static void scan_free (GuScan* scan) {
    g_hash_table_destroy (scan->names);
    g_hash_table_destroy (scan->keys);
    g_hash_table_destroy (scan->files);
    g_ptr_array_free (scan->packages, TRUE);
    g_ptr_array_free (scan->macros, TRUE);
    g_hash_table_destroy (scan->used);
    g_ptr_array_free (scan->labels, TRUE);
    g_ptr_array_free (scan->entries, TRUE);
    g_ptr_array_free (scan->envs, TRUE);
    g_free (scan->section);
    g_free (scan->dir);
    g_free (scan);
}

/*Move the packages and macros of more, the document in the tab of ec, to
scan.*/
static void take_commands (GuScan* scan, GuScan* more, GuEditor* ec) {
    g_ptr_array_extend_and_steal (scan->packages, more->packages);
    more->packages = g_ptr_array_new ();
    for (guint i = 0; i < more->macros->len; ++i) {
        GuMacro* macro = g_ptr_array_index (more->macros, i);
        if (!macro->source && ec->filename)
            macro->source = g_path_get_basename (ec->filename);
    }
    g_ptr_array_extend_and_steal (scan->macros, more->macros);
    more->macros = g_ptr_array_new ();
}

/*Read the labels and bibliography that the document in ec can refer to, and
the packages and macros that it can use.

A document with a \documentclass has its own and those of its inputs. A
part of a document, such as a chapter, also has those of the other tabs that
hold parts, and of a tab whose document inputs it. The tabs of an unrelated
document are left out.*/
static GuScan* scan_document (GuEditor* ec) {
    GuScan* scan = scan_editor (ec);
    gchar* path = editor_path (ec);

    for (GList* l = gummi_get_all_tabs (); l && !scan->complete; l = l->next) {
        GuEditor* other = GU_TAB_CONTEXT (l->data)->editor;
        GuScan* more = NULL;

        if (other == ec) continue;
        more = scan_editor (other);
        if (!more->complete
                || (path && g_hash_table_contains (more->files, path))) {
            add_copies (scan->labels, scan->names, more->labels);
            add_copies (scan->entries, scan->keys, more->entries);
            take_commands (scan, more, other);
            scan->defines_eq = scan->defines_eq || more->defines_eq;
        }
        scan_free (more);
    }
    g_free (path);
    return scan;
}

typedef enum {
    GU_WANT_LABEL, // of anything
    GU_WANT_EQUATION, // the label of an equation
    GU_WANT_ENTRY // a key of the bibliography
} GuWant;

/*The label or key that the cursor is in.*/
typedef struct {
    GuWant want;
    gboolean shorthand; // the command is \eq, see equation_commands
    GtkTextIter command; // the end of the command's name
    GtkTextIter start;
    /*The cursor itself unless a brace, or a comma in a list, ends the label:
    other text after the cursor was there before the command and is not part of
    the label.*/
    GtkTextIter end;
} GuReference;

/*Find the label or key that cursor is in, in the braces of a reference or
citation command on the same line. ref may be NULL.*/
static gboolean find_reference (const GtkTextIter* cursor, GuReference* ref) {
    GtkTextIter from = *cursor;
    GuWant want = GU_WANT_LABEL;
    gchar* line = NULL;
    gchar *key, *command, *command_end, *p;
    gboolean found = FALSE;
    gboolean list = FALSE;
    gboolean options = FALSE;

    gtk_text_iter_set_line_offset (&from, 0);
    line = gtk_text_iter_get_slice (&from, cursor);

    key = line + strlen (line);
    while (key > line && !strchr ("{}\\%", key[-1])) --key;
    if (key == line || key[-1] != '{') goto cleanup;

    p = key - 1;
    while (p > line && p[-1] == ']') {
        gint depth = 0;

        do {
            --p;
            if (*p == ']') ++depth;
            if (*p == '[') --depth;
        } while (p > line && depth > 0);
        if (depth > 0) goto cleanup;
        options = TRUE;
    }
    if (p > line && p[-1] == '*') --p;
    *p = '\0';
    command_end = p;
    while (p > line && g_ascii_isalpha (p[-1])) --p;
    command = p;
    if (g_strv_contains (citation_commands, command)) {
        want = GU_WANT_ENTRY;
        list = TRUE;
    } else if (options) {
        goto cleanup;
    } else if (g_strv_contains (equation_commands, command)) {
        want = GU_WANT_EQUATION;
    } else if (g_strv_contains (list_commands, command)) {
        list = TRUE;
    } else if (!g_strv_contains (reference_commands, command)) {
        goto cleanup;
    }
    while (p > line && p[-1] == '\\') --p;
    /*An even number of backslashes is line breaks followed by plain text.*/
    found = (command - p) % 2 == 1;

    if (found && ref) {
        gunichar c = 0;

        ref->want = want;
        ref->shorthand = STR_EQU (command, "eq");
        ref->command = from;
        gtk_text_iter_forward_chars (&ref->command,
                                     g_utf8_strlen (line, command_end - line));
        if (list && (p = strrchr (key, ','))) key = p + 1;
        key += strspn (key, " \t");
        ref->start = *cursor;
        gtk_text_iter_backward_chars (&ref->start, g_utf8_strlen (key, -1));
        ref->end = *cursor;
        while ((c = gtk_text_iter_get_char (&ref->end))
                && !g_unichar_isspace (c)
                && !(c < 0x80 && strchr ("{}\\%", (gchar) c))
                && !(list && c == ','))
            gtk_text_iter_forward_char (&ref->end);
        if (c != '}' && !(list && c == ',')) ref->end = *cursor;
    }

cleanup:
    g_free (line);
    return found;
}

/*Whether cursor is in a comment. find_reference() does not ask: Tab after tab
in "% \ref{tab" must not expand a snippet either.*/
static gboolean in_comment (const GtkTextIter* cursor) {
    GtkTextIter from = *cursor;
    gchar* line = NULL;
    const gchar* p = NULL;
    gboolean comment = FALSE;

    gtk_text_iter_set_line_offset (&from, 0);
    p = line = gtk_text_iter_get_slice (&from, cursor);
    while (*(p += strcspn (p, "\\%"))) {
        const gchar* start = p + 1;

        if (*p == '%') {
            comment = TRUE;
            break;
        }
        for (p = start; g_ascii_isalpha (*p); ++p);
        if (p > start) {
            gchar* name = g_strndup (start, p - start);
            if (*p == '*') ++p;
            p = skip_literal (name, p);
            g_free (name);
        } else if (*p) { // an escaped character, such as \%
            ++p;
        }
    }
    g_free (line);
    return comment;
}

gboolean completion_in_reference (const GtkTextIter* cursor) {
    return find_reference (cursor, NULL);
}

/*Return the editor of the text that iter is in, or NULL. The provider holds no
pointer to its editor, which editor_destroy() frees before the view and its
completion go.*/
static GuEditor* find_editor (const GtkTextIter* iter) {
    for (GList* l = gummi_get_all_tabs (); l; l = l->next) {
        GuEditor* ec = GU_TAB_CONTEXT (l->data)->editor;
        if (GTK_TEXT_BUFFER (ec->buffer) == gtk_text_iter_get_buffer (iter))
            return ec;
    }
    return NULL;
}

#define GU_TYPE_LABEL_PROVIDER (gu_label_provider_get_type ())
G_DECLARE_FINAL_TYPE (GuLabelProvider, gu_label_provider, GU, LABEL_PROVIDER,
                      GObject)

struct _GuLabelProvider {
    GObject parent;
};

static gchar* provider_get_name (GtkSourceCompletionProvider* provider) {
    return g_strdup (_("Labels"));
}

/*The popup opens at once. Its default delay, 250 ms, keeps completion of
ordinary words out of the way of typing, and would leave a Tab pressed soon
after \ref{fi to insert a tab.*/
static gint provider_get_delay (GtkSourceCompletionProvider* provider) {
    return 0;
}

static gboolean provider_match (GtkSourceCompletionProvider* provider,
        GtkSourceCompletionContext* context) {
    GtkTextIter cursor;

    return gtk_source_completion_context_get_iter (context, &cursor)
        && find_reference (&cursor, NULL) && !in_comment (&cursor);
}

static gboolean provider_get_start (GtkSourceCompletionProvider* provider,
        GtkSourceCompletionContext* context,
        GtkSourceCompletionProposal* proposal, GtkTextIter* start) {
    GtkTextIter cursor;
    GuReference ref;

    if (!gtk_source_completion_context_get_iter (context, &cursor)
            || !find_reference (&cursor, &ref)) return FALSE;
    *start = ref.start;
    return TRUE;
}

static GtkSourceCompletionItem* proposal_new (const GuLabel* label) {
    GtkSourceCompletionItem* item = gtk_source_completion_item_new ();
    gchar* markup = NULL;

    if (label->kind && label->text)
        markup = g_markup_printf_escaped (
                "%s  <span alpha=\"65%%\">%s: %s</span>",
                label->name, _(label->kind), label->text);
    else if (label->kind)
        markup = g_markup_printf_escaped (
                "%s  <span alpha=\"65%%\">%s</span>",
                label->name, _(label->kind));
    else if (label->text)
        markup = g_markup_printf_escaped (
                "%s  <span alpha=\"65%%\">%s</span>",
                label->name, label->text);
    else
        markup = g_markup_escape_text (label->name, -1);
    gtk_source_completion_item_set_markup (item, markup);
    gtk_source_completion_item_set_text (item, label->name);
    g_free (markup);
    return item;
}

/*Whether a label in labels is an equation's.*/
static gboolean has_equation (const GPtrArray* labels) {
    for (guint i = 0; i < labels->len; ++i) {
        const GuLabel* label = g_ptr_array_index (labels, i);
        if (label->kind == equation_kind) return TRUE;
    }
    return FALSE;
}

/*Propose the labels or keys that contain what has been typed, in any case: first
those that start with it, then the others, each in document order.*/
static void provider_populate (GtkSourceCompletionProvider* provider,
        GtkSourceCompletionContext* context) {
    GList* first = NULL;
    GList* others = NULL;
    GtkTextIter cursor;
    GuReference ref;
    GuEditor* ec = NULL;
    GuScan* scan = NULL;
    GPtrArray* labels = NULL;
    gboolean equations = FALSE;
    gchar *key, *folded;

    if (gtk_source_completion_context_get_iter (context, &cursor)
            && find_reference (&cursor, &ref)) ec = find_editor (&cursor);
    if (!ec) {
        gtk_source_completion_context_add_proposals (context, provider, NULL,
                                                     TRUE);
        return;
    }

    key = gtk_text_iter_get_slice (&ref.start, &cursor);
    folded = g_utf8_casefold (key, -1);
    scan = scan_document (ec);
    labels = ref.want == GU_WANT_ENTRY ? scan->entries : scan->labels;
    /*A document may open its equations with a macro of its own, such as \be,
    and then none is known to be one. All labels are offered in that case.*/
    equations = ref.want == GU_WANT_EQUATION && has_equation (labels);
    for (guint i = labels->len; i > 0; --i) {
        GuLabel* label = g_ptr_array_index (labels, i - 1);
        gchar* name = NULL;

        if (equations && label->kind != equation_kind) continue;
        name = g_utf8_casefold (label->name, -1);
        if (g_str_has_prefix (name, folded))
            first = g_list_prepend (first, proposal_new (label));
        else if (strstr (name, folded))
            others = g_list_prepend (others, proposal_new (label));
        g_free (name);
    }
    first = g_list_concat (first, others);

    /*A label typed in full needs no popup, which would take the next Return. In
    \eq{} it does: choosing it there also completes the command.*/
    if (first && !first->next && !(ref.shorthand && !scan->defines_eq)) {
        gchar* only = gtk_source_completion_proposal_get_text (first->data);
        if (STR_EQU (only, key)) {
            g_list_free_full (first, g_object_unref);
            first = NULL;
        }
        g_free (only);
    }
    gtk_source_completion_context_add_proposals (context, provider, first,
                                                 TRUE);
    g_list_free_full (first, g_object_unref);
    scan_free (scan);
    g_free (folded);
    g_free (key);
}

/*Whether the document that iter is in defines a command \eq.*/
static gboolean defines_eq (const GtkTextIter* iter) {
    GuEditor* ec = find_editor (iter);
    GuScan* scan = ec ? scan_document (ec) : NULL;
    gboolean defines = scan && scan->defines_eq;

    if (scan) scan_free (scan);
    return defines;
}

/*Replace what is between start and end, with cursor in it, by text. cursor is
the position of the insertion mark, which ends up after text.

The new text goes in at the cursor, as typing would, before the old is deleted.
Deleting first would collapse the marks of a snippet's placeholder around the
old text, and the new would land outside them.*/
static void replace_around (GtkTextIter* cursor, const GtkTextIter* start,
        const GtkTextIter* end, const gchar* text) {
    GtkTextBuffer* buffer = gtk_text_iter_get_buffer (cursor);
    gint from = gtk_text_iter_get_offset (start);
    gint at = gtk_text_iter_get_offset (cursor);
    gint to = gtk_text_iter_get_offset (end);
    gint length = g_utf8_strlen (text, -1);
    GtkTextIter left, right;

    gtk_text_buffer_insert (buffer, cursor, text, -1);
    gtk_text_buffer_get_iter_at_offset (buffer, &left, at + length);
    gtk_text_buffer_get_iter_at_offset (buffer, &right, to + length);
    gtk_text_buffer_delete (buffer, &left, &right);
    gtk_text_buffer_get_iter_at_offset (buffer, &left, from);
    gtk_text_buffer_get_iter_at_offset (buffer, &right, at);
    gtk_text_buffer_delete (buffer, &left, &right);
}

/*Replace the label at cursor with the chosen one, and \eq with \eqref.*/
static gboolean provider_activate (GtkSourceCompletionProvider* provider,
        GtkSourceCompletionProposal* proposal, GtkTextIter* cursor) {
    GtkTextBuffer* buffer = gtk_text_iter_get_buffer (cursor);
    GtkTextIter start;
    GuReference ref;
    gint command = 0;
    gboolean expand = FALSE;
    gchar* name = NULL;

    if (!find_reference (cursor, &ref)) return TRUE;
    expand = ref.shorthand && !defines_eq (cursor);
    name = gtk_source_completion_proposal_get_text (proposal);
    command = gtk_text_iter_get_offset (&ref.command);

    gtk_text_buffer_begin_user_action (buffer);
    replace_around (cursor, &ref.start, &ref.end, name);
    if (expand) {
        gtk_text_buffer_get_iter_at_offset (buffer, &start, command);
        gtk_text_buffer_insert (buffer, &start, "ref", -1);
    }
    gtk_text_buffer_end_user_action (buffer);
    g_free (name);
    return TRUE;
}

static void provider_iface_init (GtkSourceCompletionProviderIface* iface) {
    iface->get_name = provider_get_name;
    iface->get_interactive_delay = provider_get_delay;
    iface->match = provider_match;
    iface->get_start_iter = provider_get_start;
    iface->populate = provider_populate;
    iface->activate_proposal = provider_activate;
}

G_DEFINE_TYPE_WITH_CODE (GuLabelProvider, gu_label_provider, G_TYPE_OBJECT,
        G_IMPLEMENT_INTERFACE (GTK_SOURCE_TYPE_COMPLETION_PROVIDER,
                               provider_iface_init))

static void gu_label_provider_class_init (GuLabelProviderClass* klass) {
}

static void gu_label_provider_init (GuLabelProvider* provider) {
}

/*The name of a command, or of an environment in the braces of \begin, that the
cursor is in.*/
typedef struct {
    gboolean environment;
    GtkTextIter start; // after the backslash
    /*The end of the name if what follows shows that it was there before, such
    as the arguments of the command, and the cursor itself if not: letters
    after it are then text that the command is typed in front of.*/
    GtkTextIter end;
    gboolean ended; // the former
} GuName;

/*Find the name that cursor is in, on the same line. An environment's starts at
"begin{", so that it compares with a GuCommand's text. name may be NULL.*/
static gboolean find_name (const GtkTextIter* cursor, GuName* name) {
    static const gchar begin[] = "\\begin{";
    GtkTextIter from = *cursor;
    gchar *line, *start, *p;
    gboolean environment = FALSE;
    gboolean found = FALSE;

    gtk_text_iter_set_line_offset (&from, 0);
    line = gtk_text_iter_get_slice (&from, cursor);
    start = line + strlen (line);
    while (start > line && is_environment_char (start[-1])) --start;
    if (start - line >= (gssize) strlen (begin)
            && g_str_has_prefix (start - strlen (begin), begin)) {
        environment = TRUE;
        start -= strlen (begin) - 1;
    } else {
        start = line + strlen (line);
        while (start > line && g_ascii_isalpha (start[-1])) --start;
    }
    for (p = start; p > line && p[-1] == '\\'; --p);
    /*An even number of backslashes is line breaks followed by plain text.*/
    found = (start - p) % 2 == 1;

    if (found && name) {
        gunichar c = 0;

        name->environment = environment;
        name->start = name->end = *cursor;
        gtk_text_iter_backward_chars (&name->start, strlen (start)); // ASCII
        while ((c = gtk_text_iter_get_char (&name->end)) && c < 0x80
                && (g_ascii_isalpha (c)
                    || (environment && is_environment_char (c))))
            gtk_text_iter_forward_char (&name->end);
        name->ended = environment ? c == '}'
                                  : c == '{' || c == '[' || c == '*';
        if (!name->ended) name->end = *cursor;
    }
    g_free (line);
    return found;
}

/*Return the length of the name in a GuCommand's text, which starts after the
backslash: "section" in "\section*{title}", "begin{align*" in
"\begin{align*}".*/
static gsize name_length (const gchar* text) {
    gsize length = 0;

    if (g_str_has_prefix (text, "\\begin{")) return strcspn (text + 1, "}");
    while (g_ascii_isalpha (text[1 + length])) ++length;
    return length;
}

/*How well a name fits what has been typed, best first.*/
typedef enum {
    GU_MATCH_WHOLE,
    GU_MATCH_START,
    GU_MATCH_START_ANY_CASE,
    GU_MATCH_INSIDE, // in any case
    GU_MATCH_NONE
} GuMatch;

static GuMatch match_name (const gchar* name, gsize length,
        const gchar* typed, gsize typed_length) {
    if (typed_length > length) return GU_MATCH_NONE;
    if (strncmp (name, typed, typed_length) == 0)
        return typed_length == length ? GU_MATCH_WHOLE : GU_MATCH_START;
    if (g_ascii_strncasecmp (name, typed, typed_length) == 0)
        return GU_MATCH_START_ANY_CASE;
    if (typed_length < CONTAINS_MIN) return GU_MATCH_NONE;
    for (gsize i = 1; i + typed_length <= length; ++i)
        if (g_ascii_strncasecmp (name + i, typed, typed_length) == 0)
            return GU_MATCH_INSIDE;
    return GU_MATCH_NONE;
}

/*A command in the popup.*/
typedef struct {
    const gchar* text; // as in GuCommand
    const gchar* source; // the package or file that defines it
    gsize length; // of its name
    GuMatch match;
    gboolean used; // the document has it already
    enum {
        GU_GROUP_DOCUMENT, // defined by the document
        GU_GROUP_COMMAND,
        GU_GROUP_ENVIRONMENT, // after commands: \be is seldom one of these
        GU_GROUP_UNUSUAL
    } group;
} GuRow;

static gint compare_rows (gconstpointer a, gconstpointer b) {
    const GuRow* x = a;
    const GuRow* y = b;
    gsize lx = strlen (x->text), ly = strlen (y->text);
    gint order = 0;

    if (x->match != y->match) return x->match < y->match ? -1 : 1;
    if (x->used != y->used) return x->used ? -1 : 1;
    if (x->group != y->group) return x->group < y->group ? -1 : 1;
    order = g_ascii_strncasecmp (x->text + 1, y->text + 1,
                                 MIN (x->length, y->length));
    if (order) return order;
    if (x->length != y->length) return x->length < y->length ? -1 : 1;
    order = strncmp (x->text + 1, y->text + 1, x->length); // \delta, \Delta
    if (order) return -order; // lowercase first
    if (lx != ly) return lx < ly ? -1 : 1; // fewer arguments first
    return strcmp (x->text, y->text);
}

/*Return text without what its arguments are called: "\caption[]{}".*/
static gchar* command_shape (const gchar* text, gsize length) {
    GString* shape = g_string_new_len (text, 1 + length);
    gboolean inside = FALSE;

    for (const gchar* p = text + 1 + length; *p; ++p) {
        if (strchr ("}])>", *p)) inside = FALSE;
        if (!inside) g_string_append_c (shape, *p);
        if (strchr ("{[(<", *p)) inside = TRUE;
    }
    return g_string_free (shape, FALSE);
}

/*Add text to rows if its name fits typed, unless shapes, the commands added so
far, has it already. A command is listed once, for the first source given. used
is that of the document's GuScan.*/
static void add_row (GArray* rows, GHashTable* shapes, GHashTable* used,
        const gchar* typed, const gchar* text, const gchar* source,
        gint group) {
    GuRow row = { text, source, name_length (text), 0, FALSE, group };
    gchar* name = NULL;

    row.match = match_name (text + 1, row.length, typed, strlen (typed));
    /*An environment is also found by its own name, without the \begin.*/
    if (g_str_has_prefix (text, "\\begin{"))
        row.match = MIN (row.match, match_name (text + 7, row.length - 6, typed,
                                                strlen (typed)));
    if (row.match == GU_MATCH_NONE
            || !g_hash_table_add (shapes, command_shape (text, row.length)))
        return;
    name = g_strndup (text + 1, row.length);
    row.used = g_hash_table_contains (used, name);
    g_free (name);
    g_array_append_val (rows, row);
}

/*Return the command as the popup shows it, cut to COMMAND_TEXT_MAX.*/
static gchar* row_text (const GuRow* row) {
    gchar *cut, *text;

    if (g_utf8_strlen (row->text, -1) <= COMMAND_TEXT_MAX)
        return g_strdup (row->text);
    cut = g_utf8_substring (row->text, 0, COMMAND_TEXT_MAX - 1);
    text = g_strconcat (cut, "\xe2\x80\xa6", NULL); // an ellipsis
    g_free (cut);
    return text;
}

/*Return the proposals for rows: the command at the left, and at the right the
package it comes from. GtkSourceView 4 has one column for both, so spaces of a
monospaced font align them. The two at the end keep the scroll bar, which GTK
draws over the list, off the package.*/
static GList* row_proposals (const GArray* rows) {
    GList* proposals = NULL;
    glong width = 0;

    for (guint i = 0; i < rows->len; ++i) {
        const GuRow* row = &g_array_index (rows, GuRow, i);
        gchar* text = row_text (row);
        width = MAX (width, g_utf8_strlen (text, -1)
                            + g_utf8_strlen (row->source, -1));
        g_free (text);
    }
    for (guint i = rows->len; i > 0; --i) {
        const GuRow* row = &g_array_index (rows, GuRow, i - 1);
        GtkSourceCompletionItem* item = gtk_source_completion_item_new ();
        gchar* text = row_text (row);
        gint gap = 2 + width - g_utf8_strlen (text, -1)
                   - g_utf8_strlen (row->source, -1);
        /*Of the name in text, which is all of it if the name itself is cut.*/
        gsize length = 1 + row->length < COMMAND_TEXT_MAX ? 1 + row->length
                                                          : strlen (text);
        gchar* name = g_strndup (text, length);
        gchar* space = g_strnfill (gap, ' ');
        gchar* markup = g_markup_printf_escaped (
                "<tt>%s<span alpha=\"65%%\">%s%s%s  </span></tt>",
                name, text + length, space, row->source);

        gtk_source_completion_item_set_markup (item, markup);
        gtk_source_completion_item_set_text (item, row->text);
        proposals = g_list_prepend (proposals, item);
        g_free (markup);
        g_free (space);
        g_free (name);
        g_free (text);
    }
    return proposals;
}

#define GU_TYPE_COMMAND_PROVIDER (gu_command_provider_get_type ())
G_DECLARE_FINAL_TYPE (GuCommandProvider, gu_command_provider, GU,
                      COMMAND_PROVIDER, GObject)

struct _GuCommandProvider {
    GObject parent;
    gboolean typed; // the first proposal is what has been typed, in full
    gboolean moved; // the user has moved the selection since
};

static gchar* command_get_name (GtkSourceCompletionProvider* provider) {
    return g_strdup (_("Commands"));
}

static gboolean command_match (GtkSourceCompletionProvider* provider,
        GtkSourceCompletionContext* context) {
    GtkTextIter cursor;
    GuName name;

    if (!gtk_source_completion_context_get_iter (context, &cursor)
            || !find_name (&cursor, &name) || in_comment (&cursor))
        return FALSE;
    /*A backslash alone lists every command there is, if asked for.*/
    return !gtk_text_iter_equal (&name.start, &cursor)
        || gtk_source_completion_context_get_activation (context)
           == GTK_SOURCE_COMPLETION_ACTIVATION_USER_REQUESTED;
}

static gboolean command_get_start (GtkSourceCompletionProvider* provider,
        GtkSourceCompletionContext* context,
        GtkSourceCompletionProposal* proposal, GtkTextIter* start) {
    GtkTextIter cursor;
    GuName name;

    if (!gtk_source_completion_context_get_iter (context, &cursor)
            || !find_name (&cursor, &name)) return FALSE;
    *start = name.start;
    gtk_text_iter_backward_char (start); // the backslash, which is shown too
    return TRUE;
}

/*Propose the commands whose name contains what has been typed.*/
static void command_populate (GtkSourceCompletionProvider* provider,
        GtkSourceCompletionContext* context) {
    GuCommandProvider* self = GU_COMMAND_PROVIDER (provider);
    GtkTextIter cursor;
    GuName name;
    GuEditor* ec = NULL;
    GuScan* scan = NULL;
    const GArray* commands = NULL;
    GArray* rows = NULL;
    GHashTable* shapes = NULL;
    GList* proposals = NULL;
    gchar* typed = NULL;

    self->typed = self->moved = FALSE;
    if (gtk_source_completion_context_get_iter (context, &cursor)
            && find_name (&cursor, &name)) ec = find_editor (&cursor);
    if (!ec) {
        gtk_source_completion_context_add_proposals (context, provider, NULL,
                                                     TRUE);
        return;
    }

    typed = gtk_text_iter_get_slice (&name.start, &cursor);
    scan = scan_document (ec);
    commands = commands_of_packages (scan->packages);
    rows = g_array_new (FALSE, FALSE, sizeof (GuRow));
    shapes = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
    for (guint i = 0; i < scan->macros->len; ++i) {
        const GuMacro* macro = g_ptr_array_index (scan->macros, i);
        add_row (rows, shapes, scan->used, typed, macro->text,
                 macro->source ? macro->source : _("this document"),
                 GU_GROUP_DOCUMENT);
    }
    for (guint i = 0; i < commands->len; ++i) {
        const GuCommand* command = &g_array_index (commands, GuCommand, i);
        gint group = GU_GROUP_COMMAND;

        if (command->unusual) group = GU_GROUP_UNUSUAL;
        else if (g_str_has_prefix (command->text, "\\begin{"))
            group = GU_GROUP_ENVIRONMENT;
        add_row (rows, shapes, scan->used, typed, command->text,
                 command->package, group);
    }
    g_array_sort (rows, compare_rows);

    if (rows->len)
        self->typed = STR_EQU (g_array_index (rows, GuRow, 0).text + 1, typed);
    /*A command typed in full needs no popup unless it can be another's start.*/
    if (!(self->typed && rows->len == 1)) proposals = row_proposals (rows);
    gtk_source_completion_context_add_proposals (context, provider, proposals,
                                                 TRUE);
    g_list_free_full (proposals, g_object_unref);
    g_hash_table_destroy (shapes);
    g_array_free (rows, TRUE);
    scan_free (scan);
    g_free (typed);
}

/*Offer the labels or keys for the braces that a command was completed with.*/
static gboolean show_references (gpointer data) {
    GtkTextBuffer* buffer = gtk_text_view_get_buffer (data);
    GtkTextIter cursor;

    gtk_text_buffer_get_iter_at_mark (buffer, &cursor,
                                      gtk_text_buffer_get_insert (buffer));
    if (gtk_widget_get_mapped (data) && completion_in_reference (&cursor))
        g_signal_emit_by_name (data, "show-completion");
    return G_SOURCE_REMOVE;
}

/*Return a snippet of the arguments in text, which follows a name: each is left
empty and is a stop for Tab. environment is the one to close, or NULL, and
indent is the space that its \begin has before it.*/
static gchar* arguments_snippet (const gchar* text, const gchar* environment,
        const gchar* indent, GtkSourceView* view) {
    GString* snippet = g_string_new (NULL);
    gboolean inside = FALSE;
    guint stop = 0;

    for (const gchar* p = text; *p; ++p) {
        if (strchr ("}])>", *p)) inside = FALSE;
        if (!inside) g_string_append_c (snippet, *p);
        if (!inside && strchr ("{[(<", *p)) {
            g_string_append_printf (snippet, "$%u", ++stop);
            inside = TRUE;
        }
    }
    if (environment) {
        gchar* tab = gtk_source_view_get_insert_spaces_instead_of_tabs (view)
            ? g_strnfill (gtk_source_view_get_tab_width (view), ' ')
            : g_strdup ("\t");
        g_string_append_printf (snippet, "\n%s%s$%u\n%s\\end{%s}", indent, tab,
                                ++stop, indent, environment);
        g_free (tab);
    }
    if (stop) g_string_append (snippet, "$0");
    return g_string_free (snippet, FALSE);
}

/*Replace the name at cursor with the chosen command, and add its arguments
unless they are there already.*/
static gboolean command_activate (GtkSourceCompletionProvider* provider,
        GtkSourceCompletionProposal* proposal, GtkTextIter* cursor) {
    GtkTextBuffer* buffer = gtk_text_iter_get_buffer (cursor);
    GuEditor* ec = find_editor (cursor);
    GtkTextIter from, to;
    GuName name;
    gchar *text, *chosen, *indent;
    gchar *environment = NULL, *snippet = NULL;
    gsize length = 0;
    gboolean keep = FALSE;

    if (!ec || !find_name (cursor, &name)) return TRUE;
    text = gtk_source_completion_proposal_get_text (proposal);
    length = 1 + name_length (text);
    if (g_str_has_prefix (text, "\\begin{"))
        environment = g_strndup (text + 7, length - 7); // 7 = "\begin{"
    keep = name.ended && name.environment == (environment != NULL);
    if (!keep) {
        name.end = *cursor;
        /*The star or the closing brace belongs to the name here.*/
        if (text[length] == '*' || environment) ++length;
    } else if (!environment && text[length] == '*') {
        /*The star that is there already is kept, or one is added.*/
        if (gtk_text_iter_get_char (&name.end) == '*')
            gtk_text_iter_forward_char (&name.end);
        ++length;
    }
    chosen = g_strndup (text + 1, length - 1);

    from = *cursor;
    gtk_text_iter_set_line_offset (&from, 0);
    to = from;
    while (gtk_text_iter_get_char (&to) == ' '
            || gtk_text_iter_get_char (&to) == '\t')
        gtk_text_iter_forward_char (&to);
    indent = gtk_text_iter_get_slice (&from, &to);

    gtk_text_buffer_begin_user_action (buffer);
    replace_around (cursor, &name.start, &name.end, chosen);
    if (!keep) {
        snippet = arguments_snippet (text + length, environment, indent,
                                     ec->view);
        if (*snippet) snippets_insert (gummi_get_snippets (), ec, snippet);
    }
    gtk_text_buffer_end_user_action (buffer);

    gtk_text_buffer_get_iter_at_mark (buffer, cursor,
                                      gtk_text_buffer_get_insert (buffer));
    /*The popup closes after this returns, and only then can it open again.*/
    if (completion_in_reference (cursor))
        gdk_threads_add_idle_full (G_PRIORITY_DEFAULT_IDLE, show_references,
                                   g_object_ref (ec->view), g_object_unref);
    g_free (snippet);
    g_free (indent);
    g_free (chosen);
    g_free (environment);
    g_free (text);
    return TRUE;
}

static void command_iface_init (GtkSourceCompletionProviderIface* iface) {
    iface->get_name = command_get_name;
    iface->get_interactive_delay = provider_get_delay;
    iface->match = command_match;
    iface->get_start_iter = command_get_start;
    iface->populate = command_populate;
    iface->activate_proposal = command_activate;
}

G_DEFINE_TYPE_WITH_CODE (GuCommandProvider, gu_command_provider, G_TYPE_OBJECT,
        G_IMPLEMENT_INTERFACE (GTK_SOURCE_TYPE_COMPLETION_PROVIDER,
                               command_iface_init))

static void gu_command_provider_class_init (GuCommandProviderClass* klass) {
}

static void gu_command_provider_init (GuCommandProvider* provider) {
}

static void on_selection_moved (GuCommandProvider* provider) {
    provider->moved = TRUE;
}

/*Let Return end the line after a command typed in full, such as \item, which
the popup would otherwise take to choose that same command. A popup of labels
is left alone: the cursor is not in the name of a command then.*/
static gboolean on_return_pressed (GtkSourceView* view, GdkEventKey* event,
        GuCommandProvider* provider) {
    GtkTextBuffer* buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
    GtkTextIter cursor;

    if (event->keyval != GDK_KEY_Return || !provider->typed || provider->moved)
        return FALSE;
    gtk_text_buffer_get_iter_at_mark (buffer, &cursor,
                                      gtk_text_buffer_get_insert (buffer));
    if (find_name (&cursor, NULL))
        gtk_source_completion_hide (gtk_source_view_get_completion (view));
    return FALSE;
}

static void add_provider (GtkSourceCompletion* completion, gpointer provider) {
    GError* err = NULL;

    if (!gtk_source_completion_add_provider (completion, provider, &err)) {
        slog (L_WARNING, "Cannot complete: %s\n", err->message);
        g_error_free (err);
    }
    g_object_unref (provider); // the completion holds its own reference
}

void completion_attach (GtkSourceView* view) {
    GuCommandProvider* commands = g_object_new (GU_TYPE_COMMAND_PROVIDER, NULL);
    GtkSourceCompletion* completion = NULL;

    /*Before the view makes its completion, so that this handler comes first.*/
    g_signal_connect_object (view, "key-press-event",
                             G_CALLBACK (on_return_pressed), commands, 0);
    completion = gtk_source_view_get_completion (view);
    g_signal_connect_object (completion, "move-cursor",
                             G_CALLBACK (on_selection_moved), commands,
                             G_CONNECT_SWAPPED);
    g_signal_connect_object (completion, "move-page",
                             G_CALLBACK (on_selection_moved), commands,
                             G_CONNECT_SWAPPED);
    add_provider (completion, g_object_new (GU_TYPE_LABEL_PROVIDER, NULL));
    add_provider (completion, commands);
    /*Only one of the providers has proposals at a time, and its header would
    stand above every list.*/
    g_object_set (completion, "show-headers", FALSE, NULL);
}

/*GtkSourceView 4.8.4 destroys the popup's info window before the popup, whose
transient parent it then copies to the info window, and GTK logs a critical
warning for each tab closed after its popup was shown. Without a parent there
is nothing to copy. The popup is reached as a window attached to view because
GtkSourceCompletion has no accessor for it.*/
void completion_detach (GtkSourceView* view) {
    GList* windows = gtk_window_list_toplevels ();

    for (GList* l = windows; l; l = l->next)
        if (gtk_window_get_attached_to (l->data) == GTK_WIDGET (view))
            gtk_window_set_transient_for (l->data, NULL);
    g_list_free (windows);
}
