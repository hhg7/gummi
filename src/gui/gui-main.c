/**
 * @file    gui-main.c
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

#include "gui-main.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>

#ifndef WIN32
#   include <unistd.h>
#endif

#include <glib.h>
#include <gdk-pixbuf/gdk-pixbuf.h>

#include "biblio.h"
#include "configfile.h"
#include "constants.h"
#include "editor.h"
#include "environment.h"
#include "importer.h"
#include "utils.h"
#include "template.h"

#include "compile/rubber.h"
#include "compile/latexmk.h"
#include "compile/texlive.h"


extern Gummi* gummi;
extern GummiGui* gui;

/* Many of the functions in this file are based on the excellent GTK+
 * tutorials written by Micah Carrick that can be found on:
 * http://www.micahcarrick.com/gtk-glade-tutorial-part-3.html */


/* These widgets are (de)sensitised using the gui_set_hastabs_sensitive 
 * function for when we switch from 0 to 1 tabs and vice versa */
const gchar* insens_widgets_str[] = {
    "box_rightpane", "tool_save", "tool_bold", "tool_italic", "tool_unline",
    "tool_left", "tool_center", "tool_right", "box_importers",
    "menu_save", "menu_saveas", "menu_close", "menu_export",
    "menu_undo", "menu_redo", "menu_cut", "menu_copy", "menu_paste",
    "menu_delete", "menu_selectall", "menu_preferences", "menu_find",
    "menu_prev", "menu_next", "menu_pdfcompile", "menu_compileopts",
    "menu_runmakeindex", "menu_runbibtex", "menu_docstat", "menu_spelling",
    "menu_snippets", "menu_edit", "menu_document", "menu_search",
    "menu_cleanup", "menu_page_layout", "menu_togglecomment",
    "tool_compile", "tool_docstat", "menu_gotoline", "menu_deleteline",
    "menu_showpreview", "menu_bold", "menu_italic", "menu_underline"
};

static gboolean on_disk_check_idle (gpointer user);
static void on_mainwindow_active (GObject* window, GParamSpec* pspec,
                                  gpointer user);

/*Colors of the compile indicator and the Compile button, by GuCompileState.

The backgrounds are the GNOME HIG palette's Yellow 2, Green 3, Red 3 and Light 4,
each with the text color (black or white) that reads on it. COMPILE_UNKNOWN has
no entry: the indicator is then hidden and the button has its own green.*/
static const struct {
    const gchar* css_class; // on the Compile button while in this state
    const gchar* background;
    const gchar* foreground;
} compile_colors[] = {
    [COMPILE_RUNNING] = { "compile-running", "#f6d32d", "#000000" },
    [COMPILE_OK] = { "compile-ok", "#33d17a", "#000000" },
    [COMPILE_FAILED] = { "compile-failed", "#e01b24", "#ffffff" },
    [COMPILE_NOT_STARTED] = { "compile-not-started", "#c0bfbc", "#000000" }
};

/*How dark the toolbar's two text buttons turn under the pointer and while
pressed: factors for the shade() of GTK's CSS, which scales lightness and
saturation. Chosen by the change in CIE lightness (0 to 100) over the six colors
of the buttons: 0.75 takes 12 to 22 off, and the 0.92 used before took only 3 to
7, which was hard to see. The text keeps a contrast of 5 or more under the
pointer, and of 3.4 or more while pressed.*/
#define SHADE_HOVER "0.75"
#define SHADE_PRESSED "0.6"

/*The toolbar's two text buttons, Compile and DocStat: pills like Overleaf's
Recompile button. A theme draws its buttons with an image, a border and shadows
on top of the background color, so each of them is turned off.

Compile is green with white text until a compile gives it the indicator's color.
#098842 is the color of Overleaf's button, measured on a screenshot of
2026-12-24. DocStat is the GNOME HIG palette's Blue 4, which no state of Compile
has. Both are darker under the pointer and darker still while pressed.*/
static const gchar* pill_button_css =
    "#tool_compile button, #tool_docstat button {"
    "  color: white; font-weight: 600;"
    "  border: none; border-radius: 9999px; box-shadow: none;"
    "  text-shadow: none; padding: 2px 16px; margin: 4px 6px; }"
    "#tool_compile button { background: #098842; }"
    "#tool_compile button:hover { background: shade(#098842, " SHADE_HOVER "); }"
    "#tool_compile button:active { background: shade(#098842, " SHADE_PRESSED "); }"
    "#tool_docstat button { background: #1c71d8; }"
    "#tool_docstat button:hover { background: shade(#1c71d8, " SHADE_HOVER "); }"
    "#tool_docstat button:active { background: shade(#1c71d8, " SHADE_PRESSED "); }"
    "#tool_docstat button:disabled {"
    "  background: alpha(#1c71d8, 0.5); color: alpha(white, 0.6); }";

/*The Compile button in one state of compile_colors: class, background and text
color, then class and background for each of :hover and :active. Both are shades
of the state's own color, so that it still tells the state while the pointer
rests on the button after a click.*/
static const gchar* compile_state_css =
    "#tool_compile.%s button { background: %s; color: %s; }"
    "#tool_compile.%s button:hover { background: shade(%s, " SHADE_HOVER "); }"
    "#tool_compile.%s button:active { background: shade(%s, " SHADE_PRESSED "); }";

/*Without a tab. As specific as the first rule of compile_state_css, so it has to
come after it to win.*/
static const gchar* compile_disabled_css =
    "#tool_compile button:disabled {"
    "  background: alpha(#098842, 0.5); color: alpha(white, 0.6); }";

GummiGui* gui_init (GtkBuilder* builder) {
    g_return_val_if_fail (GTK_IS_BUILDER (builder), NULL);

    GtkWidget* hpaned;
    gint i = 0, wx = 0, wy = 0, width = 0, height = 0;

    GummiGui* g = g_new0 (GummiGui, 1);

    g->builder = builder;

    g->mainwindow =
        GTK_WINDOW (gtk_builder_get_object (builder, "mainwindow"));
    g->toolbar =
        GTK_WIDGET (gtk_builder_get_object (builder, "maintoolbar"));
    g->statusbar =
        GTK_STATUSBAR (gtk_builder_get_object (builder, "statusbar"));
    g->rightpane =
        GTK_BOX (gtk_builder_get_object (builder, "box_rightpane"));
    g->errorview =
        GTK_TEXT_VIEW (gtk_builder_get_object (builder, "errorview"));
    g->errorbuff =
        gtk_text_view_get_buffer (GTK_TEXT_VIEW (g->errorview));
    g->menu_spelling =
        GTK_CHECK_MENU_ITEM (gtk_builder_get_object (builder, "menu_spelling"));
    g->menu_snippets =
        GTK_CHECK_MENU_ITEM (gtk_builder_get_object (builder, "menu_snippets"));
    g->menu_toolbar =
        GTK_CHECK_MENU_ITEM (gtk_builder_get_object (builder, "menu_toolbar"));
    g->menu_statusbar =
        GTK_CHECK_MENU_ITEM (gtk_builder_get_object (builder, "menu_statusbar"));
    g->menu_rightpane =
        GTK_CHECK_MENU_ITEM (gtk_builder_get_object (builder, "menu_rightpane"));
    g->statusid =
        gtk_statusbar_get_context_id (GTK_STATUSBAR (g->statusbar), "Gummi");

    /*Packed from the right end, so INS comes first. Both are hidden until
    statusbar_update_position() finds a tab. The widths, in characters, hold
    "Ln 9999, Col 999" and "OVR", so that the labels to the left stay in place
    as the cursor moves; a longer text widens its label.*/
    g->overwritelabel = GTK_LABEL (gtk_label_new (NULL));
    gtk_label_set_width_chars (g->overwritelabel, 4);
    gtk_label_set_xalign (g->overwritelabel, 0);
    gtk_widget_set_margin_start (GTK_WIDGET (g->overwritelabel), 16);
    gtk_box_pack_end (GTK_BOX (g->statusbar), GTK_WIDGET (g->overwritelabel),
                      FALSE, FALSE, 0);
    g->positionlabel = GTK_LABEL (gtk_label_new (NULL));
    gtk_label_set_width_chars (g->positionlabel, 16);
    gtk_label_set_xalign (g->positionlabel, 1);
    gtk_box_pack_end (GTK_BOX (g->statusbar), GTK_WIDGET (g->positionlabel),
                      FALSE, FALSE, 0);

    /*Hidden until the first compile, so that a new window does not claim a
    state it has not reached. The status bar is no-show-all in gummi.glade,
    so the label is shown explicitly by statusbar_set_compile_state().*/
    g->compilelabel = GTK_LABEL (gtk_label_new (NULL));
    gtk_box_pack_end (GTK_BOX (g->statusbar), GTK_WIDGET (g->compilelabel),
                      FALSE, FALSE, 0);
    g->recent[0] =
        GTK_MENU_ITEM (gtk_builder_get_object (builder, "menu_recent1"));
    g->recent[1] =
        GTK_MENU_ITEM (gtk_builder_get_object (builder, "menu_recent2"));
    g->recent[2] =
        GTK_MENU_ITEM (gtk_builder_get_object (builder, "menu_recent3"));
    g->recent[3] =
        GTK_MENU_ITEM (gtk_builder_get_object (builder, "menu_recent4"));
    g->recent[4] =
        GTK_MENU_ITEM (gtk_builder_get_object (builder, "menu_recent5"));

    g->docstatswindow =
        GTK_WIDGET (gtk_builder_get_object (builder, "docstatswindow"));

    g->menu_runbibtex =
        GTK_MENU_ITEM (gtk_builder_get_object (builder, "menu_runbibtex"));
    g->menu_runmakeindex =
        GTK_MENU_ITEM (gtk_builder_get_object (builder, "menu_runmakeindex"));
    g->bibcompile =
        GTK_WIDGET (gtk_builder_get_object (builder, "bibcompile"));

    g->insens_widget_size = sizeof(insens_widgets_str) / sizeof(gchar*);
    g->insens_widgets = g_new0(GtkWidget*, g->insens_widget_size);

    for (i = 0; i < g->insens_widget_size; ++i)
        g->insens_widgets[i] =
            GTK_WIDGET(gtk_builder_get_object (builder, insens_widgets_str[i]));

    g->compilebutton =
        GTK_WIDGET (gtk_builder_get_object (builder, "tool_compile"));
    GString* button_css = g_string_new (pill_button_css);
    for (i = 0; i < G_N_ELEMENTS (compile_colors); ++i)
        g_string_append_printf (button_css, compile_state_css,
                compile_colors[i].css_class, compile_colors[i].background,
                compile_colors[i].foreground, compile_colors[i].css_class,
                compile_colors[i].background, compile_colors[i].css_class,
                compile_colors[i].background);
    g_string_append (button_css, compile_disabled_css);

    GtkCssProvider* css = gtk_css_provider_new ();
    gtk_css_provider_load_from_data (css, button_css->str, -1, NULL);
    g_string_free (button_css, TRUE);
    gtk_style_context_add_provider_for_screen (
            gtk_widget_get_screen (GTK_WIDGET (g->mainwindow)),
            GTK_STYLE_PROVIDER (css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref (css);

    g_signal_connect (g->mainwindow, "notify::is-active",
                      G_CALLBACK (on_mainwindow_active), NULL);

    g->menugui = menugui_init (builder);
    g->importgui = importgui_init (builder);
    g->previewgui = previewgui_init (builder);
    g->searchgui = searchgui_init (builder);
    g->gotogui = gotogui_init (builder);
    g->prefsgui = prefsgui_init (g->mainwindow);
    g->snippetsgui = snippetsgui_init (g->mainwindow);
    g->tabmanagergui = tabmanagergui_init (builder);
    g->infoscreengui = infoscreengui_init (builder);
    g->projectgui = projectgui_init (builder);

    gchar* icon_file = g_build_filename (GUMMI_DATA, "icons", "icon.png", NULL);
    gtk_window_set_icon_from_file (g->mainwindow, icon_file, NULL);
    g_free (icon_file);

    // set main window size and positioning:
    if (config_get_boolean ("Interface", "mainwindow_max")) {
        gtk_window_maximize (g->mainwindow);
    }
    else {
        gtk_window_resize (g->mainwindow,
                           config_get_integer ("Interface", "mainwindow_w"),
                           config_get_integer ("Interface", "mainwindow_h"));

        wx = config_get_integer ("Interface", "mainwindow_x");
        wy = config_get_integer ("Interface", "mainwindow_y");
        if (wx && wy) {
            gtk_window_move (g->mainwindow, wx, wy);
        }
        else {
            gtk_window_set_position (g->mainwindow, GTK_WIN_POS_CENTER);
        }
    }

    // use new css styling for errorview pane:
    gtk_widget_set_name (GTK_WIDGET (g->errorview), "errorview");

    GtkCssProvider *provider = gtk_css_provider_new ();
    GError* error = NULL;

    const gchar* css_data =
        "#errorview {\n"
        "   font: 12px 'Monospace';\n"
        "}\n";

    gtk_css_provider_load_from_data (provider, css_data, -1, &error);
    if (error == NULL) {
        GtkStyleContext *context;
        context = gtk_widget_get_style_context (GTK_WIDGET (g->errorview));

        gtk_style_context_add_provider (context,
                                        GTK_STYLE_PROVIDER (provider),
                                        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
    else {
        slog (L_ERROR, "%s\n", error->message);
    }
    g_object_unref (provider);

    gtk_window_get_size (g->mainwindow, &width, &height);

    hpaned= GTK_WIDGET (gtk_builder_get_object (builder, "hpaned"));
    gtk_paned_set_position (GTK_PANED (hpaned), (width/2));

    if (config_get_boolean ("Editor", "spelling"))
        gtk_check_menu_item_set_active (g->menu_spelling, TRUE);

    if (config_get_boolean ("Interface", "snippets")) {
        gtk_check_menu_item_set_active (g->menu_snippets, TRUE);
        gtk_widget_show (GTK_WIDGET (g->menu_snippets));
    }
    if (config_get_boolean ("Interface", "toolbar")) {
        gtk_check_menu_item_set_active (g->menu_toolbar, TRUE);
        gtk_widget_show (g->toolbar);
    } else {
        config_set_boolean ("Interface", "toolbar", FALSE);
        gtk_check_menu_item_set_active (g->menu_toolbar, FALSE);
        gtk_widget_hide (g->toolbar);
    }

    if (config_get_boolean ("Interface", "statusbar")) {
        gtk_check_menu_item_set_active (g->menu_statusbar, TRUE);
        gtk_widget_show (GTK_WIDGET (g->statusbar));
    } else {
        config_set_boolean ("Interface", "statusbar", FALSE);
        gtk_check_menu_item_set_active (g->menu_statusbar, FALSE);
        gtk_widget_hide (GTK_WIDGET (g->statusbar));
    }

    if (config_get_boolean ("Interface", "rightpane")) {
        gtk_check_menu_item_set_active (g->menu_rightpane, TRUE);
        gtk_widget_show (GTK_WIDGET (g->rightpane));
    } else {
        gtk_check_menu_item_set_active (g->menu_rightpane, FALSE);
        gtk_widget_hide (GTK_WIDGET (g->rightpane));
    }

    g->menu_autosync =
        GTK_CHECK_MENU_ITEM (gtk_builder_get_object (builder, "menu_autosync"));

    if (latex_can_synctex() && config_get_boolean ("Compile", "synctex")) {
        gtk_widget_set_sensitive (GTK_WIDGET (g->menu_autosync), TRUE);
        gboolean async = latex_use_synctex();
        gtk_check_menu_item_set_active (g->menu_autosync, (async? TRUE: FALSE));
    }

    g->recent_list[0] = g_strdup (config_get_string ("Misc", "recent1"));
    g->recent_list[1] = g_strdup (config_get_string ("Misc", "recent2"));
    g->recent_list[2] = g_strdup (config_get_string ("Misc", "recent3"));
    g->recent_list[3] = g_strdup (config_get_string ("Misc", "recent4"));
    g->recent_list[4] = g_strdup (config_get_string ("Misc", "recent5"));

    display_recent_files (g);

    return g;
}

void gui_main (GtkBuilder* builder) {
    #ifdef WIN32
    // force win32 builds to use a native looking theme
    g_object_set (gtk_settings_get_default(), "gtk-theme-name", "win32", NULL);
    #endif

    gtk_builder_connect_signals (builder, NULL);
    gtk_widget_show_all (GTK_WIDGET (gui->mainwindow));

    gtk_main ();
}



G_MODULE_EXPORT
void on_menu_autosync_toggled (GtkCheckMenuItem *menu_autosync, void* user) {
    if (gtk_check_menu_item_get_active(menu_autosync)) {
        config_set_boolean ("Preview", "autosync", TRUE);
    } else {
        config_set_boolean ("Preview", "autosync", FALSE);
    }
}

G_MODULE_EXPORT
void on_tab_notebook_switch_page (GtkNotebook *notebook, GtkWidget *nbpage, int pagenr, void *data) {
    slog (L_DEBUG, "Switched to environment at page %d\n", pagenr);
    /* Kill typesetter command */
    motion_kill_typesetter(gummi->motion);

    /*The indicator described the tab being left. previewgui_reset() below
    compiles the new tab, which sets the indicator again.*/
    statusbar_set_compile_state (COMPILE_UNKNOWN);

    /* set the active tab/editor pointers */
    tabmanager_set_active_tab (pagenr);

    /* update the title of the mainwindow */
    gui_set_filename_display (g_active_tab, TRUE, FALSE);

    /* clear the build log output window */
    gui_buildlog_set_text ("");

    previewgui_reset (gui->previewgui);

    /*The new tab's file may have changed while it was in the background.
    gdk_threads_add_idle() holds the GDK lock for the dialog, as
    on_mainwindow_active() explains.*/
    gdk_threads_add_idle (on_disk_check_idle, NULL);
}

G_MODULE_EXPORT
void on_right_notebook_switch_page(GtkNotebook *notebook, GtkWidget *nbpage,
                                   int page, void *data) {
    if (page == 2) {
        if (gummi_project_active ()) {
            //projectgui_enable (gummi->project, gui->projectgui);
        }
        else {
            //projectgui_disable (gummi->project, gui->projectgui);
        }
    }
}

/*Show tc's name on its tab if label, and in the window title if title and tc is
the active tab; autosave and closing a tab also save background tabs, whose
names do not belong in the title.*/
void gui_set_filename_display (GuTabContext* tc, gboolean title, gboolean label) {
    gchar* filetext = tabmanager_get_tabname (tc);

    if (label) tabmanagergui_update_label (tc->page, filetext);
    if (title && tc == g_active_tab)
        gui_set_window_title (tc->editor->filename, filetext);
}

void gui_set_window_title (const gchar* filename, const gchar* text) {
    gchar* dirname;
    gchar* title;

    if (filename != NULL) {
        dirname = g_strdup_printf("(%s)", g_path_get_dirname (filename));
        title = g_strdup_printf ("%s %s - %s", text, dirname,
                                                 C_PACKAGE_NAME);
    }
    else {
        title = g_strdup_printf ("%s - %s", text, C_PACKAGE_NAME);
    }
    gtk_window_set_title (gui->mainwindow, title);
    g_free (title);
}

void on_recovery_infobar_response (GtkInfoBar* bar, gint res, gpointer filename) {
    gchar* prev_workfile = iofunctions_get_swapfile (filename);

    if (res == GTK_RESPONSE_YES) {
        tabmanager_set_content (A_LOAD_OPT, filename, prev_workfile);
    }
    else { // NO
        tabmanager_set_content (A_LOAD, filename, NULL);
    }
    gui_recovery_mode_disable (bar);
}

void gui_recovery_mode_enable (GuTabContext* tab, const gchar* filename) {
    gchar* prev_workfile = iofunctions_get_swapfile (filename);

    slog (L_WARNING, "Swap file `%s' found.\n", prev_workfile);
    gchar* msg = g_strdup_printf (_("Swap file exists for %s, "
				"do you want to recover from it?"), filename);
    gtk_label_set_text (GTK_LABEL (tab->page->barlabel), msg);
    g_free (msg);

    gchar* data = g_strconcat (filename, NULL);
    tab->page->infosignal =
        g_signal_connect (g_active_tab->page->infobar, "response",
        G_CALLBACK (on_recovery_infobar_response), (gpointer)data);

    gtk_widget_set_sensitive (GTK_WIDGET (tab->editor->view), FALSE);
    gtk_widget_show (tab->page->infobar);
}

void gui_recovery_mode_disable (GtkInfoBar *infobar) {
    gint id = g_active_tab->page->infosignal;
    g_signal_handler_disconnect (infobar, id);

    gtk_widget_hide (GTK_WIDGET(infobar));
    gtk_widget_set_sensitive (GTK_WIDGET (g_active_editor->view), TRUE);
}

void gui_open_file (const gchar* filename) {
    if (!g_file_test(filename, G_FILE_TEST_EXISTS)) {
        slog(L_G_ERROR, "Failed to open file '%s': No such file or "
                "directory\n", filename);
        return;
    }

    tabmanager_create_tab (A_LOAD, filename, NULL);
    if (!gtk_widget_get_sensitive (GTK_WIDGET (gui->rightpane))) {
        gui_set_hastabs_sensitive (TRUE);
	}
}

/*Reloading a file that another program changed.

editor.c watches each tab's file and calls gui_check_disk_change() when the
active tab's file changes; switching tabs and the main window regaining focus
call it too.*/

/*Scroll the view that data is to its "gummi-reload-top" mark.*/
static gboolean on_reload_laid_out (gpointer data) {
    GtkTextView* view = GTK_TEXT_VIEW (data);
    GtkTextMark* mark = gtk_text_buffer_get_mark (
            gtk_text_view_get_buffer (view), "gummi-reload-top");

    if (mark) gtk_text_view_scroll_to_mark (view, mark, 0.0, TRUE, 0.0, 0.0);
    return G_SOURCE_REMOVE;
}

/*Replace tab's buffer with its file on disk, keeping the cursor and the top of
the view on the same line numbers. Returns FALSE, having shown why, if the file
could not be read.

tab is made active first, because the buffer's "changed" handler
(check_preview_timer) acts on the active tab. A file that cannot be read keeps
its old stamp, so that autosave does not overwrite a version the user has not
seen, and is marked disk_reload_failed, so that Gummi asks about it again only
when the file changes once more.*/
static gboolean gui_reload_file (GuTabContext* tab) {
    GuEditor* ec = tab->editor;
    GtkTextBuffer* buffer = GTK_TEXT_BUFFER (ec->buffer);
    GtkTextView* view = GTK_TEXT_VIEW (ec->view);
    GtkTextIter iter, line_end;
    GtkTextMark* top_mark = NULL;
    GdkRectangle visible;
    GError* err = NULL;
    gchar* raw = NULL;
    gsize length = 0;
    gchar* sum = NULL;
    gchar* text = NULL;
    gchar* status = NULL;
    gint cursor_line, cursor_col, top_line;

    if (tab != g_active_tab) {
        gtk_notebook_set_current_page (gui->tabmanagergui->notebook,
                g_list_index (gummi_get_all_tabs (), tab));
    }

    if (!g_file_get_contents (ec->filename, &raw, &length, &err)) {
        slog (L_G_ERROR, _("Cannot reload %s: %s\n\nGummi keeps its own "
              "version, and asks again when the file changes.\n"),
              ec->filename, err->message);
        g_error_free (err);
        ec->disk_reload_failed = TRUE;
        return FALSE;
    }
    /*The stamp is the checksum of the bytes loaded, as
    editor_disk_stamp_set() explains.*/
    sum = editor_disk_checksum (raw, length);
    text = iofunctions_decode_text (raw);
    g_free (raw);
    if (text == NULL) {
        slog (L_G_ERROR, _("Cannot reload %s: its text cannot be converted "
              "to UTF-8.\n\nGummi keeps its own version, and asks again when "
              "the file changes.\n"), ec->filename);
        ec->disk_reload_failed = TRUE;
        g_free (sum);
        return FALSE;
    }
    editor_disk_stamp_set (ec, sum);
    g_free (sum);

    gtk_text_buffer_get_iter_at_mark (buffer, &iter,
                                      gtk_text_buffer_get_insert (buffer));
    cursor_line = gtk_text_iter_get_line (&iter);
    cursor_col = gtk_text_iter_get_line_offset (&iter);
    gtk_text_view_get_visible_rect (view, &visible);
    gtk_text_view_get_line_at_y (view, &iter, visible.y, NULL);
    top_line = gtk_text_iter_get_line (&iter);

    editor_fill_buffer (ec, text);
    g_free (text);
    gtk_text_buffer_set_modified (buffer, FALSE);

    /*gtk_text_buffer_get_iter_at_line() gives the end of the buffer for a
    line past it, so a file that got shorter puts the cursor at its end.*/
    gtk_text_buffer_get_iter_at_line (buffer, &iter, cursor_line);
    line_end = iter;
    if (!gtk_text_iter_ends_line (&line_end))
        gtk_text_iter_forward_to_line_end (&line_end);
    if (cursor_col < gtk_text_iter_get_line_offset (&line_end))
        gtk_text_iter_set_line_offset (&iter, cursor_col);
    else
        iter = line_end;
    gtk_text_buffer_place_cursor (buffer, &iter);

    /*A mark, not an iter: the view has not laid out the new text yet, and
    only gtk_text_view_scroll_to_mark() waits for that. The mark is named
    and kept so that a pending scroll never refers to a deleted one.*/
    gtk_text_buffer_get_iter_at_line (buffer, &iter, top_line);
    top_mark = gtk_text_buffer_get_mark (buffer, "gummi-reload-top");
    if (top_mark == NULL)
        top_mark = gtk_text_buffer_create_mark (buffer, "gummi-reload-top",
                                                &iter, TRUE);
    else
        gtk_text_buffer_move_mark (buffer, top_mark, &iter);
    gtk_text_view_scroll_to_mark (view, top_mark, 0.0, TRUE, 0.0, 0.0);
    /*Once more when the view has laid out every line, which it does in an idle
    callback of a higher priority: until then it takes the lines above the mark
    to have no height, and the scroll ends far above.*/
    gdk_threads_add_idle_full (G_PRIORITY_LOW, on_reload_laid_out,
                               g_object_ref (view), g_object_unref);

    gui_set_filename_display (tab, TRUE, TRUE);
    status = g_strdup_printf (_("Reloaded %s"), ec->filename);
    statusbar_set_message (status);
    g_free (status);
    return TRUE;
}

/*Ask whether to reload ec's file; GTK_RESPONSE_YES means reload.*/
static gint disk_change_dialog (GuEditor* ec) {
    GtkWidget* dialog = NULL;
    gchar* name = g_path_get_basename (ec->filename);
    gboolean unsaved = editor_buffer_changed (ec);
    gint ret = 0;

    dialog = gtk_message_dialog_new (gui->mainwindow,
            GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
            unsaved ? GTK_MESSAGE_WARNING : GTK_MESSAGE_QUESTION,
            GTK_BUTTONS_NONE,
            _("%s was changed by another program."), name);
    gtk_message_dialog_format_secondary_text (GTK_MESSAGE_DIALOG (dialog),
            "%s", unsaved
            ? _("Reload to load the new version and discard your unsaved "
                "changes. Keep to stay with Gummi's version; saving it then "
                "replaces the other program's changes.")
            : _("Reload to load the new version. Keep to stay with Gummi's "
                "version; saving it then replaces the other program's "
                "changes."));
    gtk_dialog_add_buttons (GTK_DIALOG (dialog),
            _("_Keep Gummi's Version"), GTK_RESPONSE_NO,
            _("_Reload"), GTK_RESPONSE_YES, NULL);
    /*Enter never discards unsaved edits.*/
    gtk_dialog_set_default_response (GTK_DIALOG (dialog),
            unsaved ? GTK_RESPONSE_NO : GTK_RESPONSE_YES);
    gtk_window_set_title (GTK_WINDOW (dialog), _("File Changed on Disk"));

    ret = gtk_dialog_run (GTK_DIALOG (dialog));
    gtk_widget_destroy (dialog);
    g_free (name);
    return ret;
}

/*Tell the user that ec's file is gone from disk.*/
static void disk_missing_dialog (GuEditor* ec) {
    GtkWidget* dialog = NULL;
    gchar* name = g_path_get_basename (ec->filename);

    dialog = gtk_message_dialog_new (gui->mainwindow,
            GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
            GTK_MESSAGE_WARNING, GTK_BUTTONS_OK,
            _("%s was deleted or moved by another program."), name);
    gtk_message_dialog_format_secondary_text (GTK_MESSAGE_DIALOG (dialog),
            _("Gummi still has the text and now counts it as unsaved. Saving, "
              "or the next autosave, writes it to %s again."), ec->filename);
    gtk_window_set_title (GTK_WINDOW (dialog), _("File Deleted on Disk"));

    gtk_dialog_run (GTK_DIALOG (dialog));
    gtk_widget_destroy (dialog);
    g_free (name);
}

/*Offer to reload the active tab's file if another program changed it, and
report it if another program deleted it.

Runs only while the main window is active. A change made while the user works
in another program is reported when Gummi regains focus, as gedit does, so the
dialog never takes focus or keystrokes from that program; until then autosave
leaves the file alone. Any answer but Reload, including closing the dialog,
keeps Gummi's version and stamps the file as it was when the dialog opened, so
Gummi does not ask again until the file changes once more. A deleted file is
stamped as absent and its buffer marked unsaved, so that closing the tab asks
to save it; a file that reappears, even while the dialog is open, is then
offered for reload. A file that exists but cannot be read is not reported: it
may be a passing error, and autosave leaves it alone meanwhile. busy stops the
dialog's own main loop from stacking a second dialog; the while loop asks again
if the file changed once more while the dialog was open. After a reload that
failed it stops asking until the file changes again, since closing the error
dialog returns focus to the main window and would otherwise ask at once.*/
void gui_check_disk_change (void) {
    static gboolean busy = FALSE;
    GuTabContext* tab = g_active_tab;
    GuDiskState state = DISK_SAME;
    gchar* seen = NULL;

    if (busy || tab == NULL || !gtk_window_is_active (gui->mainwindow))
        return;
    busy = TRUE;
    while (tab == g_active_tab
            && (state = editor_disk_state (tab->editor, &seen)) != DISK_SAME
            && state != DISK_UNREADABLE) {
        if (state == DISK_MISSING) {
            disk_missing_dialog (tab->editor);
            editor_disk_stamp_set (tab->editor, NULL);
            gtk_text_buffer_set_modified (
                    GTK_TEXT_BUFFER (tab->editor->buffer), TRUE);
            gui_set_filename_display (tab, TRUE, TRUE);
        } else if (tab->editor->disk_reload_failed) {
            break;
        } else if (disk_change_dialog (tab->editor) == GTK_RESPONSE_YES) {
            if (!gui_reload_file (tab)) break;
        } else {
            editor_disk_stamp_set (tab->editor, seen);
        }
        g_free (seen);
        seen = NULL;
    }
    g_free (seen);
    busy = FALSE;
}

static gboolean on_disk_check_idle (gpointer user) {
    gui_check_disk_change ();
    return G_SOURCE_REMOVE;
}

/*An idle callback, so that the dialog's main loop does not run inside the
focus change. gdk_threads_add_idle(), not g_idle_add(): gtk_dialog_run()
releases and retakes the GDK lock, so it must be called with the lock held.
Under g_idle_add() it returned holding the lock, and Gummi deadlocked on its
next event.*/
static void on_mainwindow_active (GObject* window, GParamSpec* pspec,
                                  gpointer user) {
    if (gtk_window_is_active (GTK_WINDOW (window)))
        gdk_threads_add_idle (on_disk_check_idle, NULL);
}

/*Save tab, under a new name if saveas or if it has none. Returns TRUE if its
text is now on disk; FALSE if the user cancelled, chose to reload instead, or
the write failed, which is reported and leaves the tab unsaved.*/
gboolean gui_save_file (GuTabContext* tab, gboolean saveas) {
    gboolean saved = FALSE;
    gboolean new = FALSE;
    gchar* filename = NULL;
    gchar* pdfname = NULL;
    gchar* prev = NULL;
    gint ret = 0;

    if (saveas || !(filename = tab->editor->filename)) {
        if ((filename = get_save_filename (TYPE_LATEX))) {
            new = TRUE;
            if (!STR_EQU (filename + strlen (filename) -4, ".tex")) {
                prev = filename;
                filename = g_strdup_printf ("%s.tex", filename);
                g_free (prev);
            }
            if (utils_path_exists (filename)) {
                ret = utils_yes_no_dialog (
                        _("The file already exists. Overwrite?"));
                if (GTK_RESPONSE_YES != ret) goto cleanup;
            }
        } else goto cleanup;
    }

    gchar *text;
    GtkWidget* focus = NULL;
    GError* err = NULL;

    /*Check whether the file has been changed by (some) external program.
    A save under a new name has nothing to compare, and its overwrite was
    confirmed above.*/
    if (!new && editor_disk_state (tab->editor, NULL) == DISK_CHANGED) {
        // ask the user whether he want to save or reload
        ret = utils_save_reload_dialog (
                _("The content of the file has been changed externally. "
                  "Saving will remove any external modifications."));
        if (ret == GTK_RESPONSE_YES) {
            gui_reload_file (tab);
            goto cleanup;
        } else if (ret != GTK_RESPONSE_NO) {
            // cancel means: do nothing
            goto cleanup;
        }
    }

    focus = gtk_window_get_focus (gummi_get_gui ()->mainwindow);
    text = editor_grab_buffer (tab->editor);
    gtk_widget_grab_focus (focus);

    if (!iofunctions_save_file (gummi->io, filename, text, &err)) {
        slog (L_G_ERROR, _("Cannot save %s: %s\n\nThe document is still "
              "unsaved.\n"), filename, err->message);
        g_error_free (err);
        goto cleanup;
    }
    saved = TRUE;
    gtk_text_buffer_set_modified (GTK_TEXT_BUFFER (tab->editor->buffer), FALSE);
    /*Restamp before anything below can run the main loop and let the
    monitor's event for this write be taken for another program's.*/
    if (!new) editor_disk_stamp_update (tab->editor);

    if (config_get_boolean ("File", "autoexport")) {
        pdfname = g_strdup (filename);
        pdfname[strlen (pdfname) -4] = 0;
        latex_export_pdffile (gummi->latex, tab->editor, pdfname, FALSE);
    }
    if (new) tabmanager_update_tab (tab, filename);
    gui_set_filename_display (tab, TRUE, TRUE);
    gtk_widget_grab_focus (GTK_WIDGET (tab->editor->view));

    /*A save under a new name was stamped by tabmanager_update_tab().*/

cleanup:
    if (new) g_free (filename);
    g_free (pdfname);
    return saved;
}

void gui_set_hastabs_sensitive (gboolean enable) {
    gint i = 0;
    for (i = 0; i < gui->insens_widget_size; ++i) {
        gtk_widget_set_sensitive (gui->insens_widgets[i], enable);
    }
}

G_MODULE_EXPORT
void on_menu_bibupdate_activate (GtkWidget *widget, void * user) {
    biblio_compile_bibliography (gummi->biblio, g_active_editor);
}

/*These three serve the toolbar and the Edit menu, whose items are insensitive
without a tab; the check covers a call that bypasses that.*/
G_MODULE_EXPORT
void on_tool_textstyle_bold_activate (GtkWidget* widget, void* user) {
    if (g_active_editor)
        editor_toggle_textstyle (g_active_editor, TEXTSTYLE_BOLD);
}

G_MODULE_EXPORT
void on_tool_textstyle_italic_activate (GtkWidget* widget, void* user) {
    if (g_active_editor)
        editor_toggle_textstyle (g_active_editor, TEXTSTYLE_ITALIC);
}

G_MODULE_EXPORT
void on_tool_textstyle_underline_activate (GtkWidget* widget, void* user) {
    if (g_active_editor)
        editor_toggle_textstyle (g_active_editor, TEXTSTYLE_UNDERLINE);
}

G_MODULE_EXPORT
void on_tool_textstyle_left_activate (GtkWidget* widget, void* user) {
    editor_set_selection_textstyle (g_active_editor, "tool_left");
}

G_MODULE_EXPORT
void on_tool_textstyle_center_activate (GtkWidget* widget, void* user) {
    editor_set_selection_textstyle (g_active_editor, "tool_center");
}

G_MODULE_EXPORT
void on_tool_textstyle_right_activate (GtkWidget* widget, void* user) {
    editor_set_selection_textstyle (g_active_editor, "tool_right");
}

G_MODULE_EXPORT
void on_button_template_add_clicked (GtkWidget* widget, void* user) {
    template_add_new_entry (gummi->templ);
}

G_MODULE_EXPORT
void on_button_template_remove_clicked (GtkWidget* widget, void* user) {
    template_remove_entry (gummi->templ);
}

G_MODULE_EXPORT
void on_button_template_open_clicked (GtkWidget* widget, void* user) {
    gchar* status = NULL;
    gchar* templ_name = template_get_selected_path (gummi->templ);

    if (templ_name) {
        /* add Loading message to status bar */
        status = g_strdup_printf (_("Loading template ..."));
        statusbar_set_message (status);
        g_free (status);

        tabmanager_create_tab (A_LOAD_OPT, NULL, templ_name);
        gtk_widget_hide (GTK_WIDGET (gummi->templ->templatewindow));
    }
    g_free(templ_name);

    if (!gtk_widget_get_sensitive (GTK_WIDGET (gui->rightpane)))
        gui_set_hastabs_sensitive (TRUE);
}

/*Also the handler of the window's delete-event. TRUE keeps GTK from destroying the
window, which would come up blank the next time.*/
G_MODULE_EXPORT
gboolean on_button_template_close_clicked (GtkWidget* widget, void* user) {
    gtk_widget_set_sensitive (GTK_WIDGET (gummi->templ->template_add), TRUE);
    gtk_widget_set_sensitive (GTK_WIDGET (gummi->templ->template_remove), TRUE);
    gtk_widget_set_sensitive (GTK_WIDGET (gummi->templ->template_open), TRUE);
    gtk_widget_hide (GTK_WIDGET (gummi->templ->templatewindow));
    return TRUE;
}

G_MODULE_EXPORT
void on_template_rowitem_edited (GtkWidget* widget, gchar *path, gchar* filenm,
        void* user) {
    GtkTreeIter iter;
    GtkTreeModel* model = NULL;
    GtkTreeSelection* selection = NULL;
    gchar* text = NULL;

    gchar* filepath = g_build_filename (C_GUMMI_TEMPLATEDIR, filenm, NULL);

    model = gtk_tree_view_get_model (gummi->templ->templateview);
    selection = gtk_tree_view_get_selection (gummi->templ->templateview);

    if (gtk_tree_selection_get_selected (selection, &model, &iter)) {
        gtk_list_store_set (gummi->templ->list_templates, &iter, 0, filenm, 1,
                filepath, -1);
        text = editor_grab_buffer (g_active_editor);
        template_create_file (gummi->templ, filenm, text);
    }
    g_free (text);
    g_free (filepath);
}

G_MODULE_EXPORT
void on_template_cursor_changed (GtkTreeView *tree, gpointer data) {

	if (gtk_tree_view_get_selection (tree)) {
        gtk_widget_set_sensitive (gummi->templ->template_open, TRUE);
    }
}


G_MODULE_EXPORT
void on_bibcolumn_clicked (GtkWidget* widget, void* user) {
    gint id = gtk_tree_view_column_get_sort_column_id
        (GTK_TREE_VIEW_COLUMN (widget));
    gtk_tree_view_column_set_sort_column_id
        (GTK_TREE_VIEW_COLUMN (widget), id);
}

G_MODULE_EXPORT
void on_button_biblio_compile_clicked (GtkWidget* widget, void* user) {
    gummi->biblio->progressval = 0.0;

    gtk_widget_set_sensitive (widget, FALSE);
    g_timeout_add (10, on_bibprogressbar_update, widget);

    if (biblio_compile_bibliography (gummi->biblio, g_active_editor)) {
        statusbar_set_message (_("Compiling bibliography file.."));
        // NOTE gtk3s bar doesn't place text inside the widget anymore :/
        //gtk_progress_bar_set_text (gummi->biblio->progressbar,
        //        _("Bibliography compiled without errors"));
        motion_force_compile (gummi->motion);
    } else {
        statusbar_set_message
        (_("Error compiling bibliography file or none detected.."));
        // NOTE gtk3s bar doesn't place text inside the widget anymore :/
        //gtk_progress_bar_set_text (gummi->biblio->progressbar,
        //        _("Error compiling bibliography file"));
    }
}

G_MODULE_EXPORT
void on_button_biblio_detect_clicked (GtkWidget* widget, void* user) {
    gummi->biblio->progressval = 0.0;
    g_timeout_add (2, on_bibprogressbar_update, widget);

    if (!biblio_update (gummi->biblio, g_active_editor)) {
        statusbar_set_message
        (_("No bibliography file detected in document.."));
    }
}

G_MODULE_EXPORT
void on_bibreference_clicked (GtkTreeView* view, GtkTreePath* Path,
        GtkTreeViewColumn* column, void* user) {
    GtkTreeIter iter;
    gchar* value;
    gchar* out;
    GtkTreeModel* model = GTK_TREE_MODEL (gummi->biblio->list_biblios);
    GtkTreeSelection* selection = gtk_tree_view_get_selection (view);

    gtk_tree_selection_get_selected (selection, &model, &iter);
    gtk_tree_model_get (model, &iter, 0, &value, -1);
    out = g_strdup_printf ("\\cite{%s}", value);
    gtk_text_buffer_insert_at_cursor (g_e_buffer, out, strlen (out));
    g_free (out);
}

static gboolean visible_func (GtkTreeModel *model, GtkTreeIter  *iter, gpointer data) {
    gboolean row_visible = FALSE;
    gchar* title;
    gchar* author;
    gchar* year;

    /* make all entries visible again when filter buffer is empty */
    if (strlen(data) == 0) return TRUE;

    gtk_tree_model_get (model, iter, 1, &title, 2, &author, 3, &year, -1);
    if (utils_subinstr (data, title , TRUE)) row_visible = TRUE;
    if (utils_subinstr (data, author , TRUE)) row_visible = TRUE;
    if (utils_subinstr (data, year , TRUE)) row_visible = TRUE;

    g_free(title);
    g_free(author);
    g_free(year);

    return row_visible;
}

G_MODULE_EXPORT
void on_biblio_filter_changed (GtkWidget* widget, void* user) {
    GtkTreeModel *filter;

    const gchar *entry = gtk_entry_get_text(GTK_ENTRY(widget));
    filter = gtk_tree_model_filter_new (
            GTK_TREE_MODEL(gummi->biblio->list_biblios),NULL);
    gtk_tree_model_filter_set_visible_func(
            GTK_TREE_MODEL_FILTER(filter), visible_func, (gpointer)entry, NULL);
    gtk_tree_view_set_model (
            GTK_TREE_VIEW( gummi->biblio->biblio_treeview ),filter);
    g_object_unref (G_OBJECT(filter));
}

void typesetter_setup (void) {
    // change the pref gui options on changing typesetter:
    gboolean status = texlive_active();
    gtk_widget_set_sensitive (GTK_WIDGET (gui->menu_runbibtex), status);
    gtk_widget_set_sensitive (GTK_WIDGET (gui->menu_runmakeindex), status);
    gtk_widget_set_sensitive (GTK_WIDGET (gui->prefsgui->opt_shellescape),
                              status);

    if (config_get_boolean ("Compile", "synctex")) {
        gtk_toggle_button_set_active (gui->prefsgui->opt_synctex, TRUE);
    }
    else {
        gtk_toggle_button_set_active (gui->prefsgui->opt_synctex, FALSE);
    }
    gtk_widget_set_sensitive (GTK_WIDGET (gui->prefsgui->opt_synctex), TRUE);

    slog (L_INFO, "Typesetter %s configured\n",
                   config_get_string ("Compile", "typesetter"));
}

gboolean on_bibprogressbar_update (void* data) {
    gummi->biblio->progressval += 0.01;

    gtk_progress_bar_set_fraction(gummi->biblio->progressbar,
                                  gummi->biblio->progressval);

    if (gummi->biblio->progressval >= 1) {
        gtk_widget_set_sensitive (data, TRUE);
        return FALSE;
    }
    return TRUE;
}

gint check_for_save (GuEditor* editor) {
    GtkWidget* dialog;
    gint ret = 0;

    if (editor && editor_buffer_changed (editor)){
        dialog = gtk_message_dialog_new (gui->mainwindow,
                     GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                     GTK_MESSAGE_QUESTION,
                     GTK_BUTTONS_NONE,
                     _("This document has unsaved changes"));

        gtk_message_dialog_format_secondary_text (GTK_MESSAGE_DIALOG (dialog),
                                    _("Do you want to save the changes to %s before closing?"),
                                     editor->filename != NULL ? g_path_get_basename (editor->filename) : _("this document"));

        gtk_dialog_add_buttons (GTK_DIALOG (dialog),
                                _("_Close without Saving"), GTK_RESPONSE_NO,
                                _("_Cancel"), GTK_RESPONSE_CANCEL,
                                _("_Save As"), GTK_RESPONSE_YES,
                                NULL);

        gtk_dialog_set_default_response (GTK_DIALOG (dialog), GTK_RESPONSE_YES);

        ret = gtk_dialog_run (GTK_DIALOG (dialog));
        gtk_widget_destroy (dialog);
    }
    return ret;
}

gchar* get_open_filename (GuFilterType type) {
    GtkFileChooser* chooser = NULL;
    gchar* active_cwd = NULL;
    gchar* filename = NULL;


    /* check if both active_editor and filename are defined. when zero tabs
     * are open, the g_active_editor object is destroyed causing a segfault
     * on the (filename != null) check. */
    if (g_active_editor != NULL && g_active_editor->filename != NULL) {
       active_cwd = g_path_get_dirname(g_active_editor->filename);
    }

    const gchar* chooser_title[] = {
        _("Open LaTeX document"),
        "shouldn't happen",
        "shouldn't happen",
        _("Select an image to insert"),
        _("Select bibliography file"),
        _("Select project file")
    };

    chooser = GTK_FILE_CHOOSER (gtk_file_chooser_dialog_new (
                chooser_title[type],
                gui->mainwindow,
                GTK_FILE_CHOOSER_ACTION_OPEN,
                _("_Cancel"), GTK_RESPONSE_CANCEL,
                _("_Open"), GTK_RESPONSE_OK,
                NULL));

    file_dialog_set_filter (chooser, type);
    if (active_cwd)
        gtk_file_chooser_set_current_folder (chooser, active_cwd);
    else
        gtk_file_chooser_set_current_folder (chooser, g_get_home_dir ());

    if (gtk_dialog_run (GTK_DIALOG (chooser)) == GTK_RESPONSE_OK)
        filename = gtk_file_chooser_get_filename (GTK_FILE_CHOOSER (chooser));

    if (filename) {
        g_free (active_cwd);
    }

    gtk_widget_destroy (GTK_WIDGET (chooser));
    return filename;
}

gchar* get_save_filename (GuFilterType type) {
    GtkFileChooser* chooser = NULL;
    gchar* filename = NULL;

    const gchar* chooser_title[] = {
        _("Save LaTeX document"),
        _("Save as LaTeX document"),
        _("Export to PDF"),
        "shouldn't happen",
        "shouldn't happen",
        _("Create project")
    };

    chooser = GTK_FILE_CHOOSER (gtk_file_chooser_dialog_new (
                chooser_title[type],
                gui->mainwindow,
                GTK_FILE_CHOOSER_ACTION_SAVE,
                _("_Cancel"), GTK_RESPONSE_CANCEL,
                _("_Save"), GTK_RESPONSE_OK,
                NULL));

    file_dialog_set_filter (chooser, type);
    gtk_file_chooser_set_current_folder (chooser, g_get_home_dir ());

    if (g_active_editor->filename) {
        gchar* dirname = g_path_get_dirname (g_active_editor->filename);
        gchar* basename = g_path_get_basename (g_active_editor->filename);

        gtk_file_chooser_set_current_folder (chooser, dirname);

        if (TYPE_PDF == type) {
            basename[strlen (basename) -4] = 0;
            gchar* path = g_strdup_printf ("%s.pdf", basename);
            gtk_file_chooser_set_current_name (chooser, path);
            g_free (path);
        } else if (TYPE_LATEX_SAVEAS == type)
            gtk_file_chooser_set_current_name (chooser, basename);

        g_free (dirname);
        g_free (basename);
    }
    else {
        gchar *unsaved = g_strdup_printf (_("Unsaved Document"));
        if (type == TYPE_PDF)
            unsaved = g_strconcat (unsaved, ".pdf", NULL);
        if (type == TYPE_LATEX)
            unsaved = g_strconcat (unsaved, ".tex", NULL);
        gtk_file_chooser_set_current_name (chooser, unsaved);
    }

    if (gtk_dialog_run (GTK_DIALOG (chooser)) == GTK_RESPONSE_OK)
        filename = gtk_file_chooser_get_filename (GTK_FILE_CHOOSER (chooser));

    gtk_widget_destroy (GTK_WIDGET (chooser));
    return filename;
}

void file_dialog_set_filter (GtkFileChooser* dialog, GuFilterType type) {
    GtkFileFilter* filter = gtk_file_filter_new ();

    switch (type) {
        case TYPE_LATEX:
        case TYPE_LATEX_SAVEAS:
            gtk_file_filter_set_name (filter, _("LaTeX files"));
            gtk_file_filter_add_pattern (filter, "*.tex");
            gtk_file_chooser_add_filter (dialog, filter);
            gtk_file_chooser_set_filter (dialog, filter);
            break;

        case TYPE_PDF:
            gtk_file_filter_set_name (filter, _(("PDF files")));
            gtk_file_filter_add_pattern (filter, "*.pdf");
            gtk_file_chooser_add_filter (dialog, filter);
            gtk_file_chooser_set_filter (dialog, filter);
            break;

        case TYPE_IMAGE:
            /* Only \insertgraphics uses this section now. Make sure
             * the patterns & mimes are correct before assigning it
			 * for other functions */
            gtk_file_filter_set_name (filter, _("Supported Image files"));

            /* Pdflatex supports different formats than pure latex */
            if (latex_method_active ("texpdf")) {
				gtk_file_filter_add_pattern (filter, "*.jpg");
				gtk_file_filter_add_pattern (filter, "*.jpeg");
				gtk_file_filter_add_pattern (filter, "*.png");
				gtk_file_filter_add_pattern (filter, "*.pdf");
			}
			gtk_file_filter_add_pattern (filter, "*.eps");
            gtk_file_chooser_add_filter (dialog, filter);
            gtk_file_chooser_set_filter (dialog, filter);
            break;

        case TYPE_BIBLIO:
            gtk_file_filter_set_name (filter, _("Bibtex files"));
            gtk_file_filter_add_pattern (filter, "*.bib");
            gtk_file_chooser_add_filter (dialog, filter);
            gtk_file_chooser_set_filter (dialog, filter);
            break;
        case TYPE_PROJECT:
            gtk_file_filter_set_name (filter, _("Gummi project files"));
            gtk_file_filter_add_pattern (filter, "*.gummi");
            gtk_file_chooser_add_filter (dialog, filter);
            gtk_file_chooser_set_filter (dialog, filter);
            break;
    }
}

void add_to_recent_list (const gchar* filename) {
    if (!filename) return;
    gint i = 0;
    /* check if it already exists */
    for (i = 0; i < 5; ++i)
        if (STR_EQU (filename, gui->recent_list[i]))
            return;

    /* add to recent list */
    g_free (gui->recent_list[RECENT_FILES_NUM -1]);
    for (i = RECENT_FILES_NUM -2; i >= 0; --i)
        gui->recent_list[i + 1] = gui->recent_list[i];
    gui->recent_list[0] = g_strdup (filename);
    display_recent_files (gui);
}

void display_recent_files (GummiGui* gui) {
    gchar* tstr = 0;
    gchar* basename = 0;
    gint i = 0, count = 0;

    for (i = 0; i < 5; ++i)
        gtk_widget_hide (GTK_WIDGET (gui->recent[i]));

    for (i = 0; i < RECENT_FILES_NUM; ++i) {
        if (!STR_EQU (gui->recent_list[i], "__NULL__")) {
            basename = g_path_get_basename (gui->recent_list[i]);
            tstr = g_strdup_printf ("%d. %s", count + 1, basename);
            gtk_menu_item_set_label (gui->recent[i], tstr);
            gtk_widget_set_tooltip_text (GTK_WIDGET (gui->recent[i]),
                                        gui->recent_list[i]);
            gtk_widget_show (GTK_WIDGET (gui->recent[i]));
            g_free (tstr);
            g_free (basename);
            ++count;
        }
    }
    // update recent files
    for (i = 0; i < RECENT_FILES_NUM; ++i) {
        tstr = g_strdup_printf ("recent%d", i + 1);
        config_set_string ("Misc", tstr, gui->recent_list[i]);
        g_free (tstr);
    }
}

void gui_buildlog_set_text (const gchar *message) {
    if (message) {
        GtkTextIter iter;
        GtkTextMark *mark;
        
        gtk_text_buffer_set_text (gui->errorbuff, message, -1);
        gtk_text_buffer_get_end_iter (gui->errorbuff, &iter);
        
        // scrolling to the end used to cause bug #252 but seems ok now:
        mark = gtk_text_buffer_create_mark(gui->errorbuff, NULL, &iter, FALSE);
        gtk_text_view_scroll_to_mark (gui->errorview, mark, 0.25, FALSE, 0, 0);
    }
}

void statusbar_set_message (const gchar *message) {
    gtk_statusbar_push (GTK_STATUSBAR (gui->statusbar), gui->statusid, message);
    g_timeout_add_seconds (4, statusbar_del_message, NULL);
}

gboolean statusbar_del_message (void* user) {
    gtk_statusbar_pop (GTK_STATUSBAR (gui->statusbar), gui->statusid);
    return FALSE;
}

/*Show the line and column of the active tab's cursor, and whether typing there
inserts (INS) or overwrites (OVR). Without a tab, show neither.

Both numbers start at 1. The column is the one seen on the screen, as in gedit:
a tab character counts up to the next tab stop.*/
void statusbar_update_position (void) {
    GuEditor* ec = gummi_get_active_editor ();
    GtkTextIter cursor;
    gchar* text;

    gtk_widget_set_visible (GTK_WIDGET (gui->positionlabel), ec != NULL);
    gtk_widget_set_visible (GTK_WIDGET (gui->overwritelabel), ec != NULL);
    if (ec == NULL) return;

    editor_get_current_iter (ec, &cursor);
    text = g_strdup_printf (_("Ln %d, Col %d"),
            gtk_text_iter_get_line (&cursor) + 1,
            (gint) gtk_source_view_get_visual_column (ec->view, &cursor) + 1);
    gtk_label_set_text (gui->positionlabel, text);
    g_free (text);
    gtk_label_set_text (gui->overwritelabel,
            gtk_text_view_get_overwrite (ec_view) ? _("OVR") : _("INS"));
}

/*Give the Compile button the color of state; COMPILE_UNKNOWN restores its own.*/
static void compile_button_set_state (GuCompileState state) {
    GtkStyleContext* style = gtk_widget_get_style_context (gui->compilebutton);

    for (guint i = 0; i < G_N_ELEMENTS (compile_colors); ++i) {
        if (i == state)
            gtk_style_context_add_class (style, compile_colors[i].css_class);
        else
            gtk_style_context_remove_class (style, compile_colors[i].css_class);
    }
}

/*Show state on the compile indicator, naming the typesetter of the run, and on
the Compile button.

Runs on the main thread only: the compile thread reaches it through
statusbar_queue_compile_state(). The typesetter's name is
gui->compiletypesetter, which on_compile_state() takes from the run itself, so
changing the typesetter in Preferences during a run does not relabel it.*/
void statusbar_set_compile_state (GuCompileState state) {
    const gchar* typesetter = gui->compiletypesetter ? gui->compiletypesetter
                                                     : "";
    gchar* text = NULL;
    gchar* markup = NULL;

    compile_button_set_state (state);

    switch (state) {
        case COMPILE_RUNNING:
            text = g_strdup_printf (_("Compiling with %s…"), typesetter);
            break;
        case COMPILE_OK:
            text = g_strdup_printf (_("Compiled with %s"), typesetter);
            break;
        case COMPILE_FAILED:
            text = g_strdup_printf (_("%s reported errors"), typesetter);
            break;
        case COMPILE_NOT_STARTED:
            text = g_strdup (_("Not compiled: no \\documentclass"));
            break;
        case COMPILE_UNKNOWN:
            gtk_widget_hide (GTK_WIDGET (gui->compilelabel));
            return;
    }

    /*The spaces pad the colored block, since a Pango span has no padding.*/
    markup = g_markup_printf_escaped (
            "<span background=\"%s\" foreground=\"%s\">  %s  </span>",
            compile_colors[state].background, compile_colors[state].foreground,
            text);
    gtk_label_set_markup (gui->compilelabel, markup);
    gtk_widget_show (GTK_WIDGET (gui->compilelabel));

    g_free (markup);
    g_free (text);
}

/*A compile indicator update on its way from the compile thread.*/
typedef struct {
    guint serial; // GuEditor.serial of the tab compiled
    GuCompileState state;
    gchar* typesetter; // owned; NULL except with COMPILE_RUNNING
} GuCompileReport;

/*Show a queued update, unless its tab is no longer the active one.

The update may have been queued just before a tab switch and run just after
it, and it then describes the tab that was left; the new tab's own run sets the
indicator. Idle callbacks run in the order they were queued, so of one tab's
updates the latest is shown last. The tab is named by its editor's serial
rather than its address, which a tab opened after the compiled one closed
could reuse.*/
static gboolean on_compile_state (gpointer data) {
    GuCompileReport* report = data;
    GuEditor* active = gummi_get_active_editor ();

    if (active != NULL && report->serial == active->serial) {
        if (report->typesetter) {
            g_free (gui->compiletypesetter);
            gui->compiletypesetter = report->typesetter;
            report->typesetter = NULL;
        }
        statusbar_set_compile_state (report->state);
    }
    g_free (report->typesetter);
    g_free (report);
    return G_SOURCE_REMOVE;
}

/*Set the compile indicator to state for a run of the editor with this serial,
from any thread.

typesetter names the program, for COMPILE_RUNNING only; NULL otherwise. The
update waits for the main loop and is dropped if that editor is not then the
active tab's, as on_compile_state() explains.*/
void statusbar_queue_compile_state (guint serial, GuCompileState state,
                                    const gchar* typesetter) {
    GuCompileReport* report = g_new0 (GuCompileReport, 1);

    report->serial = serial;
    report->state = state;
    report->typesetter = g_strdup (typesetter);
    gdk_threads_add_idle (on_compile_state, report);
}

/**
 * @brief "changed" signal callback for editor->buffer
 * Automatically check whether to start timer if buffer changed.
 * Also set_modified for buffer
 */
void check_preview_timer (void) {
    g_return_if_fail (g_active_tab != NULL);

    gtk_text_buffer_set_modified (g_e_buffer, TRUE);
    gummi->latex->modified_since_compile = TRUE;

    gui_set_filename_display (g_active_tab, TRUE, TRUE);

    motion_start_timer (gummi->motion);
}
