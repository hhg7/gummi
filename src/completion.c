/**
 * @file    completion.c
 * @brief   complete labels in \ref{} and its relatives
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

#include <string.h>

#include <gtksourceview/gtksource.h>

#include "environment.h"
#include "utils.h"

#define N_(T) T // marks T for translation; _() translates it when shown

/*Completion of labels, on GtkSourceView's own completion popup.

The popup asks the provider below for proposals at every character typed inside
the braces of a reference command. The provider then reads the labels afresh
from the text of the open tabs and from the files it names with \input, so
that a label can be referred to before the document is saved or compiled.*/

/*Commands whose argument is one label, in which a comma is a character like
any other. A starred form is recognized too, here and in list_commands.*/
static const gchar* const reference_commands[] = {
    "ref", "eqref", "pageref", "nameref", "autoref", "subref", // LaTeX, hyperref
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

/*Longest caption or title shown beside a label, in characters. A judgment:
enough to recognize a caption by, without a popup wider than the editor.*/
#define LABEL_TEXT_MAX 60

typedef struct {
    const gchar* name;
    const gchar* kind; // what to call it in the popup, untranslated
} GuKind;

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
    { "equation", N_("Equation") }, { "subequations", N_("Equation") },
    { "align", N_("Equation") }, { "alignat", N_("Equation") },
    { "flalign", N_("Equation") }, { "gather", N_("Equation") },
    { "multline", N_("Equation") }, { "eqnarray", N_("Equation") },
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

typedef struct {
    gchar* name;
    const gchar* kind; // NULL for a label before any section
    gchar* text; // caption or title, NULL = none
    guint env; // id of the environment that gave the kind, 0 = none
} GuLabel;

typedef struct {
    gchar* name; // without the star
    const gchar* kind; // NULL for an environment not in environment_kinds
    gchar* text; // its last caption, NULL = none so far
    guint id;
} GuEnvironment;

/*The state of reading one document: its own text and what it inputs.*/
typedef struct {
    GPtrArray* labels; // GuLabel, in document order
    GHashTable* names; // names in labels, which owns them
    GHashTable* files; // canonical paths read, so that each is read once
    GPtrArray* envs; // GuEnvironment, the innermost last
    guint env_count; // environments opened so far
    const gchar* section_kind; // NULL before the first section
    gchar* section;
    gchar* dir; // where \input looks, NULL for a document never saved
    guint depth; // 0 in the document itself, 1 in a file it inputs, ...
    gboolean complete; // the document has a \documentclass of its own
} GuScan;

static void scan_text (GuScan* scan, const gchar* text);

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

/*Return LaTeX text as it would roughly read on the page, on one line and cut
to LABEL_TEXT_MAX, or NULL if nothing is left. Math is kept as written.*/
static gchar* plain_text (const gchar* p) {
    GString* out = g_string_new (NULL);
    gboolean math = FALSE;
    gchar* text = NULL;

    while (*p) {
        if (*p == '%') {
            p = skip_line (p);
        } else if (*p == '\\' && math) {
            g_string_append_c (out, *p++);
            if (*p) g_string_append_c (out, *p++);
        } else if (*p == '\\' && g_ascii_isalpha (p[1])) {
            const gchar* name = ++p;
            gsize length = 0;

            while (g_ascii_isalpha (*p)) ++p;
            length = p - name;
            if (*p == '*') ++p;
            skip_option (&p);
            if (length == 5 && strncmp (name, "label", 5) == 0)
                g_free (read_argument (&p, '{', '}'));
            /*A command without an argument is mostly a symbol or a logo, such
            as \LaTeX, and its name stands for it.*/
            else if (*p != '{')
                g_string_append_len (out, name, length);
        } else if (*p == '\\') {
            ++p;
            if (*p && strchr ("%&_#${}", *p))
                g_string_append_c (out, *p);
            else if (*p && !strchr ("'`\"^~=.-/", *p)) // accents and hyphens
                g_string_append_c (out, ' ');
            /*A character of more than one byte is not an escape.*/
            if (*p && !(*p & 0x80)) ++p;
        } else if (*p == '~' || g_ascii_isspace (*p)) {
            if (out->len && out->str[out->len - 1] != ' ')
                g_string_append_c (out, ' ');
            ++p;
        } else if (!math && (*p == '{' || *p == '}')) {
            ++p;
        } else {
            if (*p == '$') math = !math;
            g_string_append_c (out, *p++);
        }
    }
    text = g_strstrip (g_string_free (out, FALSE));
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
    label->text = g_strdup (env ? env->text : scan->section);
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

/*Return the canonical path of ec's file, or NULL if it has none.*/
static gchar* editor_path (GuEditor* ec) {
    return ec->filename ? g_canonicalize_filename (ec->filename, NULL) : NULL;
}

/*Return the text of the file at path, or NULL if there is none. A file open in
a tab is taken from there, with its unsaved edits.*/
static gchar* read_source (const gchar* path) {
    gchar* data = NULL;
    gchar* text = NULL;

    for (GList* l = gummi_get_all_tabs (); l; l = l->next) {
        GuEditor* ec = GU_TAB_CONTEXT (l->data)->editor;
        gchar* open = editor_path (ec);
        gboolean same = STR_EQU (open, path);

        g_free (open);
        if (same) return editor_grab_buffer (ec);
    }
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
            g_hash_table_add (scan->files, g_strdup (path));
            ++scan->depth;
            scan_text (scan, text);
            --scan->depth;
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
        scan_open_environment (scan, argument);
        env = g_ptr_array_index (scan->envs, scan->envs->len - 1);
        if (STR_EQU (env->name, "lstlisting")) {
            gchar* options = read_argument (&p, '[', ']');
            if (options) scan_listing_options (scan, options);
            g_free (options);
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
    } else if (STR_EQU (name, "lstinputlisting")) {
        if ((argument = read_argument (&p, '[', ']'))) {
            scan_open_environment (scan, "lstlisting");
            scan_listing_options (scan, argument);
            scan_close_environment (scan, "lstlisting");
        }
    } else if (STR_EQU (name, "documentclass")) {
        skip_option (&p);
        argument = read_argument (&p, '{', '}');
        /*The subfiles class marks a part of another document.*/
        if (scan->depth == 0 && !STR_EQU (argument, "subfiles"))
            scan->complete = TRUE;
    } else if (STR_EQU (name, "verb") || STR_EQU (name, "lstinline")) {
        const gchar* end = NULL;

        if (STR_EQU (name, "lstinline")) skip_option (&p);
        if (*p && *p != '\n' && *p != '{') end = strchr (p + 1, *p);
        if (end && end < skip_line (p)) p = end + 1;
    } else if (STR_EQU (name, "endinput")) {
        p += strlen (p);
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
            if (*p) ++p;
            continue;
        }
        name = g_strndup (start, p - start);
        if (*p == '*') ++p;
        p = scan_command (scan, name, p);
        g_free (name);
    }
}

/*Read the document in ec and the files it inputs. Free with scan_free().*/
static GuScan* scan_editor (GuEditor* ec) {
    GuScan* scan = g_new0 (GuScan, 1);
    gchar* path = editor_path (ec);
    gchar* text = editor_grab_buffer (ec);

    scan->labels = g_ptr_array_new_with_free_func (label_free);
    scan->names = g_hash_table_new (g_str_hash, g_str_equal);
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
    g_hash_table_destroy (scan->files);
    g_ptr_array_free (scan->labels, TRUE);
    g_ptr_array_free (scan->envs, TRUE);
    g_free (scan->section);
    g_free (scan->dir);
    g_free (scan);
}

/*Read the labels that the document in ec can refer to.

A document with a \documentclass has its own labels and those of its inputs. A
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
            for (guint i = 0; i < more->labels->len; ++i) {
                GuLabel* label = g_ptr_array_index (more->labels, i);
                GuLabel* copy = NULL;

                if (g_hash_table_contains (scan->names, label->name)) continue;
                copy = g_new0 (GuLabel, 1);
                copy->name = g_strdup (label->name);
                copy->kind = label->kind;
                copy->text = g_strdup (label->text);
                g_ptr_array_add (scan->labels, copy);
                g_hash_table_add (scan->names, copy->name);
            }
        }
        scan_free (more);
    }
    g_free (path);
    return scan;
}

/*Find the label that cursor is in, in the braces of a reference command on the
same line. start and end, unless NULL, receive its bounds. end is cursor itself
unless a brace, or a comma in a list, ends the label: other text after the
cursor was there before the command and is not part of it.*/
static gboolean find_reference (const GtkTextIter* cursor, GtkTextIter* start,
        GtkTextIter* end) {
    GtkTextIter from = *cursor;
    gchar* line = NULL;
    gchar *key, *command, *p;
    gboolean found = FALSE;
    gboolean list = FALSE;

    gtk_text_iter_set_line_offset (&from, 0);
    line = gtk_text_iter_get_slice (&from, cursor);

    key = line + strlen (line);
    while (key > line && !strchr ("{}\\%", key[-1])) --key;
    if (key == line || key[-1] != '{') goto cleanup;

    p = key - 1;
    if (p > line && p[-1] == '*') --p;
    *p = '\0';
    while (p > line && g_ascii_isalpha (p[-1])) --p;
    command = p;
    list = g_strv_contains (list_commands, command);
    if (!list && !g_strv_contains (reference_commands, command)) goto cleanup;
    while (p > line && p[-1] == '\\') --p;
    /*An even number of backslashes is line breaks followed by plain text.*/
    found = (command - p) % 2 == 1;

    if (found && start) {
        if (list && (p = strrchr (key, ','))) key = p + 1;
        key += strspn (key, " \t");
        *start = *cursor;
        gtk_text_iter_backward_chars (start, g_utf8_strlen (key, -1));
    }
    if (found && end) {
        gunichar c = 0;

        *end = *cursor;
        while ((c = gtk_text_iter_get_char (end)) && !g_unichar_isspace (c)
                && !(c < 0x80 && strchr ("{}\\%", (gchar) c))
                && !(list && c == ','))
            gtk_text_iter_forward_char (end);
        if (c != '}' && !(list && c == ',')) *end = *cursor;
    }

cleanup:
    g_free (line);
    return found;
}

gboolean completion_in_reference (const GtkTextIter* cursor) {
    return find_reference (cursor, NULL, NULL);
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
        && find_reference (&cursor, NULL, NULL);
}

static gboolean provider_get_start (GtkSourceCompletionProvider* provider,
        GtkSourceCompletionContext* context,
        GtkSourceCompletionProposal* proposal, GtkTextIter* start) {
    GtkTextIter cursor;

    return gtk_source_completion_context_get_iter (context, &cursor)
        && find_reference (&cursor, start, NULL);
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
    else
        markup = g_markup_escape_text (label->name, -1);
    gtk_source_completion_item_set_markup (item, markup);
    gtk_source_completion_item_set_text (item, label->name);
    g_free (markup);
    return item;
}

/*Propose the labels that contain what has been typed, in any case: first those
that start with it, then the others, each in document order.*/
static void provider_populate (GtkSourceCompletionProvider* provider,
        GtkSourceCompletionContext* context) {
    GList* first = NULL;
    GList* others = NULL;
    GtkTextIter cursor, start;
    GuEditor* ec = NULL;
    GuScan* scan = NULL;
    gchar *key, *folded;

    /*The provider holds no pointer to its editor, which editor_destroy() frees
    before the view and its completion go.*/
    if (gtk_source_completion_context_get_iter (context, &cursor)
            && find_reference (&cursor, &start, NULL)) {
        for (GList* l = gummi_get_all_tabs (); l; l = l->next) {
            GuEditor* tab = GU_TAB_CONTEXT (l->data)->editor;
            if (GTK_TEXT_BUFFER (tab->buffer)
                    == gtk_text_iter_get_buffer (&cursor)) ec = tab;
        }
    }
    if (!ec) {
        gtk_source_completion_context_add_proposals (context, provider, NULL,
                                                     TRUE);
        return;
    }

    key = gtk_text_iter_get_slice (&start, &cursor);
    folded = g_utf8_casefold (key, -1);
    scan = scan_document (ec);
    for (guint i = scan->labels->len; i > 0; --i) {
        GuLabel* label = g_ptr_array_index (scan->labels, i - 1);
        gchar* name = g_utf8_casefold (label->name, -1);

        if (g_str_has_prefix (name, folded))
            first = g_list_prepend (first, proposal_new (label));
        else if (strstr (name, folded))
            others = g_list_prepend (others, proposal_new (label));
        g_free (name);
    }
    first = g_list_concat (first, others);

    /*A label typed in full needs no popup, which would take the next Return.*/
    if (first && !first->next) {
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

/*Replace the label at cursor with the chosen one.

The new text goes in at the cursor, as typing would, before the old is deleted.
Deleting first would collapse the marks of a snippet's placeholder around the
label, and the new text would land outside them.*/
static gboolean provider_activate (GtkSourceCompletionProvider* provider,
        GtkSourceCompletionProposal* proposal, GtkTextIter* cursor) {
    GtkTextBuffer* buffer = gtk_text_iter_get_buffer (cursor);
    GtkTextIter start, end;
    gint from, at, to, length;
    gchar* name = NULL;

    if (!find_reference (cursor, &start, &end)) return TRUE;
    name = gtk_source_completion_proposal_get_text (proposal);
    length = g_utf8_strlen (name, -1);
    from = gtk_text_iter_get_offset (&start);
    at = gtk_text_iter_get_offset (cursor);
    to = gtk_text_iter_get_offset (&end);

    gtk_text_buffer_begin_user_action (buffer);
    gtk_text_buffer_insert (buffer, cursor, name, -1);
    gtk_text_buffer_get_iter_at_offset (buffer, &start, at + length);
    gtk_text_buffer_get_iter_at_offset (buffer, &end, to + length);
    gtk_text_buffer_delete (buffer, &start, &end);
    gtk_text_buffer_get_iter_at_offset (buffer, &start, from);
    gtk_text_buffer_get_iter_at_offset (buffer, &end, at);
    gtk_text_buffer_delete (buffer, &start, &end);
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

void completion_attach (GtkSourceView* view) {
    GtkSourceCompletion* completion = gtk_source_view_get_completion (view);
    GuLabelProvider* provider = g_object_new (GU_TYPE_LABEL_PROVIDER, NULL);
    GError* err = NULL;

    if (!gtk_source_completion_add_provider (completion,
            GTK_SOURCE_COMPLETION_PROVIDER (provider), &err)) {
        slog (L_WARNING, "Cannot complete labels: %s\n", err->message);
        g_error_free (err);
    }
    /*The header would name the only provider above every list.*/
    g_object_set (completion, "show-headers", FALSE, NULL);
    g_object_unref (provider); // the completion holds its own reference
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
