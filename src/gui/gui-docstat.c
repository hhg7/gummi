/**
 * @file   gui-docstat.c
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

/*The Document statistics window: the totals of the active document and a tree of
the words in each of its sections. Its widgets are in gummi.glade.*/

#include <glib.h>
#include <gtk/gtk.h>

#include "docstat.h"
#include "editor.h"
#include "environment.h"
#include "external.h"
#include "utils.h"

#include "gui-main.h"

extern Gummi* gummi;
extern GummiGui* gui;

/*Columns of docstat_store.*/
enum {
    COLUMN_TITLE = 0, // string
    COLUMN_WORDS,     // string, since it is blank while texcount runs
    COLUMN_WEIGHT     // int, a PangoWeight
};

/*The label that shows each total, by GuDocStatTotal.*/
static const gchar* const total_labels[DOCSTAT_N_TOTALS] = {
    [DOCSTAT_WORDS_TEXT] = "stats_words",
    [DOCSTAT_WORDS_HEADERS] = "stats_head",
    [DOCSTAT_WORDS_CAPTIONS] = "stats_float",
    [DOCSTAT_N_HEADERS] = "stats_nrhead",
    [DOCSTAT_N_FLOATS] = "stats_nrfloat",
    [DOCSTAT_N_MATH] = "stats_nrmath"
};

/*The count that the window waits for, NULL = none.*/
static GCancellable* counting = NULL;

static void stop_counting (void) {
    if (counting) g_cancellable_cancel (counting);
    g_clear_object (&counting);
}

/*Add a row under parent, NULL = at the top level, and set row to it. words < 0
leaves the count blank.*/
static void add_row (GtkTreeStore* store, GtkTreeIter* row, GtkTreeIter* parent,
                     const gchar* title, gint words, PangoWeight weight) {
    gchar* count = words < 0 ? NULL : g_strdup_printf ("%d", words);

    gtk_tree_store_insert_with_values (store, row, parent, -1,
                                       COLUMN_TITLE, title,
                                       COLUMN_WORDS, count,
                                       COLUMN_WEIGHT, weight, -1);
    g_free (count);
}

/*Return what to call a section whose title is blank, or which texcount did not
report: it finds none that is wrapped, and docstat.c unwraps those in the editor
but not those in the files that the document inputs.*/
static const gchar* untitled (GuDocStatLevel level) {
    switch (level) {
        case DOCSTAT_TOP: return _("Before the first heading");
        case DOCSTAT_PART: return _("Part");
        case DOCSTAT_CHAPTER: return _("Chapter");
        case DOCSTAT_SECTION: return _("Section");
        case DOCSTAT_SUBSECTION: return _("Subsection");
        case DOCSTAT_BREAK: break;
    }
    return _("Untitled");
}

/*Show stat, or, if it is NULL, message in place of the sections.*/
static void show_stat (const GuDocStat* stat, const gchar* message) {
    GtkTreeStore* store = GTK_TREE_STORE (
            gtk_builder_get_object (gui->builder, "docstat_store"));
    GtkTreeIter rows[DOCSTAT_BREAK + 1]; // the last row of each level
    gboolean open[DOCSTAT_BREAK + 1] = { FALSE }; // whether it can get children
    GtkTreeIter row;

    for (guint i = 0; i < DOCSTAT_N_TOTALS; ++i) {
        gchar* text = stat && stat->totals[i] >= 0
                          ? g_strdup_printf ("%d", stat->totals[i])
                          : g_strdup ("\xe2\x80\x93"); // an en dash
        gtk_label_set_text (GTK_LABEL (gtk_builder_get_object (
                                gui->builder, total_labels[i])), text);
        g_free (text);
    }

    gtk_tree_store_clear (store);
    if (!stat) {
        add_row (store, &row, NULL, message, -1, PANGO_WEIGHT_NORMAL);
        return;
    }

    add_row (store, &row, NULL, _("Whole document"),
             stat->totals[DOCSTAT_WORDS_TEXT], PANGO_WEIGHT_BOLD);
    for (guint i = 0; i < stat->sections->len; ++i) {
        const GuDocStatSection* section = g_ptr_array_index (stat->sections, i);
        const GuDocStatLevel level = section->level;
        GtkTreeIter* parent = NULL;

        /*A document can skip levels, so the parent is the nearest one above.*/
        for (guint j = DOCSTAT_PART; j < level; ++j)
            if (open[j]) parent = &rows[j];
        for (guint j = level; j <= DOCSTAT_BREAK; ++j) open[j] = FALSE;
        add_row (store, &rows[level], parent,
                 section->title ? section->title : untitled (level),
                 section->words, PANGO_WEIGHT_NORMAL);
        open[level] = TRUE;
    }
    gtk_tree_view_expand_all (GTK_TREE_VIEW (
                gtk_builder_get_object (gui->builder, "docstat_view")));
}

/*user is the GCancellable of this count, owned.*/
static void on_counted (GObject* source, GAsyncResult* result, gpointer user) {
    GCancellable* cancellable = user;
    GError* error = NULL;
    GuDocStat* stat = docstat_count_finish (result, &error);

    /*GIO calls this without the GDK lock, which guards GTK from the compile
    thread.*/
    gdk_threads_enter ();
    if (cancellable == counting) {
        if (error) slog (L_ERROR, "texcount: %s\n", error->message);
        show_stat (stat, _("The words could not be counted."));
        stop_counting ();
    }
    gdk_threads_leave ();

    docstat_free (stat);
    g_clear_error (&error);
    g_object_unref (cancellable);
}

/*Document > Document Statistics and the toolbar's DocStat button.*/
G_MODULE_EXPORT
void on_menu_docstat_activate (GtkWidget *widget, void *user) {
    GuEditor* ec = g_active_editor;

    if (!external_exists ("texcount")) {
        slog (L_G_ERROR, "The 'texcount' utility could not be found.\n");
        return;
    }

    stop_counting ();
    counting = g_cancellable_new ();

    gtk_label_set_text (GTK_LABEL (gtk_builder_get_object (gui->builder,
                    "stats_filename")), tabmanagergui_get_labeltext (g_active_tab->page));
    show_stat (NULL, _("Counting\xe2\x80\xa6")); // an ellipsis
    gtk_window_present (GTK_WINDOW (gui->docstatswindow));

    /*The text in the editor, saved or not. The working file has it only as of
    the last compile.*/
    gchar* text = editor_grab_buffer (ec);
    gchar* dir = ec->filename ? g_path_get_dirname (ec->filename) : NULL;
    docstat_count_async (text, dir, counting, on_counted, g_object_ref (counting));
    g_free (text);
    g_free (dir);
}

G_MODULE_EXPORT
gboolean on_docstats_close_clicked (GtkWidget* widget, void* user) {
    stop_counting ();
    gtk_widget_hide (gui->docstatswindow);
    return TRUE;
}
