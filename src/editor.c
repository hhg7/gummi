/**
 * @file    editor.c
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


#include "editor.h"

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <gtksourceview/gtksource.h>
#include <gtkspell/gtkspell.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <unistd.h>

#include "completion.h"
#include "configfile.h"
#include "constants.h"
#include "environment.h"
#include "gui/gui-main.h"
#include "utils.h"

extern GummiGui* gui;

static void on_inserted_text(GtkTextBuffer *textbuffer,GtkTextIter *location,
                             gchar *text,gint len, gpointer user_data);
static void on_delete_range(GtkTextBuffer *textbuffer,GtkTextIter *start,
                             GtkTextIter *end, gpointer user_data);
static gboolean on_button_press_cb (GtkWidget* view, GdkEventButton* event,
                                    gpointer user);

const gchar style[][3][20] = {
    { "tool_left", "\\begin{flushleft}", "\\end{flushleft}"},
    { "tool_center", "\\begin{center}", "\\end{center}"},
    { "tool_right", "\\begin{flushright}", "\\end{flushright}"}
};

GuEditor* editor_new (GuMotion* mc) {
    static guint serials = 0; // editors created so far, on the main thread only
    GuEditor* ec = g_new0 (GuEditor, 1);

    ec->serial = ++serials;

    /* File related member initialization */
    ec->workfd = -1;
    ec->fdname = NULL;
    ec->filename = NULL;   /* current opened file name in workspace */
    ec->basename = NULL;   /* use this to form .dvi/.ps/.log etc. files */
    ec->pdffile = NULL;
    ec->workfile = NULL;
    ec->projfile = NULL;

    GtkSourceLanguageManager* manager = gtk_source_language_manager_new ();
    GtkSourceLanguage* lang = gtk_source_language_manager_get_language (manager,
            "latex");
    ec->buffer = gtk_source_buffer_new_with_language (lang);
    ec->view = GTK_SOURCE_VIEW (gtk_source_view_new_with_buffer (ec->buffer));
    ec->stylemanager = gtk_source_style_scheme_manager_get_default ();
    ec->errortag = gtk_text_tag_new ("error");
    ec->searchtag = gtk_text_tag_new ("search");
    ec->editortags = gtk_text_buffer_get_tag_table (ec_buffer);
    ec->replace_activated = FALSE;
    ec->term = NULL;

    ec->css = gtk_css_provider_new();

    /* Set source view style provider so we can use ec->css to set font later */
    GtkStyleContext* context = gtk_widget_get_style_context (GTK_WIDGET(ec->view));
    gtk_style_context_add_provider(context,
                                   GTK_STYLE_PROVIDER(ec->css),
                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

    gtk_source_view_set_tab_width
        (ec->view, config_get_integer ("Editor", "tabwidth"));
    gtk_source_view_set_insert_spaces_instead_of_tabs
        (ec->view, config_get_boolean ("Editor", "spaces_instof_tabs"));
    gtk_source_view_set_auto_indent
        (ec->view, config_get_boolean ("Editor", "autoindentation"));

    if (config_get_boolean ("Editor", "spelling"))
        editor_activate_spellchecking (ec, TRUE);

    editor_sourceview_config (ec);
    gtk_text_buffer_set_modified (ec_buffer, FALSE);

    /*Before on_key_press_cb() is connected, so that Tab and Return reach an
    open completion popup before Gummi's snippets.*/
    completion_attach (ec->view);

    /* Register motion callback */
    ec->sigid[0] = g_signal_connect (ec->view, "key-press-event",
                G_CALLBACK (on_key_press_cb), mc);
    ec->sigid[1] = g_signal_connect (ec->view, "key-release-event",
                G_CALLBACK (on_key_release_cb), mc);
    ec->sigid[2] = g_signal_connect (ec->buffer, "changed",
                G_CALLBACK (check_preview_timer), NULL);

    ec->sigid[3] = g_signal_connect_after(ec->buffer, "insert-text",
                G_CALLBACK(on_inserted_text), ec);
    ec->sigid[4] = g_signal_connect_after(ec->buffer, "delete-range",
                G_CALLBACK(on_delete_range), ec);
    g_signal_connect (ec->buffer, "changed",
                G_CALLBACK (searchgui_count_soon), NULL);

    /*The handler reads the active editor, whichever editor changed. It needs no
    disconnecting in editor_destroy(), because an editor is no longer the
    active one when it is destroyed.*/
    g_signal_connect (ec->buffer, "notify::cursor-position",
                G_CALLBACK (statusbar_update_position), NULL);
    g_signal_connect (ec->view, "button-press-event",
                G_CALLBACK (on_button_press_cb), NULL);
    g_signal_connect (ec->view, "notify::overwrite",
                G_CALLBACK (statusbar_update_position), NULL);
    g_signal_connect (ec->view, "notify::tab-width",
                G_CALLBACK (statusbar_update_position), NULL);

    return ec;
}

void editor_destroy (GuEditor* ec) {
    gint i = 0;

    for (i = 0; i < 2; ++i) {
        if (g_signal_handler_is_connected (ec->view, ec->sigid[i])) {
            g_signal_handler_disconnect (ec->view, ec->sigid[i]);
        }
    }
    for (i = 2; i < 5; ++i) {
        if (g_signal_handler_is_connected (ec->buffer, ec->sigid[i])) {
            g_signal_handler_disconnect (ec->buffer, ec->sigid[i]);
        }
    }

    completion_detach (ec->view);
    editor_fileinfo_cleanup (ec);
    g_free (ec->term);
    g_free(ec);
}

/*Ctrl+click puts the cursor at the click and shows its place in the preview, as
Ctrl+click in the preview shows the place in the text.*/
static gboolean on_button_press_cb (GtkWidget* view, GdkEventButton* event,
        gpointer user) {
    GtkTextView* text = GTK_TEXT_VIEW (view);
    GtkTextIter iter;
    gint x, y;

    if (event->type != GDK_BUTTON_PRESS || event->button != GDK_BUTTON_PRIMARY
            || (event->state & gtk_accelerator_get_default_mod_mask ())
               != GDK_CONTROL_MASK
            || event->window != gtk_text_view_get_window (text, GTK_TEXT_WINDOW_TEXT))
        return FALSE;

    gtk_text_view_window_to_buffer_coords (text, GTK_TEXT_WINDOW_TEXT,
            (gint) event->x, (gint) event->y, &x, &y);
    gtk_text_view_get_iter_at_location (text, &iter, x, y);
    gtk_text_buffer_place_cursor (gtk_text_view_get_buffer (text), &iter);
    gtk_widget_grab_focus (view);
    previewgui_show_cursor (gui->previewgui);
    return TRUE;
}

static void on_inserted_text(GtkTextBuffer *textbuffer,GtkTextIter *location,
                             gchar *text,gint len, gpointer user_data) {

    if (location == NULL || user_data == NULL) {
        return;
    }
    GuEditor* e = GU_EDITOR(user_data);

    e->last_edit = *location;
    e->sync_to_last_edit = TRUE;
}

static void on_delete_range(GtkTextBuffer *textbuffer,GtkTextIter *start,
                             GtkTextIter *end, gpointer user_data) {

    if (start == NULL || user_data == NULL) {
        return;
    }
    GuEditor* e = GU_EDITOR(user_data);

    e->last_edit = *start;
    e->sync_to_last_edit = TRUE;
}

/*Watching the open file for changes by other programs.

Gummi used to notice another program's change only when saving. The monitor
below notices it as it happens and hands it to gui_check_disk_change(), which
offers to reload.*/

/*How long the file must stay quiet before it is compared with the stamp.

Each event restarts the timeout, so the several events of one write end in one
comparison. After CHANGED or CREATED the writer may still be writing, and the
comparison waits DISK_WRITING_MS for the CHANGES_DONE_HINT that ends the write;
the hint, or any other event, waits DISK_SETTLE_MS. Measured with GLib 2.88's
inotify backend on 2026-12-19:

- a write in place gives CHANGED at its first write and CHANGES_DONE_HINT when
  the writer closes the file, or 2 s after the last CHANGED if it keeps the
  file open, however long the writer pauses in between;
- a write by rename, as g_file_set_contents() and most editors do, gives
  DELETED, CREATED and CHANGES_DONE_HINT at once;
- a new file gives CREATED when it is opened and CHANGED with
  CHANGES_DONE_HINT when it is written and closed;
- deleting the file gives DELETED alone, and chmod or touch
  ATTRIBUTE_CHANGED alone, which the checksum then finds unchanged.

DISK_SETTLE_MS is a judgment, not a measurement: long enough to merge the
events of one write, short enough to feel immediate. DISK_WRITING_MS is
GLib's 2 s plus 1 s of headroom, for a writer that never closes the file or a
backend that sends no hint; a hint that does come replaces it at once.

These waits are a heuristic, not a guarantee that the writer has finished. A
writer that keeps the file open and pauses more than 2 s gets GLib's hint
during the pause, and Gummi may then offer to reload the file half-written; the
rest of the write raises another offer.*/
#define DISK_SETTLE_MS 300
#define DISK_WRITING_MS 3000

/*The stamp is a SHA-256 checksum of the file's bytes, not its modification
time, size and inode. Metadata misses a rewrite of the same length within one
timestamp tick, or by a tool that restores the time, and it reports chmod and
touch, which change no text, as changes. Gummi reads the file at each check
(a monitor event, a tab switch, focus returning, a save or an autosave); a
LaTeX source is small enough for that to go unnoticed.*/

/*Checksum of a file's bytes, as stamps hold it.*/
gchar* editor_disk_checksum (const gchar* data, gsize length) {
    return g_compute_checksum_for_data (G_CHECKSUM_SHA256,
                                        (const guchar*) data, length);
}

/*Read filename and checksum it into *sum, or set *sum to NULL if the file does
not exist. Returns FALSE, with *sum NULL, if it exists but cannot be read.*/
static gboolean disk_read_checksum (const gchar* filename, gchar** sum) {
    GError* err = NULL;
    gchar* data = NULL;
    gsize length = 0;
    gboolean absent = FALSE;

    *sum = NULL;
    if (!g_file_get_contents (filename, &data, &length, &err)) {
        absent = g_error_matches (err, G_FILE_ERROR, G_FILE_ERROR_NOENT)
              || g_error_matches (err, G_FILE_ERROR, G_FILE_ERROR_NOTDIR);
        g_error_free (err);
        return absent;
    }
    *sum = editor_disk_checksum (data, length);
    g_free (data);
    return TRUE;
}

/*Stamp ec with seen, the checksum of its file as Gummi read, wrote or showed
it, or as absent when seen is NULL.

A checksum of what Gummi read or showed, rather than of the file afterwards,
keeps a write that lands meanwhile unstamped, so that the next check reports
it.*/
void editor_disk_stamp_set (GuEditor* ec, const gchar* seen) {
    ec->disk_reload_failed = FALSE;
    g_free (ec->disk_sum);
    ec->disk_sum = g_strdup (seen);
}

/*Stamp ec with its file as it is now. A file that cannot be read leaves the
stamp as it was.*/
void editor_disk_stamp_update (GuEditor* ec) {
    gchar* now = NULL;

    if (ec->filename == NULL || !disk_read_checksum (ec->filename, &now))
        return;
    editor_disk_stamp_set (ec, now);
    g_free (now);
}

/*Compare filename on disk with the stamp. seen, unless NULL, receives the
checksum of the file read, newly allocated, when the result is DISK_CHANGED,
and NULL otherwise.*/
GuDiskState editor_disk_state (GuEditor* ec, gchar** seen) {
    GuDiskState state = DISK_SAME;
    gchar* now = NULL;

    if (seen) *seen = NULL;
    if (ec->filename == NULL) return DISK_SAME;
    if (!disk_read_checksum (ec->filename, &now)) return DISK_UNREADABLE;
    if (now == NULL)
        state = ec->disk_sum ? DISK_MISSING : DISK_SAME;
    else if (ec->disk_sum == NULL || !g_str_equal (now, ec->disk_sum))
        state = DISK_CHANGED;
    if (seen && state == DISK_CHANGED)
        *seen = now;
    else
        g_free (now);
    return state;
}

static gboolean on_disk_settled (gpointer user) {
    GuEditor* ec = GU_EDITOR (user);

    ec->disk_settle_id = 0;
    /*A background tab is checked when it is switched to.*/
    if (ec == gummi_get_active_editor ()) gui_check_disk_change ();
    return G_SOURCE_REMOVE;
}

/*Return the ms to wait after event until the write that raised it has ended.*/
guint editor_disk_wait (GFileMonitorEvent event) {
    return event == G_FILE_MONITOR_EVENT_CHANGED
            || event == G_FILE_MONITOR_EVENT_CREATED
            ? DISK_WRITING_MS : DISK_SETTLE_MS;
}

static void on_disk_monitor_changed (GFileMonitor* monitor, GFile* file,
        GFile* other, GFileMonitorEvent event, gpointer user) {
    GuEditor* ec = GU_EDITOR (user);

    /*The file has changed since a reload failed, perhaps by a chmod that makes
    it readable, so it is worth asking about again.*/
    ec->disk_reload_failed = FALSE;
    if (ec->disk_settle_id) g_source_remove (ec->disk_settle_id);
    /*gdk_threads_add_timeout(), not g_timeout_add(): on_disk_settled() may
    run a dialog, and gtk_dialog_run() releases and retakes the GDK lock, so
    it must be called with the lock held, as GTK's own handlers are. Under
    g_timeout_add() it returned holding the lock, and Gummi deadlocked on its
    next event.*/
    ec->disk_settle_id = gdk_threads_add_timeout (editor_disk_wait (event),
                                                  on_disk_settled, ec);
}

static void editor_disk_monitor_start (GuEditor* ec) {
    GError* err = NULL;
    GFile* file = g_file_new_for_path (ec->filename);

    ec->disk_monitor = g_file_monitor_file (file, G_FILE_MONITOR_NONE, NULL,
                                            &err);
    g_object_unref (file);
    if (ec->disk_monitor == NULL) {
        /*Gummi still checks for a change when saving.*/
        slog (L_WARNING, "Cannot watch %s for changes: %s\n", ec->filename,
              err->message);
        g_error_free (err);
        return;
    }
    g_signal_connect (ec->disk_monitor, "changed",
                      G_CALLBACK (on_disk_monitor_changed), ec);
}

static void editor_disk_monitor_stop (GuEditor* ec) {
    editor_disk_stamp_set (ec, NULL);
    if (ec->disk_settle_id) {
        g_source_remove (ec->disk_settle_id);
        ec->disk_settle_id = 0;
    }
    if (ec->disk_monitor) {
        g_file_monitor_cancel (ec->disk_monitor);
        g_object_unref (ec->disk_monitor);
        ec->disk_monitor = NULL;
    }
}

/* FileInfo:
 * When a TeX document includes materials from other files (image, documents,
 * bibliography ... etc), pdflatex will try to find those files under the
 * working directory if the include path is not absolute.
 * Before Gummi svn505, gummi copies the TeX file to a temporarily directory
 * and compile there, because of this, the included files can't be located if
 * the include path is not absolute. In svn505 we copy the TeX file to the
 * same directory as the original TeX document but named it as '.FILENAME.swp'.
 * Since pdflatex refuses to compile TeX files with '.' prefixed, we have to
 * set the environment variable 'openout_any=a'.
 *
 * For a newly created document, all files including the TeX file are stored
 * under the ~/.cache folder (freedesktop XDG standard). For files that are 
 * already saved, only the workfile is saved under DIRNAME (FILENAME). 
 * Other compilation-related files are located in the temp directory.
 *
 * P.S. pdflatex will automatically strip the suffix, so for a file named
 * FILE.tex under /absolute/path/:
 *
 * filename = /absolute/path/FILE.tex
 * workfile = /absolute/path/.FILE.tex.swp
 * pdffile = ~/cache/gummi/.FILE.tex.pdf
 */
void editor_fileinfo_update (GuEditor* ec, const gchar* filename) {

    // directory should exist, but if not create ~/.cache/gummi:
    if (!g_file_test (C_TMPDIR, G_FILE_TEST_IS_DIR)) {
            slog (L_WARNING, "gummi cache directory does not exist, creating..\n");
            g_mkdir_with_parents (C_TMPDIR, DIR_PERMS);
    }

    if (ec->workfd != -1)
        editor_fileinfo_cleanup (ec);

    ec->fdname = g_build_filename (C_TMPDIR, "gummi_XXXXXX", NULL);
    ec->workfd = g_mkstemp (ec->fdname);

    // This is required for Windows 7, but not for Linux. It may also
    // be the proper way for *nix, but I don't want to change this
    // crucial piece of code at this stage of development -alexander
    #ifdef WIN32
		close(ec->workfd);
	#endif

    if (filename) {
        gchar* fname = NULL;
        if (!g_path_is_absolute (filename)) {
            fname = g_strdup_printf ("%s%c%s", g_get_current_dir(),
                                     G_DIR_SEPARATOR, filename);
        } else {
            fname = g_strdup (filename);
        }

        gchar* base = g_path_get_basename (fname);
        gchar* dir = g_path_get_dirname (fname);
        ec->filename = g_strdup (fname);
        ec->basename = g_strdup_printf ("%s%c.%s", dir, G_DIR_SEPARATOR, base);
        ec->workfile = g_strdup_printf ("%s.swp", ec->basename);
        ec->pdffile =  g_strdup_printf ("%s%c.%s.pdf", C_TMPDIR,
                                       G_DIR_SEPARATOR, base);
        editor_disk_stamp_update (ec);
        editor_disk_monitor_start (ec);

        g_free (fname);
        g_free (base);
        g_free (dir);
    } else {
        ec->workfile = g_strdup (ec->fdname);
        ec->basename = g_strdup (ec->fdname);
        ec->pdffile =  g_strdup_printf ("%s.pdf", ec->fdname);
    }
}

void editor_fileinfo_cleanup (GuEditor* ec) {
    gchar* auxfile = NULL;
    gchar* logfile = NULL;
    gchar* syncfile = NULL;

    if (ec->filename) {
        gchar* dirname = g_path_get_dirname (ec->filename);
        gchar* basename = g_path_get_basename (ec->filename);
        auxfile = g_strdup_printf ("%s%c.%s.aux", C_TMPDIR,
                G_DIR_SEPARATOR, basename);
        logfile = g_strdup_printf ("%s%c.%s.log", C_TMPDIR,
                G_DIR_SEPARATOR, basename);
        syncfile = g_strdup_printf ("%s%c.%s.synctex.gz", C_TMPDIR,
                G_DIR_SEPARATOR, basename);
        g_free (basename);
        g_free (dirname);
    } else {
        gchar* dirname = g_path_get_dirname (ec->workfile);
        gchar* basename = g_path_get_basename (ec->workfile);
        auxfile = g_strdup_printf ("%s.aux", ec->fdname);
        logfile = g_strdup_printf ("%s.log", ec->fdname);
        syncfile = g_strdup_printf ("%s.synctex.gz", ec->fdname);
        g_free (basename);
        g_free (dirname);
    }

    editor_disk_monitor_stop (ec);

    // TODO: make a loop or maybe make register of created files? proc?

    close (ec->workfd);
    ec->workfd = -1;

    g_remove (auxfile);
    g_remove (logfile);
    g_remove (syncfile);
    g_remove (ec->fdname);
    g_remove (ec->workfile);
    g_remove (ec->pdffile);
    g_remove (ec->basename);

    g_free (auxfile);
    g_free (logfile);
    g_free (syncfile);
    g_free (ec->fdname);
    g_free (ec->filename);
    g_free (ec->workfile);
    g_free (ec->pdffile);
    g_free (ec->basename);

    ec->fdname = NULL;
    ec->filename = NULL;
    ec->workfile = NULL;
    ec->pdffile = NULL;
    ec->basename = NULL;
}

void editor_sourceview_config (GuEditor* ec) {
    GtkWrapMode wrapmode = 0;

    gtk_source_buffer_set_highlight_matching_brackets (ec->buffer, TRUE);

    const gchar* style_scheme = config_get_string ("Editor", "style_scheme");
    editor_set_style_scheme_by_id (ec, style_scheme);

    editor_set_font (ec, config_get_string ("Editor", "font_css"));

    gtk_source_view_set_show_line_numbers (
                            GTK_SOURCE_VIEW (ec->view),
                            config_get_boolean ("Editor", "line_numbers"));
    gtk_source_view_set_highlight_current_line (
                            GTK_SOURCE_VIEW (ec->view),
                            config_get_boolean ("Editor", "highlighting"));

    // The condition 'textwrapping=False && wordwrapping=True' can't happen
    if (config_get_boolean ("Editor", "textwrapping"))
        wrapmode += 1;
    if (config_get_boolean ("Editor", "wordwrapping"))
        wrapmode += 1;

    gtk_text_view_set_wrap_mode (ec_view, wrapmode);
}

void editor_activate_spellchecking (GuEditor* ec, gboolean status) {
    const gchar* lang = config_get_string ("Editor", "spelling_lang");
    GError* err = NULL;
    GtkSpellChecker* spell = 0;
    if (status) {
        spell = gtk_spell_checker_new();

        if (! (gtk_spell_checker_set_language (spell, lang, &err))) {
            slog (L_ERROR, "gtk_spell_checker_set_language (): %s\n", err->message);
            g_error_free (err);
        }
        if (! (gtk_spell_checker_attach (spell, ec_view))) {
            slog (L_ERROR, "gtk_spell_checker_attach failed\n");
        }
    } else {
        GtkSpellChecker* spell = gtk_spell_checker_get_from_text_view (ec_view);
        if (spell)
            gtk_spell_checker_detach (spell);
    }
    // TODO g_object_unref (spell); ?
}

void editor_fill_buffer (GuEditor* ec, const gchar* text) {
    gtk_text_buffer_begin_user_action (ec_buffer);
    gtk_source_buffer_begin_not_undoable_action (ec->buffer);
    gtk_widget_set_sensitive (GTK_WIDGET (ec->view), FALSE);
    gtk_text_buffer_set_text (ec_buffer, text, strlen (text));
    gtk_widget_set_sensitive (GTK_WIDGET (ec->view), TRUE);
    gtk_source_buffer_end_not_undoable_action (ec->buffer);
    gtk_text_buffer_end_user_action (ec_buffer);

    // place cursor in the beginning of the document
    GtkTextIter start;
    gtk_text_buffer_get_start_iter (ec_buffer, &start);
    gtk_text_buffer_place_cursor (ec_buffer, &start);
    gtk_widget_grab_focus (GTK_WIDGET (ec->view));
    ec->sync_to_last_edit = FALSE;
}

gchar* editor_grab_buffer (GuEditor* ec) {
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds (ec_buffer, &start, &end);
    gchar* pstr = gtk_text_iter_get_text (&start, &end);
    return pstr;
}

gboolean editor_buffer_changed (GuEditor* ec) {
    if (gtk_text_buffer_get_modified (GTK_TEXT_BUFFER (ec->buffer))) {
        return TRUE;
    }
    return FALSE;
}

void editor_insert_package (GuEditor* ec, const gchar* package, const gchar* options) {
    GtkTextIter start, mstart, mend, sstart, send;

    gchar* pkgstr = NULL;
    if (options == NULL) {
        pkgstr = g_strdup_printf ("\\usepackage{%s}\n", package);
    }
    else {
        pkgstr = g_strdup_printf ("\\usepackage[%s]{%s}\n", options, package);
    }

    gtk_text_buffer_get_start_iter (ec_buffer, &start);
    gtk_text_iter_forward_search (&start, (gchar*)"\\begin{document}", 0,
            &mstart, &mend, NULL);
    if (!gtk_text_iter_backward_search (&mstart, pkgstr, 0, &sstart, &send,
                NULL)) {
        gtk_source_buffer_begin_not_undoable_action (ec->buffer);
        gtk_text_buffer_begin_user_action (ec_buffer);
        gtk_text_buffer_insert (ec_buffer, &mstart, pkgstr, -1);
        gtk_text_buffer_end_user_action (ec_buffer);
        gtk_source_buffer_end_not_undoable_action (ec->buffer);
        gtk_text_buffer_set_modified (ec_buffer, TRUE);
    }
    g_free (pkgstr);
}

void editor_insert_bib (GuEditor* ec, const gchar* package) {
    GtkTextIter start, end, mstart, mend, sstart, send;
    gchar* pkgstr = g_strdup_printf (
            "\\bibliography{%s}{}\n\\bibliographystyle{plain}\n", package);
    gtk_text_buffer_get_start_iter (ec_buffer, &start);
    gtk_text_buffer_get_end_iter (ec_buffer, &end);
    gtk_text_iter_backward_search (&end, (gchar*)"\\end{document}", 0,
            &mstart, &mend, NULL);
    if (!gtk_text_iter_forward_search (&start, "\\bibliography{", 0,
                &sstart, &send, NULL)) {
        gtk_source_buffer_begin_not_undoable_action (ec->buffer);
        gtk_text_buffer_begin_user_action (ec_buffer);
        gtk_text_buffer_insert (ec_buffer, &mstart, pkgstr, -1);
        gtk_text_buffer_end_user_action (ec_buffer);
        gtk_source_buffer_end_not_undoable_action (ec->buffer);
        gtk_text_buffer_set_modified (ec_buffer, TRUE);
    }
    g_free (pkgstr);
}

void editor_set_selection_textstyle (GuEditor* ec, const gchar* type) {
    GtkTextIter start, end;
    gint i = 0, selected = 0;
    gchar* selected_text = NULL;
    gint style_size = sizeof (style) / sizeof (style[0]);
    gchar** result = NULL;
    GError* err = NULL;
    GRegex* match_str = NULL;
    GMatchInfo* match_info = NULL;
    gchar* outtext = NULL;
    gchar* regexbuf = NULL;

    /* grab selected text */
    gtk_text_buffer_get_selection_bounds (ec_buffer, &start, &end);
    selected_text = gtk_text_iter_get_text (&start, &end);

    /* select style */
    for (i = 0; i < style_size; ++i)
        if (STR_EQU (style[i][0], type)) {
            selected = i;
            break;
        }

    /* generate regex expression */
    regexbuf = g_strdup_printf ("(.*)%s%s(.*)%s%s(.*)",
            (style[selected][1][0] == '\\')? "\\": "",
            style[selected][1],
            (style[selected][2][0] == '\\')? "\\": "",
            style[selected][2]);

    if (! (match_str = g_regex_new (regexbuf, G_REGEX_DOTALL, 0, &err))) {
        slog (L_ERROR, "g_regex_new (): %s\n", err->message);
        g_error_free (err);
        goto cleanup;
    }

    if (g_regex_match (match_str, selected_text, 0, &match_info)) {
        result = g_match_info_fetch_all (match_info);
        if (strlen (result[1]) == 0 && strlen (result[3]) == 0) {
            /* already applied, so we remove it */
            outtext = g_strdup (result[2]);
        } else if (strlen (result[1]) != 0 || strlen (result[3]) != 0) {
            /* the text contains a partially styled text, remove it and apply
             * style to the whole text */
            outtext = g_strdup_printf ("%s%s%s%s%s",
                    style[selected][1], result[1], result[2], result[3],
                    style[selected][2]);
        }
    } else { /* no previous style applied */
        outtext = g_strdup_printf ("%s%s%s",
                style[selected][1], selected_text, style[selected][2]);
    }

    gtk_text_buffer_begin_user_action (ec_buffer);
    gtk_text_buffer_delete (ec_buffer, &start, &end);
    gtk_text_buffer_insert (ec_buffer, &start, outtext, -1);
    end = start;
    gtk_text_iter_backward_chars (&start, g_utf8_strlen (outtext, -1));
    gtk_text_buffer_select_range (ec_buffer, &start, &end);
    gtk_text_buffer_end_user_action (ec_buffer);
    gtk_text_buffer_set_modified (ec_buffer, TRUE);

cleanup:
    g_free (selected_text);
    g_free (outtext);
    g_free (regexbuf);
    g_strfreev (result);
    g_match_info_free (match_info);
    g_regex_unref (match_str);
}

/*Bold, italics and underlining, toggled as Word does with Ctrl+B, Ctrl+I and
Ctrl+U: see editor_toggle_textstyle().*/

/*The commands of each style. The first of a style is the one inserted; the
others are recognized, and removed when the style is turned off.*/
static const struct {
    const gchar* name;
    GuTextStyle style;
} style_commands[] = {
    { "textbf", TEXTSTYLE_BOLD },
    { "emph", TEXTSTYLE_ITALIC }, { "textit", TEXTSTYLE_ITALIC },
    { "underline", TEXTSTYLE_UNDERLINE }, { "uline", TEXTSTYLE_UNDERLINE }
};

/*Commands that a style command cannot hold, or should not. A style goes around
the text on either side of them.*/
static const gchar* const style_breaks[] = {
    "item", "par", "hline", "toprule", "midrule", "bottomrule", "verb", NULL
};

/*Commands that a style goes inside of: into the last argument.*/
static const gchar* const style_holders[] = {
    "part", "chapter", "section", "subsection", "subsubsection", "paragraph",
    "subparagraph", "caption", "title", "author", "multicolumn", "multirow",
    NULL
};

/*Environments that keep their contents as they are, without a final *.*/
static const gchar* const style_opaque[] = {
    "equation", "align", "alignat", "flalign", "gather", "multline",
    "eqnarray", "math", "displaymath", "verbatim", "lstlisting", "minted",
    "tikzpicture", NULL
};

/*The text and its structure. An offset counts characters, as GtkTextIter does.
All arrays have one element for each character, -1 where it does not apply.*/
typedef struct {
    gunichar* text; // ends in 0
    gint from, to;  // the part looked at: the whole text, or one comment
    gint* partner;  // of a brace or $, the one it pairs with
    gint* command;  // of each character of \name, \% or \verb|x|, its backslash
    gint* comment;  // of each character of a comment, its %
} GuTexText;

typedef struct {
    gint start, end;
} GuPiece;

typedef struct {
    gint at, length; // what is deleted
    gchar* text;     // what is put in its place
} GuEdit;

static gboolean is_letter (gunichar c) {
    return c < 128 && g_ascii_isalpha (c);
}

static gboolean is_blank (gunichar c) {
    return c == ' ' || c == '\t' || c == '\r'; // \r: of a line ended by \r\n
}

/*Whether the command whose backslash is at i is \name.*/
static gboolean command_is (const GuTexText* t, gint i, const gchar* name) {
    for (++i; *name; ++i, ++name)
        if (t->text[i] != (guchar) *name) return FALSE;
    return !is_letter (t->text[i]);
}

static gboolean command_in (const GuTexText* t, gint i,
        const gchar* const* names) {
    for (; *names; ++names)
        if (command_is (t, i, *names)) return TRUE;
    return FALSE;
}

static gint command_end (const GuTexText* t, gint i) {
    gint end = i;
    while (end < t->to && t->command[end] == i) ++end;
    return end;
}

/*Find the commands, comments and pairs between from and to. In a comment, which
is looked at by itself, % is an ordinary character.*/
static void tex_text_scan (GuTexText* t, gint from, gint to,
        gboolean in_comment) {
    const gunichar* s = t->text;
    GArray* open = g_array_new (FALSE, FALSE, sizeof (gint));
    gint math = -1; // the $ that began the formula

    t->from = from;
    t->to = to;
    for (gint i = from; i < to; ++i)
        t->partner[i] = t->command[i] = t->comment[i] = -1;

    for (gint i = from; i < to; ++i) {
        if (s[i] == '\\') {
            gint end = i + 1;
            while (end < to && is_letter (s[end])) ++end;
            if (end == i + 1 && end < to) ++end; // \%, \{ or another symbol
            if (command_is (t, i, "verb")) {
                gint close = end + (s[end] == '*');
                const gunichar mark = s[close];
                do ++close;
                while (close < to && s[close] != mark && s[close] != '\n');
                if (close < to && s[close] == mark) end = close + 1;
            }
            for (gint start = i; i < end; ++i) t->command[i] = start;
            --i;
        } else if (s[i] == '%' && !in_comment) {
            for (gint start = i; i < to && s[i] != '\n'; ++i)
                t->comment[i] = start;
            --i; // the line break may begin an empty line
        } else if (s[i] == '{') {
            g_array_append_val (open, i);
        } else if (s[i] == '}' && open->len) {
            gint start = g_array_index (open, gint, open->len - 1);
            g_array_set_size (open, open->len - 1);
            t->partner[start] = i;
            t->partner[i] = start;
        } else if (s[i] == '$') {
            gboolean display = i + 1 < to && s[i + 1] == '$';
            if (math < 0) {
                math = i;
                i += display;
            } else {
                i += display && s[math + 1] == '$';
                t->partner[math] = i;
                t->partner[i] = math;
                math = -1;
            }
        } else if (s[i] == '\n') {
            gint next = i + 1;
            while (next < to && is_blank (s[next])) ++next;
            if (next < to && s[next] == '\n') math = -1; // no formula goes on
        }
    }
    g_array_free (open, TRUE);
}

static gboolean is_space (gunichar c) {
    return is_blank (c) || c == '\n';
}

/*Whether offset i is between the characters of a command.*/
static gboolean in_command (const GuTexText* t, gint i) {
    return i < t->to && t->command[i] >= 0 && t->command[i] != i;
}

/*The backslash of the \name or \name* that ends at offset i, or -1.*/
static gint name_before (const GuTexText* t, gint i) {
    if (i > t->from && t->text[i - 1] == '*') --i;
    return i > t->from && is_letter (t->text[i - 1]) ? t->command[i - 1] : -1;
}

/*Whether a brace group begins at i.*/
static gboolean group_at (const GuTexText* t, gint i) {
    return i < t->to && t->text[i] == '{' && t->partner[i] >= 0;
}

/*Skip the blanks that LaTeX allows between a command, which ends at i, and its
argument. Return i if no argument follows.*/
static gint skip_to_argument (const GuTexText* t, gint i) {
    gint k = i;
    while (k < t->to && is_blank (t->text[k])) ++k;
    return group_at (t, k) ? k : i;
}

/*Whether i is between a command and its argument, or between two arguments.*/
static gboolean before_argument (const GuTexText* t, gint i) {
    gint k = i;
    while (k > t->from && is_blank (t->text[k - 1])) --k;
    return group_at (t, i) && i > t->from
        && (name_before (t, k) >= 0 || t->text[i - 1] == ']'
            || (t->text[i - 1] == '}' && t->partner[i - 1] >= 0));
}

/*The end of the [option] that begins at i, or i if none does.*/
static gint skip_brackets (const GuTexText* t, gint i) {
    gint k = i;

    if (i >= t->to || t->text[i] != '[') return i;
    while (++k < t->to && t->text[k] != '\n') {
        if (group_at (t, k)) k = t->partner[k];
        else if (t->text[k] == ']') return k + 1;
    }
    return i;
}

/*The backslash of the command that the group opening at i is the first argument
of, or -1.*/
static gint group_command (const GuTexText* t, gint i) {
    while (i > t->from && is_blank (t->text[i - 1])
            && t->command[i - 1] < 0) --i;
    return i > t->from ? t->command[i - 1] : -1;
}

/*If the group that opens at i is the argument of a style command, return TRUE
and that command's style.*/
static gboolean group_style (const GuTexText* t, gint i, GuTextStyle* style) {
    gint name = group_command (t, i);

    if (name < 0) return FALSE;
    for (guint k = 0; k < G_N_ELEMENTS (style_commands); ++k) {
        if (!command_is (t, name, style_commands[k].name)) continue;
        *style = style_commands[k].style;
        return TRUE;
    }
    return FALSE;
}

/*Whether the piece has text that no group of style in it holds. With
TEXTSTYLE_NONE, whether it has any text. Spaces, comments, braces and the
commands of styles are not text.*/
static gboolean piece_has_text (const GuTexText* t, GuTextStyle style,
        const GuPiece* p) {
    for (gint i = p->start; i < p->end; ++i) {
        GuTextStyle found;
        gint open = t->command[i] == i
            ? skip_to_argument (t, command_end (t, i)) : i;

        if (group_at (t, open) && group_style (t, open, &found)) {
            i = found == style ? t->partner[open] : open;
        } else if (!is_space (t->text[i]) && t->comment[i] < 0
                && (t->partner[i] < 0 || t->text[i] == '$')) {
            return TRUE;
        }
    }
    return FALSE;
}

/*Leave spaces and comments at both ends out of the piece: a brace put after a
comment would be part of it.*/
static void piece_trim (const GuTexText* t, GuPiece* p) {
    while (p->start < p->end && (is_space (t->text[p->start])
                || t->comment[p->start] >= 0)) ++p->start;
    while (p->start < p->end && !in_command (t, p->end - 1)
            && (is_space (t->text[p->end - 1])
                || t->comment[p->end - 1] >= 0)) --p->end;
}

/*Narrow a piece that is exactly {...}, or another style's \emph{...}, to what
is inside.*/
static void piece_narrow (const GuTexText* t, GuTextStyle style, GuPiece* p) {
    for (;;) {
        GuTextStyle other;
        gint open = p->start;

        if (open < p->end && t->command[open] == open)
            open = skip_to_argument (t, command_end (t, open));
        if (open >= p->end || !group_at (t, open)
                || t->partner[open] != p->end - 1) return;
        if (open > p->start
                && (!group_style (t, open, &other) || other == style)) return;
        p->start = open + 1;
        --p->end;
    }
}

/*Collect in groups the braces of the style commands around the piece, from the
innermost to the outermost of style. Return FALSE, and no groups, if none is of
style. A group of another kind, such as a footnote's, ends the search.*/
static gboolean find_groups (const GuTexText* t, GuTextStyle style,
        const GuPiece* p, GArray* groups) {
    guint wanted = 0;

    g_array_set_size (groups, 0);
    for (gint i = p->start - 1; i >= t->from; --i) {
        GuTextStyle found;

        if (t->partner[i] < 0) continue;
        if (t->partner[i] < i) {
            i = t->partner[i];
        } else if (t->partner[i] >= p->end) {
            if (!group_style (t, i, &found)) break;
            g_array_append_val (groups, i);
            if (found == style) wanted = groups->len;
        }
    }
    g_array_set_size (groups, wanted);
    return wanted > 0;
}

/*End a piece at end and begin the next one at next.*/
static void add_piece (const GuTexText* t, GArray* pieces, GuPiece* p,
        gint end, gint next) {
    p->end = end;
    piece_trim (t, p);
    if (piece_has_text (t, TEXTSTYLE_NONE, p)) g_array_append_val (pieces, *p);
    p->start = next;
}

/*The \end that closes the environment whose \begin is at i, or -1.*/
static gint environment_end (const GuTexText* t, gint i, gint limit) {
    gint name = command_end (t, i);
    gint length = group_at (t, name) ? t->partner[name] - name + 1 : 0;

    for (++i; length && i < limit; ++i)
        if (t->command[i] == i && command_is (t, i, "end")
                && i + 4 + length <= limit
                && !memcmp (t->text + i + 4, t->text + name,
                            length * sizeof (gunichar))) return i;
    return -1;
}

static gboolean environment_is (const GuTexText* t, gint i,
        const gchar* const* names) {
    i = command_end (t, i);
    if (!group_at (t, i)) return FALSE;
    for (; *names; ++names) {
        gint k = i + 1;
        const gchar* c = *names;
        while (*c && t->text[k] == (guchar) *c) ++k, ++c;
        if (!*c && (t->text[k] == '}'
                    || (t->text[k] == '*' && t->text[k + 1] == '}')))
            return TRUE;
    }
    return FALSE;
}

/*Divide start..end into pieces that a style command can hold: LaTeX allows no
empty line, \item or table cell's end in its argument, and the braces in it must
be paired. Displayed formulas and program listings are left out.*/
static GArray* find_pieces (const GuTexText* t, gint start, gint end) {
    static const gchar* const document[] = { "document", NULL };
    GArray* pieces = g_array_new (FALSE, FALSE, sizeof (GuPiece));
    GuPiece p = { start, end };
    gint i = start;

    while (i < end) {
        const gunichar c = t->text[i];
        gint next = i + 1;

        if (t->comment[i] >= 0) {
            i = next;
        } else if (c == '\n') {
            while (next < end && is_blank (t->text[next])) ++next;
            if (next < end && t->text[next] == '\n')
                add_piece (t, pieces, &p, i, next);
            i = next;
        } else if (c == '&') {
            add_piece (t, pieces, &p, i, next);
            i = next;
        } else if (c == '$' && t->partner[i] >= 0) {
            if (t->partner[i] < i) { // the selection began in this formula
                g_array_set_size (pieces, 0);
                p.start = i = next;
            } else if (t->partner[i] >= end) {
                add_piece (t, pieces, &p, i, end);
                i = end;
            } else {
                next = t->partner[i] + 1;
                if (t->text[i + 1] == '$') add_piece (t, pieces, &p, i, next);
                i = next;
            }
        } else if (c == '}' && t->partner[i] >= 0 && t->partner[i] < start) {
            while (group_at (t, next) && t->partner[next] < end)
                next = t->partner[next] + 1; // the command's other arguments
            if (group_at (t, next)) ++next;
            add_piece (t, pieces, &p, i, next);
            i = next;
        } else if (group_at (t, i) && (t->partner[i] >= end
                    || (i == start && before_argument (t, i)))) {
            add_piece (t, pieces, &p, i, next);
            if (t->partner[i] < end) { // the argument of a command before start
                add_piece (t, pieces, &p, t->partner[i], t->partner[i] + 1);
                next = p.start;
            }
            i = next;
        } else if (group_at (t, i)) {
            i = t->partner[i] + 1;
        } else if (t->command[i] != i) {
            i = next;
        } else if (command_is (t, i, "begin") || command_is (t, i, "end")) {
            gboolean begins = command_is (t, i, "begin");
            gboolean opaque = environment_is (t, i, style_opaque);

            if (environment_is (t, i, document)) {
                if (begins) g_array_set_size (pieces, 0); // the preamble
                else end = i;
            } else if (opaque && !begins) {
                g_array_set_size (pieces, 0);
                p.start = i;
            }
            if (begins && opaque) {
                next = environment_end (t, i, end);
                if (next < 0) end = i;
                else next = command_end (t, next);
            } else {
                next = command_end (t, i);
            }
            if (end == i) break;
            for (gint k = -1; k != next;) {
                k = next;
                next = skip_brackets (t, next);
                if (group_at (t, next)) next = t->partner[next] + 1;
            }
            if (begins && environment_is (t, i, document)) p.start = i;
            add_piece (t, pieces, &p, i, next);
            i = next;
        } else if (t->text[next] == '[' || t->text[next] == ']') { // \[ and \]
            if (t->text[next] == ']') {
                g_array_set_size (pieces, 0);
                p.start = i;
            } else {
                while (++next < end && !(t->command[next] == next
                            && t->text[next + 1] == ']'));
            }
            next = MIN (next + 2, end);
            add_piece (t, pieces, &p, i, next);
            i = next;
        } else if (command_in (t, i, style_breaks)
                || t->text[next] == '\\') {
            next = command_end (t, i);
            if (t->text[i + 1] == '\\' && t->text[next] == '*') ++next;
            if (!command_is (t, i, "verb")) next = skip_brackets (t, next);
            add_piece (t, pieces, &p, i, next);
            i = next;
        } else { // a command that stays whole, unless start..end cuts it
            gboolean holds = command_in (t, i, style_holders);
            gint last = -1; // the argument that begins last

            next = command_end (t, i);
            if (next < t->to && t->text[next] == '*') ++next;
            next = skip_to_argument (t, next);
            for (gint k = -1; k != next && next < end;) {
                k = next;
                next = skip_brackets (t, next);
                if (!group_at (t, next)) continue;
                last = next;
                if (t->partner[next] >= end) break;
                next = t->partner[next] + 1;
            }
            if (next >= end && before_argument (t, next)) last = next;
            if (last >= 0 && (holds || last == next)) {
                add_piece (t, pieces, &p, i, MIN (last + 1, end));
                if (last != next)
                    add_piece (t, pieces, &p, t->partner[last], next);
                else next = last + 1;
            }
            i = next;
        }
    }
    add_piece (t, pieces, &p, end, end);
    return pieces;
}

static void add_edit (GArray* edits, gint at, gint length, gchar* text) {
    GuEdit edit = { at, length, text };
    g_array_append_val (edits, edit);
}

static void edit_clear (gpointer edit) {
    g_free (((GuEdit*) edit)->text);
}

/*Take the commands of style away inside the piece.*/
static void clear_inside (const GuTexText* t, GuTextStyle style,
        const GuPiece* p, GArray* edits) {
    for (gint i = p->start; i < p->end; ++i) {
        gint open = t->text[i] == '}' ? t->partner[i] : i;
        GuTextStyle found;

        if (open < 0 || !group_at (t, open) || !group_style (t, open, &found)
                || found != style) continue;
        if (open == i)
            add_edit (edits, group_command (t, i), i + 1 - group_command (t, i),
                      NULL);
        else
            add_edit (edits, i, 1, NULL);
    }
}

static void piece_turn_on (const GuTexText* t, GuTextStyle style,
        const GuPiece* p, GArray* edits) {
    guint k = 0;

    while (style_commands[k].style != style) ++k;
    add_edit (edits, p->start, 0,
              g_strdup_printf ("\\%s{", style_commands[k].name));
    clear_inside (t, style, p, edits);
    add_edit (edits, p->end, 0, g_strdup ("}"));
}

static gboolean only_spaces (const GuTexText* t, gint start, gint end) {
    while (start < end && is_space (t->text[start])) ++start;
    return start == end;
}

/*Take the piece out of the groups of style around it and in it. All of groups,
which find_groups() filled, end before the piece and begin again after it, and
those of other styles also go around the piece. A group that would be left with
nothing, or with spaces, is taken away instead; around a cursor, which has an
empty piece, spaces count, since they may have just been typed.*/
static void piece_turn_off (const GuTexText* t, GuTextStyle style,
        const GuPiece* p, const GArray* groups, GArray* edits) {
    GString* before = g_string_new (NULL);
    GString* after = g_string_new (NULL);
    GString* again = g_string_new (NULL);
    gboolean cursor = p->start == p->end;
    gint start = p->start, end = p->end; // of the groups taken away
    guint first = edits->len;
    GArray* closing = g_array_new (FALSE, FALSE, sizeof (gint));

    for (guint i = 0; i < groups->len; ++i) {
        gint open = g_array_index (groups, gint, i);
        gint close = t->partner[open];
        gint name = group_command (t, open);
        GuTextStyle found;
        gchar* command = g_ucs4_to_utf8 (t->text + name, open + 1 - name,
                                         NULL, NULL, NULL);

        if (start == open + 1
                || (!cursor && only_spaces (t, open + 1, start))) {
            GuEdit edit = { name, open + 1 - name, NULL };
            g_array_insert_val (edits, first, edit); // outer groups come first
            start = name;
        } else {
            g_string_insert_c (before, 0, '}');
        }
        if (end == close || (!cursor && only_spaces (t, end, close))) {
            g_array_append_val (closing, close);
            end = close + 1;
        } else {
            g_string_prepend (again, command);
        }
        if (group_style (t, open, &found) && found != style) {
            g_string_append_c (after, '}');
            g_string_insert (before, strspn (before->str, "}"), command);
        }
        g_free (command);
    }
    g_string_append (after, again->str);
    g_string_free (again, TRUE);
    add_edit (edits, p->start, 0, g_string_free (before, FALSE));
    clear_inside (t, style, p, edits);
    add_edit (edits, p->end, 0, g_string_free (after, FALSE));
    for (guint i = 0; i < closing->len; ++i)
        add_edit (edits, g_array_index (closing, gint, i), 1, NULL);
    g_array_free (closing, TRUE);
}

/*A line that held only what the edits delete would be left empty, which begins
a new paragraph. Delete its line break too.*/
static void delete_emptied_lines (const GuTexText* t, GArray* edits) {
    for (guint i = 0; i < edits->len; ++i) {
        GuEdit* edit = &g_array_index (edits, GuEdit, i);
        gint start = edit->at + edit->length, end = start;
        guint k = i + 1; // how many edits are left to look at, from the last

        while (end < t->to && is_blank (t->text[end]))
            ++end;
        if (end >= t->to || t->text[end] != '\n') continue;
        if (k < edits->len && g_array_index (edits, GuEdit, k).at <= end)
            continue;
        for (;;) {
            const GuEdit* last = k ? &g_array_index (edits, GuEdit, k - 1) : NULL;

            if (last && last->at + last->length == start) {
                if (last->text && *last->text) break;
                start = last->at;
                --k;
            } else if (!start || t->text[start - 1] == '\n') {
                edit->length = end + 1 - edit->at;
                break;
            } else if (is_blank (t->text[start - 1])) {
                --start;
            } else {
                break;
            }
        }
    }
}

/*Whether every brace of start..end pairs with one in it.*/
static gboolean is_balanced (const GuTexText* t, gint start, gint end) {
    for (gint i = start; i < end; ++i)
        if (t->partner[i] >= 0
                && (t->partner[i] < start || t->partner[i] >= end))
            return FALSE;
    return TRUE;
}

/*Whether all text of the piece is in style. groups gets the groups around it.*/
static gboolean piece_is_on (const GuTexText* t, GuTextStyle style,
        const GuPiece* p, GArray* groups) {
    return find_groups (t, style, p, groups)
        || (p->start < p->end && !piece_has_text (t, style, p));
}

/*Turn a style on or off, as Word does.

With a selection, the style is turned off if all of the selection has it, and on
otherwise. The same text stays selected, so that the key pressed again undoes the
change. Without one, a cursor inside a word acts on that word. Elsewhere the
style begins or ends for what is typed next: the cursor goes into an empty
\textbf{}, or past the brace that ends one.

A selection may take in several paragraphs, list items or table cells and may
begin or end in the middle of a group; each part gets a command of its own. In a
comment, only its own text counts. One Undo reverts the change.*/
void editor_toggle_textstyle (GuEditor* ec, GuTextStyle style) {
    GtkTextIter start, end, insert;
    GtkTextMark *from = NULL, *to = NULL;
    GuTexText text = { NULL };
    GuTexText* t = &text;
    GuPiece p;
    GArray *pieces = NULL, *edits = NULL;
    GArray* groups = g_array_new (FALSE, FALSE, sizeof (gint));
    gboolean selected, backwards, on = TRUE;
    gchar* slice = NULL;
    glong length = 0;
    gint cursor = -1; // where it goes if nothing is selected and no word acted on

    selected = gtk_text_buffer_get_selection_bounds (ec_buffer, &start, &end);
    gtk_text_buffer_get_iter_at_mark (ec_buffer, &insert,
            gtk_text_buffer_get_insert (ec_buffer));
    backwards = selected && gtk_text_iter_equal (&insert, &start);
    if (!selected && gtk_text_iter_inside_word (&insert)
            && !gtk_text_iter_starts_word (&insert)) {
        gtk_text_iter_backward_word_start (&start);
        gtk_text_iter_forward_word_end (&end);
    }
    p.start = gtk_text_iter_get_offset (&start);
    p.end = gtk_text_iter_get_offset (&end);

    /*A slice, unlike a text, has a character for every offset.*/
    gtk_text_buffer_get_bounds (ec_buffer, &start, &end);
    slice = gtk_text_buffer_get_slice (ec_buffer, &start, &end, TRUE);
    t->text = g_utf8_to_ucs4_fast (slice, -1, &length);
    g_free (slice);
    t->partner = g_new (gint, length + 1);
    t->command = g_new (gint, length + 1);
    t->comment = g_new (gint, length + 1);
    tex_text_scan (t, 0, length, FALSE);
    if (p.start > 0 && t->comment[p.start - 1] >= 0) {
        gint first = t->comment[p.start - 1], last = first;
        while (last < length && t->comment[last] == first) ++last;
        if (p.end <= last) tex_text_scan (t, first + 1, last, TRUE);
    }

    /*An accent, such as \", takes the letter after it as its argument.*/
    if (p.start < p.end && p.start - 2 >= t->from
            && t->command[p.start - 1] == p.start - 2
            && t->text[p.start - 1] < 128
            && strchr ("\"'`^~=.", t->text[p.start - 1])) p.start -= 2;

    if (selected) {
        while (in_command (t, p.start)) --p.start;
        while (in_command (t, p.end)) ++p.end;
        pieces = find_pieces (t, p.start, p.end);
    } else {
        gint at = gtk_text_iter_get_offset (&insert);
        if (in_command (t, at) || before_argument (t, at)) goto cleanup;
        if (p.start == p.end) cursor = at;
        pieces = g_array_new (FALSE, FALSE, sizeof (GuPiece));
        g_array_append_val (pieces, p);
    }
    if (!pieces->len) goto cleanup;

    for (guint i = 0; i < pieces->len; ++i) {
        GuPiece* piece = &g_array_index (pieces, GuPiece, i);
        piece_narrow (t, style, piece);
        if (!piece_is_on (t, style, piece, groups)) on = FALSE;
    }
    p.start = g_array_index (pieces, GuPiece, 0).start;
    p.end = g_array_index (pieces, GuPiece, pieces->len - 1).end;
    if (on && pieces->len > 1 && is_balanced (t, p.start, p.end)
            && find_groups (t, style, &p, groups)) {
        /*One group holds all of them, such as \textbf{a \\ b}.*/
        g_array_set_size (pieces, 0);
        g_array_append_val (pieces, p);
    }

    edits = g_array_new (FALSE, FALSE, sizeof (GuEdit));
    g_array_set_clear_func (edits, edit_clear);
    for (guint i = 0; i < pieces->len; ++i) {
        const GuPiece* piece = &g_array_index (pieces, GuPiece, i);
        gboolean piece_on = piece_is_on (t, style, piece, groups);

        if (on) piece_turn_off (t, style, piece, groups, edits);
        else if (!piece_on) piece_turn_on (t, style, piece, edits);
    }
    if (cursor < 0) delete_emptied_lines (t, edits);

    /*Text that an input method is still composing belongs to the old place.*/
    gtk_text_view_reset_im_context (ec_view);
    if (cursor >= 0) {
        const GuEdit* edit = &g_array_index (edits, GuEdit, 0);
        if (edits->len == 3 && STR_EQU (edit[0].text, "}")) {
            /*The third deletes the brace after the cursor, as the first puts one
            before it: the cursor goes past the brace, and the text stays.*/
            gtk_text_buffer_get_iter_at_offset (ec_buffer, &insert, cursor + 1);
            gtk_text_buffer_place_cursor (ec_buffer, &insert);
            goto scroll;
        }
        /*The first edit with a text is the one before the cursor.*/
        for (; !edit->text; ++edit) cursor -= edit->length;
        cursor += g_utf8_strlen (edit->text, -1);
    } else if (selected) {
        gtk_text_buffer_get_iter_at_offset (ec_buffer, &start, p.start);
        gtk_text_buffer_get_iter_at_offset (ec_buffer, &end, p.end);
        from = gtk_text_buffer_create_mark (ec_buffer, NULL, &start, FALSE);
        to = gtk_text_buffer_create_mark (ec_buffer, NULL, &end, TRUE);
    }

    gtk_text_buffer_begin_user_action (ec_buffer);
    for (guint i = edits->len; i-- > 0;) { // from the end, so that offsets hold
        const GuEdit* edit = &g_array_index (edits, GuEdit, i);
        gtk_text_buffer_get_iter_at_offset (ec_buffer, &start, edit->at);
        gtk_text_buffer_get_iter_at_offset (ec_buffer, &end,
                edit->at + edit->length);
        gtk_text_buffer_delete (ec_buffer, &start, &end);
        if (edit->text) gtk_text_buffer_insert (ec_buffer, &start, edit->text, -1);
    }
    gtk_text_buffer_end_user_action (ec_buffer);

    if (cursor >= 0) {
        gtk_text_buffer_get_iter_at_offset (ec_buffer, &insert, cursor);
        gtk_text_buffer_place_cursor (ec_buffer, &insert);
    } else if (selected) {
        gtk_text_buffer_get_iter_at_mark (ec_buffer, &start, from);
        gtk_text_buffer_get_iter_at_mark (ec_buffer, &end, to);
        if (backwards) gtk_text_buffer_select_range (ec_buffer, &start, &end);
        else gtk_text_buffer_select_range (ec_buffer, &end, &start);
        gtk_text_buffer_delete_mark (ec_buffer, from);
        gtk_text_buffer_delete_mark (ec_buffer, to);
    }
scroll:
    gtk_text_view_scroll_mark_onscreen (ec_view,
            gtk_text_buffer_get_insert (ec_buffer));

cleanup:
    if (edits) g_array_free (edits, TRUE);
    if (pieces) g_array_free (pieces, TRUE);
    g_array_free (groups, TRUE);
    g_free (t->text);
    g_free (t->partner);
    g_free (t->command);
    g_free (t->comment);
}

/*Set iter to the first character of line that is not a space or tab, or to the line's end if there is none.*/
static void editor_line_text_start (GuEditor* ec, gint line,
        GtkTextIter* iter) {
    gunichar c;

    gtk_text_buffer_get_iter_at_line (ec_buffer, iter, line);
    while (!gtk_text_iter_ends_line (iter)) {
        c = gtk_text_iter_get_char (iter);
        if (c != ' ' && c != '\t')
            break;
        gtk_text_iter_forward_char (iter);
    }
}

/*Comment out the selected lines with %, or uncomment them if every one is already a comment.

Every line the selection touches is toggled, except a line where a selection ends at column 0: selecting whole lines by dragging to the start of the next line does not take in that next line. Without a selection the cursor's line is toggled.

A line is a comment when its first character other than a space or tab is %, so a line starting with \% is text. Uncommenting removes that one %; commenting puts % in column 0. Lines of only spaces and tabs are left alone and count neither way, so a selection of blank lines changes nothing.

The edit is one user action, so one Undo reverts it. A selection is then widened to whole lines, with the cursor at the end it was at, so that pressing the key again toggles the same lines back.*/
void editor_toggle_comment (GuEditor* ec) {
    GtkTextIter start, end, iter, insert;
    gboolean selected, cursor_at_start = FALSE, end_excluded = FALSE;
    gboolean any = FALSE, uncomment = TRUE;
    gint first, last, line;

    selected = gtk_text_buffer_get_selection_bounds (ec_buffer, &start, &end);
    first = gtk_text_iter_get_line (&start);
    last = gtk_text_iter_get_line (&end);
    if (selected) {
        gtk_text_buffer_get_iter_at_mark (ec_buffer, &insert,
                gtk_text_buffer_get_insert (ec_buffer));
        cursor_at_start = gtk_text_iter_equal (&insert, &start);
        /*A selection is not empty, so one that ends at column 0 started on
        an earlier line and last - 1 >= first.*/
        if (gtk_text_iter_starts_line (&end)) {
            last--;
            end_excluded = TRUE;
        }
    }

    for (line = first; line <= last && uncomment; line++) {
        editor_line_text_start (ec, line, &iter);
        if (gtk_text_iter_ends_line (&iter))
            continue;
        any = TRUE;
        uncomment = (gtk_text_iter_get_char (&iter) == '%');
    }
    if (!any)
        return;

    gtk_text_buffer_begin_user_action (ec_buffer);
    for (line = first; line <= last; line++) {
        editor_line_text_start (ec, line, &iter);
        if (gtk_text_iter_ends_line (&iter))
            continue;
        if (uncomment) {
            end = iter;
            gtk_text_iter_forward_char (&end);
            gtk_text_buffer_delete (ec_buffer, &iter, &end);
        } else {
            gtk_text_buffer_get_iter_at_line (ec_buffer, &iter, line);
            gtk_text_buffer_insert (ec_buffer, &iter, "%", 1);
        }
    }
    gtk_text_buffer_end_user_action (ec_buffer);

    if (!selected)
        return;
    gtk_text_buffer_get_iter_at_line (ec_buffer, &start, first);
    if (end_excluded) {
        gtk_text_buffer_get_iter_at_line (ec_buffer, &end, last + 1);
    } else {
        gtk_text_buffer_get_iter_at_line (ec_buffer, &end, last);
        /*forward_to_line_end() on an empty line moves on to the end of the
        next line, hence the check.*/
        if (!gtk_text_iter_ends_line (&end))
            gtk_text_iter_forward_to_line_end (&end);
    }
    if (cursor_at_start)
        gtk_text_buffer_select_range (ec_buffer, &start, &end);
    else
        gtk_text_buffer_select_range (ec_buffer, &end, &start);
}

/*Delete the cursor's line, or every line that the selection touches, except one
where it ends at column 0. The cursor goes to the start of the line that follows,
or of the one before if the last line was deleted. One Undo reverts it.

This is what Ctrl+D does in gedit 48.1, whose text view (libgedit-tepl 6.13.0,
tepl/tepl-view.c) replaces GTK's own way of deleting a line: GTK's leaves an
empty line behind.*/
void editor_delete_line (GuEditor* ec) {
    GtkTextIter start, end, cursor;
    gint first, last;

    gtk_text_buffer_get_selection_bounds (ec_buffer, &start, &end);
    first = gtk_text_iter_get_line (&start);
    last = gtk_text_iter_get_line (&end);
    if (last > first && gtk_text_iter_starts_line (&end)) last--;

    gtk_text_buffer_get_iter_at_line (ec_buffer, &start, first);
    if (last + 1 < gtk_text_buffer_get_line_count (ec_buffer)) {
        gtk_text_buffer_get_iter_at_line (ec_buffer, &end, last + 1);
    } else {
        /*No line break follows the last line, so the one before it goes.*/
        gtk_text_buffer_get_end_iter (ec_buffer, &end);
        if (first > 0) {
            gtk_text_buffer_get_iter_at_line (ec_buffer, &start, first - 1);
            /*forward_to_line_end() on an empty line moves on to the end of
            the next line, hence the check.*/
            if (!gtk_text_iter_ends_line (&start))
                gtk_text_iter_forward_to_line_end (&start);
        }
    }
    if (gtk_text_iter_equal (&start, &end)) return; // an empty document

    /*Text that an input method is still composing belongs to the old place.*/
    gtk_text_view_reset_im_context (ec_view);
    cursor = start;
    gtk_text_iter_set_line_offset (&cursor, 0);
    gtk_text_buffer_begin_user_action (ec_buffer);
    gtk_text_buffer_place_cursor (ec_buffer, &cursor);
    gtk_text_buffer_delete (ec_buffer, &start, &end);
    gtk_text_buffer_end_user_action (ec_buffer);
    gtk_text_view_scroll_mark_onscreen (ec_view,
            gtk_text_buffer_get_insert (ec_buffer));
}

void editor_apply_errortags (GuEditor* ec, gint* lines) {
    GtkTextIter start, end;
    gint count = 0;
    /* remove the tag from the table if it is in threre */
    if (gtk_text_tag_table_lookup (ec->editortags, "error"))
        gtk_text_tag_table_remove (ec->editortags, ec->errortag);

    gtk_text_tag_table_add (ec->editortags, ec->errortag);
    while (lines[count]) {
        gtk_text_buffer_get_iter_at_line (ec_buffer,&start,lines[count]-1);
        gtk_text_buffer_get_iter_at_line (ec_buffer, &end, lines[count]);
        gtk_text_buffer_apply_tag (ec_buffer, ec->errortag, &start, &end);
        ++count;
    }
}

void editor_jumpto_search_result (GuEditor* ec, gint direction) {
    if (!ec->term) return;
    if (direction == 1)
        editor_search_next (ec, FALSE);
    else
        editor_search_next (ec, TRUE);
}

void editor_start_search (GuEditor* ec, const gchar* term,
        gboolean backwards, gboolean wholeword, gboolean matchcase) {
    /* save options */
    if (ec->term != term) {
        g_free (ec->term);
        ec->term = g_strdup (term);
    }

    ec->backwards = backwards;
    ec->wholeword = wholeword;
    ec->matchcase = matchcase;

    editor_apply_searchtag (ec);
    editor_search_next (ec, FALSE);
}

/*Find the first match of term that starts at or after from, or that ends at or before it when searching backwards, and store its bounds in mstart and mend.

limit is the last place a match may end (start, searching backwards), as in gtk_text_iter_forward_search(); NULL lets the search run to the end of the buffer.

A whole-word search that rejects a match resumes one character past the rejected match's start (before its end, searching backwards), not past the whole match, so that a valid match overlapping it is still found: "a-a" in "xa-a-a" at [3,6).*/
static gboolean editor_find_match (const gchar* term, GtkTextIter from,
        gboolean backwards, gboolean wholeword, gboolean matchcase,
        const GtkTextIter* limit, GtkTextIter* mstart, GtkTextIter* mend) {
    GtkTextSearchFlags flags = matchcase? 0: GTK_TEXT_SEARCH_CASE_INSENSITIVE;

    while (backwards
            ? gtk_text_iter_backward_search (&from, term, flags, mstart, mend, limit)
            : gtk_text_iter_forward_search (&from, term, flags, mstart, mend, limit)) {
        if (!wholeword || (gtk_text_iter_starts_word (mstart)
                && gtk_text_iter_ends_word (mend)))
            return TRUE;

        /*Each step moves from by at least one character, since the term is
        not empty (every caller returns early for ""), so the loop ends. The
        return values of the moves are ignored: forward_char() returns FALSE
        on reaching the end iter even though it moved.*/
        if (backwards) {
            from = *mend;
            gtk_text_iter_backward_char (&from);
        } else {
            from = *mstart;
            gtk_text_iter_forward_char (&from);
        }
    }
    return FALSE;
}

/*Highlight every match of ec->term: the matches editor_count_matches() counts.*/
void editor_apply_searchtag (GuEditor* ec) {
    GtkTextIter start, mstart, mend;

    if (gtk_text_tag_table_lookup (ec->editortags, "search"))
        gtk_text_tag_table_remove (ec->editortags, ec->searchtag);
    gtk_text_tag_table_add (ec->editortags, ec->searchtag);

    if (!*ec->term)
        return;

    gtk_text_buffer_get_start_iter (ec_buffer, &start);
    while (editor_find_match (ec->term, start, FALSE, ec->wholeword,
                ec->matchcase, NULL, &mstart, &mend)) {
        gtk_text_buffer_apply_tag (ec_buffer, ec->searchtag, &mstart, &mend);
        start = mend;
    }
}

/*Count the matches of term in the buffer. Matches do not overlap: "aa" is in "aaaa" twice, as Find steps through it.*/
guint editor_count_matches (GuEditor* ec, const gchar* term,
        gboolean wholeword, gboolean matchcase) {
    GtkTextIter start, mstart, mend;
    guint count = 0;

    if (!*term)
        return 0;

    gtk_text_buffer_get_start_iter (ec_buffer, &start);
    while (editor_find_match (term, start, FALSE, wholeword, matchcase, NULL,
                &mstart, &mend)) {
        ++count;
        start = mend;
    }
    return count;
}

/*Select the match of ec->term that editor_find_match() finds from from.*/
static gboolean editor_search_from (GuEditor* ec, GtkTextIter from,
        gboolean backwards, const GtkTextIter* limit) {
    GtkTextIter mstart, mend;

    if (!editor_find_match (ec->term, from, backwards, ec->wholeword,
                ec->matchcase, limit, &mstart, &mend))
        return FALSE;

    gtk_text_buffer_select_range (ec_buffer, &mstart, &mend);
    editor_scroll_to_cursor (ec);
    return TRUE;
}

/*Find the next match from the cursor, wrapping around the buffer without asking.

Gummi 0.8.3 stopped at the end of the buffer (the start, searching backwards) with a "Bottom reached, search from top?" dialog. The search now goes on from the other end at once, and it wraps at most once, so a term absent from the buffer leaves the cursor and selection where they were.

Gummi 0.8.3 also started a forward search strlen(term) characters past the cursor, to step over the match it had selected last time. That counted bytes as characters, and with no match selected it skipped any match starting within that distance of the cursor. The search now starts at the far end of the selection, which is the cursor when nothing is selected.*/
void editor_search_next (GuEditor* ec, gboolean inverse) {
    GtkTextIter sel_start, sel_end, from, wrap, limit;
    gboolean backwards = ec->backwards ^ inverse;
    gchar* folded = NULL;
    gchar* expanded = NULL;
    glong width = 0;

    if (!ec->term || !*ec->term)
        return;

    gtk_text_buffer_get_selection_bounds (ec_buffer, &sel_start, &sel_end);
    from = backwards ? sel_start : sel_end;
    if (editor_search_from (ec, from, backwards, NULL))
        return;
    if (backwards ? gtk_text_iter_is_end (&from) : gtk_text_iter_is_start (&from))
        return; // the first pass already covered the whole buffer

    /*The wrapped pass stops where the first pass began, widened so that it still finds a match the first pass could not, one that straddles from. The first pass found nothing beyond from, so widening too far costs only a little scanning, while too little misses that match.

The widening is the longest match the term can have. A case-sensitive match is exactly as long as the term. A case-insensitive GTK search also folds case and applies canonical decomposition (NFD), so "ﬃ" matches "ffi" and "é" matches e + U+0301, but "²" does not match "2": measured with gtk_text_iter_forward_search() from GTK 3.24, on 2026-12-09 and 2026-12-19. The term is case-folded and decomposed with NFKD, which is never shorter than NFD; it overestimates only for compatibility characters such as "²", at the cost of a little scanning.*/
    if (ec->matchcase) {
        width = g_utf8_strlen (ec->term, -1);
    } else {
        folded = g_utf8_casefold (ec->term, -1);
        expanded = g_utf8_normalize (folded, -1, G_NORMALIZE_NFKD);
        width = g_utf8_strlen (expanded ? expanded : folded, -1);
        g_free (expanded);
        g_free (folded);
    }

    limit = from;
    if (backwards) {
        gtk_text_buffer_get_end_iter (ec_buffer, &wrap);
        gtk_text_iter_backward_chars (&limit, (gint) width); // search terms are far below G_MAXINT
    } else {
        gtk_text_buffer_get_start_iter (ec_buffer, &wrap);
        gtk_text_iter_forward_chars (&limit, (gint) width); // search terms are far below G_MAXINT
    }
    editor_search_from (ec, wrap, backwards, &limit);
}

void editor_start_replace_next (GuEditor* ec, const gchar* term,
        const gchar* rterm, gboolean backwards, gboolean wholeword,
        gboolean matchcase) {
    GtkTextIter sel_start, sel_end, mstart, mend;

    if (!*term)
        return;

    if (!ec->replace_activated) {
        ec->replace_activated = TRUE;
        editor_start_search (ec, term, backwards, wholeword, matchcase);
        return;
    }

    /*The search starts at the near end of the selection, so that it finds the
    match that the last click selected.*/
    gtk_text_buffer_get_selection_bounds (ec_buffer, &sel_start, &sel_end);
    if (!editor_find_match (term, backwards ? sel_end : sel_start, backwards,
                wholeword, matchcase, NULL, &mstart, &mend))
        return;

    gtk_text_buffer_begin_user_action (ec_buffer);
    gtk_text_buffer_delete (ec_buffer, &mstart, &mend);
    gtk_text_buffer_insert (ec_buffer, &mstart, rterm, -1);
    gtk_text_buffer_end_user_action (ec_buffer);

    /*mstart is now past the replacement. The next search starts on the far
    side of it, so that it does not find the term within the replacement.*/
    if (backwards)
        gtk_text_iter_backward_chars (&mstart, (gint) g_utf8_strlen (rterm, -1));
    gtk_text_buffer_place_cursor (ec_buffer, &mstart);
    editor_search_next (ec, FALSE);
}

/*Replace the matches that editor_count_matches() counts. backwards makes no difference to them.*/
void editor_start_replace_all (GuEditor* ec, const gchar* term,
        const gchar* rterm, gboolean backwards, gboolean wholeword,
        gboolean matchcase) {
    GtkTextIter start, mstart, mend;

    if (!*term)
        return;

    gtk_text_buffer_get_start_iter (ec_buffer, &start);
    gtk_text_buffer_begin_user_action (ec_buffer);
    while (editor_find_match (term, start, FALSE, wholeword, matchcase, NULL,
                &mstart, &mend)) {
        gtk_text_buffer_delete (ec_buffer, &mstart, &mend);
        gtk_text_buffer_insert (ec_buffer, &mstart, rterm, -1);
        start = mstart;
    }
    gtk_text_buffer_end_user_action (ec_buffer);
}

void editor_get_current_iter (GuEditor* ec, GtkTextIter* current) {
    GtkTextMark* mark = gtk_text_buffer_get_insert (ec_buffer);
    gtk_text_buffer_get_iter_at_mark (ec_buffer, current, mark);
}

void editor_scroll_to_cursor (GuEditor* ec) {
    gtk_text_view_scroll_to_mark (ec_view,
                                 gtk_text_buffer_get_insert (ec_buffer),
                                 0.25, FALSE, 0.0, 0.0);
}

void editor_scroll_to_line (GuEditor* ec, gint line) {
    if (ec == NULL) {
        return;
    }
    GtkTextIter iter;
    gtk_text_buffer_get_iter_at_line(ec_buffer, &iter, line);
    gtk_text_buffer_place_cursor(ec_buffer, &iter);
    editor_scroll_to_cursor(ec);
    ec->sync_to_last_edit = FALSE;
}

/*Move the cursor to the place that text names, and scroll to it. text is a line,
"120", or a number of lines down or up from the line from, "+5" or "-5"; either
may be followed by a column, "120:8". Lines and columns start at 1 and are those
of the status bar, where a tab character counts up to the next tab stop; from
starts at 0. Without digits, a line is the line from and a column is the first.

Returns FALSE if text has another form, which leaves the cursor in place, or if
the document has no such place, which moves the cursor to the nearest one.*/
gboolean editor_goto (GuEditor* ec, const gchar* text, gint from) {
    const gchar* colon = strchr (text, ':');
    gint last = gtk_text_buffer_get_line_count (ec_buffer) - 1;
    gint tab = gtk_source_view_get_tab_width (ec->view);
    gint column = 0, at = 0;
    gint64 line = from, number;
    gchar* end;
    GtkTextIter iter;

    if (!g_regex_match_simple ("^\\s*[+-]?[0-9]*(:[0-9]*)?\\s*$", text, 0, 0))
        return FALSE;

    /*A number too large for gint64 becomes the largest one; the limits keep the
    sums below from overflowing.*/
    number = g_ascii_strtoll (text, &end, 10);
    if (strpbrk (text, "+-"))
        line = from + CLAMP (number, -G_MAXINT, G_MAXINT);
    else if (end != text)
        line = MAX (number, 1) - 1;
    if (colon)
        column = CLAMP (g_ascii_strtoll (colon + 1, NULL, 10), 1, G_MAXINT) - 1;

    gtk_text_buffer_get_iter_at_line (ec_buffer, &iter, CLAMP (line, 0, last));
    while (at < column && !gtk_text_iter_ends_line (&iter)) {
        at += gtk_text_iter_get_char (&iter) == '\t' ? tab - at % tab : 1;
        gtk_text_iter_forward_char (&iter);
    }
    gtk_text_buffer_place_cursor (ec_buffer, &iter);
    editor_scroll_to_cursor (ec);
    ec->sync_to_last_edit = FALSE;
    return line >= 0 && line <= last && at >= column;
}

void editor_undo_change (GuEditor* ec) {
    GtkTextIter current;
    if (gtk_source_buffer_can_undo (ec->buffer)) {
        gtk_source_buffer_undo (ec->buffer);
        editor_get_current_iter (ec, &current);
        editor_scroll_to_cursor (ec);
        gtk_text_buffer_set_modified (ec_buffer, TRUE);
    }
}

void editor_redo_change (GuEditor* ec) {
    GtkTextIter current;
    if (gtk_source_buffer_can_redo (ec->buffer)) {
        gtk_source_buffer_redo (ec->buffer);
        editor_get_current_iter (ec, &current);
        editor_scroll_to_cursor (ec);
        gtk_text_buffer_set_modified (ec_buffer, TRUE);
    }
}

void editor_set_font (GuEditor* ec, const gchar* font_css) {
    gtk_css_provider_load_from_data (ec->css, font_css, -1, NULL);
}


void editor_set_style_scheme_by_id (GuEditor* ec, const gchar* id) {

    GtkSourceStyleScheme* scheme =
        gtk_source_style_scheme_manager_get_scheme (ec->stylemanager, id);
    slog (L_INFO, "Setting styles scheme to %s\n", id);

    if (!scheme) {
        slog (L_ERROR, "No style scheme %s found, setting to classic\n", id);
        scheme = gtk_source_style_scheme_manager_get_scheme (ec->stylemanager,
                "classic");
    }
    gtk_source_buffer_set_style_scheme (ec->buffer, scheme);

    set_style_fg_bg(G_OBJECT (ec->searchtag), scheme, "search-match", "yellow");
    set_style_fg_bg(G_OBJECT (ec->errortag), scheme,"def:error",  "red");
}

static inline gdouble gdk_rgba_luminance (GdkRGBA c) {
    return 0.2126 * c.red + 0.7152 * c.green + 0.0722 * c.blue;
}

/**
 *  Sets a object's fore- and background color to that of scheme's style
 *  "styleName". If no background color is defined in the style, defaultBG is
 *  used. defaultBG can be any valid parameter to gdk_rgba_parse().
 *  If only a foreground color was defined and it has not enough contrast to the
 *  default background, it will be overwritten. The foreground color will either
 *  be white or black, which has more contrast.
 */
void set_style_fg_bg (GObject* obj, GtkSourceStyleScheme* scheme,
                      gchar* styleName, gchar* defaultBG) {
    GtkSourceStyle *style = NULL;

    gchar *bg = NULL;
    gchar *fg = NULL;
    gboolean foreground_set;
    gboolean background_set;
    GdkRGBA foreground;
    GdkRGBA background;


    if (scheme == NULL) {
        goto set_style_fg_bg_return_defaults;
    }

    style = gtk_source_style_scheme_get_style (scheme, styleName);

    if (style == NULL) {
        goto set_style_fg_bg_return_defaults;
    }

    // Get properties of style
    g_object_get (style,
                  "foreground-set", &foreground_set,
                  "foreground", &fg,
                  "background-set", &background_set,
                  "background", &bg,
                  NULL);

    if (foreground_set) {
        if (fg == NULL || !gdk_rgba_parse(&foreground, fg))
            foreground_set = FALSE;
    }

    if (background_set) {
        if (bg == NULL || !gdk_rgba_parse(&background, bg))
            background_set = FALSE;
    }

    g_free(fg);
    g_free(bg);

    if (background_set && foreground_set) {
        // We trust the style to set both to good values
        // Do nothing
    } else if (!background_set && foreground_set) {
        // Set bg to default and check if fg has enough contrast
        gdk_rgba_parse(&background, defaultBG);

        gdouble diff = ABS(gdk_rgba_luminance(foreground) -
                           gdk_rgba_luminance(background));

        if (diff < 0.5) {
            slog(L_INFO, "Style \"%s\" defines a foreground, but no background "
                         "color. As the fourground color has not enough "
                         "contrast to Gummis default background color, the "
                         "foreground color has been adjusted.\n", styleName);
            if (gdk_rgba_luminance(background) > 0.5) {
                gdk_rgba_parse(&foreground, "black");
            } else {
                gdk_rgba_parse(&foreground, "white");
            }
        }
    } else if (background_set && !foreground_set) {
        // Choose a fg = white or black, which has more contrast
        if (gdk_rgba_luminance(background) > 0.5) {
            gdk_rgba_parse(&foreground, "black");
        } else {
            gdk_rgba_parse(&foreground, "white");
        }
    } else {
        // none set, set defaults
        goto set_style_fg_bg_return_defaults;
    }

    g_object_set(obj, "foreground", gdk_rgba_to_string(&foreground),
                      "background", gdk_rgba_to_string(&background), 
                       NULL);
    return;

set_style_fg_bg_return_defaults:

    // No valid style, set defaults
    gdk_rgba_parse(&background, defaultBG);

    if (gdk_rgba_luminance(background) > 0.5) {
        gdk_rgba_parse(&foreground, "black");
    } else {
        gdk_rgba_parse(&foreground, "white");
    }

    g_object_set (obj, "foreground-gdk", &foreground,
                        "background-gdk", &background, NULL);

}

/* The following functions are taken from gedit and partially modified */

gint schemes_compare (gconstpointer a, gconstpointer b) {
    GtkSourceStyleScheme *scheme_a = (GtkSourceStyleScheme *)a;
    GtkSourceStyleScheme *scheme_b = (GtkSourceStyleScheme *)b;

    const gchar *name_a = gtk_source_style_scheme_get_name (scheme_a);
    const gchar *name_b = gtk_source_style_scheme_get_name (scheme_b);

    return g_utf8_collate (name_a, name_b);
}

GList* editor_list_style_scheme_sorted (void) {
    const gchar * const * scheme_ids;
    GList *schemes = NULL;
    GtkSourceStyleSchemeManager* manager =
        gtk_source_style_scheme_manager_get_default();

    // add custom style path ~/.config/gummi/styles:
    gchar* custom = g_build_path (G_DIR_SEPARATOR_S, C_GUMMI_CONFDIR, "styles", NULL);
    if (g_file_test (custom, G_FILE_TEST_IS_DIR)) {
        gtk_source_style_scheme_manager_append_search_path (manager, custom);
    }
    g_free (custom);

    scheme_ids = gtk_source_style_scheme_manager_get_scheme_ids (manager);

    while (*scheme_ids != NULL) {
        GtkSourceStyleScheme *scheme;
        scheme = gtk_source_style_scheme_manager_get_scheme (manager,
                *scheme_ids);
        schemes = g_list_prepend (schemes, scheme);
        ++scheme_ids;
    }

    if (schemes != NULL)
        schemes = g_list_sort (schemes, (GCompareFunc)schemes_compare);

    return schemes;
}
