/**
 * @file   biblio.c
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

#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <string.h>
#include <sys/stat.h>

#include "biblio.h"
#include "constants.h"
#include "environment.h"
#include "latex.h"
#include "utils.h"


extern GuEditor* ec;

GuBiblio* biblio_init (GtkBuilder* builder) {
    g_return_val_if_fail (GTK_IS_BUILDER (builder), NULL);

    GuBiblio* b = g_new0 (GuBiblio, 1);
    b->progressbar =
        GTK_PROGRESS_BAR (gtk_builder_get_object (builder, "bibprogressbar"));
    b->progressval = 0.0;

    b->list_biblios =
        GTK_LIST_STORE (gtk_builder_get_object (builder, "list_biblios"));
    b->filenm_label =
        GTK_LABEL (gtk_builder_get_object (builder, "bibfilenm"));
    b->refnr_label =
        GTK_LABEL (gtk_builder_get_object (builder, "bibrefnr"));
    b->list_filter =
        GTK_ENTRY (gtk_builder_get_object (builder, "biblio_filter"));
    b->biblio_treeview =
        GTK_TREE_VIEW (gtk_builder_get_object (builder, "bibtreeview"));

    return b;
}

/*Return a copy of text without its comments, whose lines keep their numbers.

A \% is a percent sign, but the % in \\% starts a comment, so a backslash is
taken together with what follows it.*/
static gchar* strip_comments (const gchar* text) {
    GString* out = g_string_sized_new (strlen (text));

    while (*text) {
        if (*text == '%') {
            text += strcspn (text, "\n");
            continue;
        }
        if (*text == '\\' && text[1]) g_string_append_c (out, *text++);
        g_string_append_c (out, *text++);
    }
    return g_string_free (out, FALSE);
}

gchar** biblio_find_databases (const gchar* text, gint* line) {
    GPtrArray* files = g_ptr_array_new ();
    gchar* code = strip_comments (text);
    GRegex* regex = g_regex_new ("\\\\bibliography\\s*\\{([^}]+)\\}",
                                 G_REGEX_RAW, 0, NULL);
    GMatchInfo* match = NULL;

    if (line) *line = 0;
    g_regex_match (regex, code, 0, &match);
    while (g_match_info_matches (match)) {
        gchar* argument = g_match_info_fetch (match, 1);
        gchar** names = g_strsplit (argument, ",", -1);
        gint start = 0;

        g_match_info_fetch_pos (match, 0, &start, NULL);
        if (line && *line == 0) {
            *line = 1;
            for (gint i = 0; i < start; ++i) *line += (code[i] == '\n');
        }
        for (gchar** name = names; *name; ++name) {
            g_strstrip (*name);
            /*#1 is a parameter in the definition of a macro.*/
            if (**name == '\0' || strchr (*name, '#')) continue;
            g_ptr_array_add (files, g_str_has_suffix (*name, ".bib")
                    ? g_strdup (*name) : g_strconcat (*name, ".bib", NULL));
        }
        g_strfreev (names);
        g_free (argument);
        g_match_info_next (match, NULL);
    }
    g_match_info_free (match);
    g_regex_unref (regex);
    g_free (code);
    g_ptr_array_add (files, NULL);
    return (gchar**) g_ptr_array_free (files, FALSE);
}

gboolean biblio_update (GuBiblio* bc, GuEditor* ec) {
    gchar* text = editor_grab_buffer (ec);
    gchar** files = biblio_find_databases (text, NULL);
    gchar* dir = ec->filename ? g_path_get_dirname (ec->filename) : NULL;
    GPtrArray* paths = g_ptr_array_new_with_free_func (g_free);
    GString* state = g_string_new (NULL);
    GString* label = g_string_new (NULL);
    gboolean found = FALSE;

    for (gchar** file = files; *file; ++file) {
        GStatBuf now;
        gchar* name = g_path_get_basename (*file);
        /*A document never saved has no directory for a relative name.*/
        gchar* path = (dir || g_path_is_absolute (*file))
                ? g_canonicalize_filename (*file, dir) : NULL;
        gboolean exists = path && g_stat (path, &now) == 0
                && S_ISREG (now.st_mode);

        if (label->len) g_string_append (label, ", ");
        if (exists) {
            g_string_append (label, name);
            g_string_append_printf (state, "%s %ld.%09ld %ld\n", path,
                    (long) now.st_mtim.tv_sec, (long) now.st_mtim.tv_nsec,
                    (long) now.st_size);
            g_ptr_array_add (paths, g_strdup (path));
            found = TRUE;
        } else {
            g_string_append_printf (label, _("%s (missing)"), name);
            g_string_append_printf (state, "%s missing\n", *file);
        }
        g_free (path);
        g_free (name);
    }

    /*Filled again only after a change, which keeps the selected entry and the
    place in the list through a compile.*/
    if (!bc->state || !STR_EQU (bc->state, state->str)) {
        gint number = 0;
        gchar* count = NULL;

        gtk_list_store_clear (bc->list_biblios);
        for (guint i = 0; i < paths->len; ++i) {
            gchar* content = NULL;
            if (g_file_get_contents (g_ptr_array_index (paths, i), &content,
                                     NULL, NULL)) {
                gchar* valid = g_utf8_make_valid (content, -1);
                number += biblio_parse_entries (bc, valid);
                g_free (valid);
                g_free (content);
            }
        }
        count = found ? g_strdup_printf ("%d", number) : g_strdup (_("N/A"));
        gtk_label_set_text (bc->filenm_label,
                            label->len ? label->str : _("none"));
        gtk_label_set_text (bc->refnr_label, count);
        gtk_widget_set_sensitive (GTK_WIDGET (bc->list_filter), found);
        g_free (count);
        g_free (bc->state);
        bc->state = g_strdup (state->str);
    }
    g_string_free (label, TRUE);
    g_string_free (state, TRUE);
    g_ptr_array_free (paths, TRUE);
    g_free (dir);
    g_strfreev (files);
    g_free (text);
    return found;
}

gboolean biblio_compile_bibliography (GuBiblio* bc, GuEditor* ec) {
    gchar* dirname = g_path_get_dirname (ec->workfile);
    gchar* auxname = NULL;

    if (ec->filename) {
        auxname = g_strdup (ec->pdffile);
        auxname[strlen (auxname) -4] = 0;
    } else
        auxname = g_strdup (ec->fdname);

    if (g_find_program_in_path ("bibtex")) {
        gboolean success = FALSE;
        char* command = g_strdup_printf ("%s bibtex \"%s\"",
                                         C_TEXSEC, auxname);

        g_free (auxname);
        latex_update_workfile (ec);
        latex_update_auxfile (ec);
        Tuple2 res = utils_popen_r (command, dirname);
        gtk_widget_set_tooltip_text (GTK_WIDGET (bc->progressbar),
                (gchar*)res.second);
        g_free (command);
        g_free (dirname);
        success = ! (strstr ((gchar*)res.second, "Database file #1") == NULL);
        g_free (res.second);
        return success;
    }
    slog (L_WARNING, "bibtex command is not present or executable.\n");
    g_free (auxname);
    g_free (dirname);
    return FALSE;
}

int biblio_parse_entries (GuBiblio* bc, gchar *bib_content) {
    int entry_total = 0;

    GtkTreeIter iter;
    GRegex* regex_entry;
    GRegex* subregex_ident;
    GRegex* subregex_title;
    GRegex* subregex_author;
    GRegex* subregex_year;
    GRegex* regex_formatting;

    gchar* author_out = NULL;
    gchar* title_out = NULL;

    GMatchInfo *match_entry;

    regex_entry = g_regex_new (
        "(@article|@book|@booklet|@conference|@inbook|@incollection|"
        "@inproceedings|@manual|@mastersthesis|@misc|@phdthesis|"
        "@proceedings|@techreport|@unpublished)([^@]*)",
        (G_REGEX_CASELESS | G_REGEX_DOTALL), 0, NULL);

    /*The first brace: an entry on one line has others behind it.*/
    subregex_ident = g_regex_new ("@[^{]+{\\s*([^,\\s]+)\\s*,", 0, 0, NULL);
    subregex_title = g_regex_new
		("[^book]title[\\s]*=[\\s]*(.*)", G_REGEX_CASELESS, 0, NULL);
    subregex_author = g_regex_new
		("author[\\s]*=[\\s]*(.*)", G_REGEX_CASELESS, 0, NULL);
    subregex_year = g_regex_new
		("year[\\s]*=[\\s]*[{|\"]?([1|2][0-9]{3})", G_REGEX_CASELESS, 0, NULL);
    regex_formatting = g_regex_new ("[{|}|\"|,|\\$]", 0, 0, NULL);


    g_regex_match (regex_entry, bib_content, 0, &match_entry);

    while (g_match_info_matches (match_entry)) {

        gchar *entry = g_match_info_fetch (match_entry, 0);

        gchar **ident_res = g_regex_split (subregex_ident, entry, 0);
        gchar **title_res = g_regex_split (subregex_title, entry, 0);
        gchar **author_res = g_regex_split (subregex_author, entry, 0);
        gchar **year_res = g_regex_split (subregex_year, entry, 0);

        if (author_res[1])
            author_out = g_regex_replace (regex_formatting, author_res[1],
                                         -1, 0, "", 0, 0);
        else author_out = NULL;

        if (title_res[1])
            title_out = g_regex_replace (regex_formatting, title_res[1],
                                         -1, 0, "", 0, 0);
        else title_out = NULL;

        gtk_list_store_append (bc->list_biblios, &iter);
        gtk_list_store_set (bc->list_biblios, &iter, 0, ident_res[1],
                                                    1, title_out,
                                                    2, author_out,
                                                    3, year_res[1], -1);
        g_free (author_out);
        g_free (title_out);
        g_strfreev (ident_res);
        g_strfreev (title_res);
        g_strfreev (author_res);
        g_strfreev (year_res);
        g_free (entry);
        ++entry_total;

        g_match_info_next (match_entry, NULL);
    }
    g_match_info_free (match_entry);
    g_regex_unref (regex_entry);
    g_regex_unref (subregex_ident);
    g_regex_unref (subregex_title);
    g_regex_unref (subregex_author);
    g_regex_unref (subregex_year);
    g_regex_unref (regex_formatting);

    return entry_total;
}
