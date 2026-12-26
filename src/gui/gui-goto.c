/**
 * @file   gui-goto.c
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

/*Search > Go to Line, Ctrl+I, modeled on gedit 48.1: an entry in the top right
corner of the text, which moves the cursor as a number is typed. Return, or a
click elsewhere, closes it; Escape also puts the cursor back. What may be typed
is described at editor_goto().*/

#include "gui-goto.h"

#include <glib.h>
#include <gtk/gtk.h>

#include "editor.h"
#include "environment.h"
#include "utils.h"

#include "gui-main.h"

extern Gummi* gummi;

/*Width of the entry in characters: room for "+99999:999". A longer text
scrolls.*/
#define ENTRY_CHARS 10

/*Put the cursor and the selection back where they were when the popover opened.
The selection goes as soon as the entry selects its own text. The view stays in
place if the cursor has not moved.*/
static void restore_place (GuGotoGui* g) {
    GtkTextIter insert, bound;
    gboolean moved;

    editor_get_current_iter (g_active_editor, &insert);
    moved = gtk_text_iter_get_offset (&insert) != g->insert;

    gtk_text_buffer_get_iter_at_offset (g_e_buffer, &insert, g->insert);
    gtk_text_buffer_get_iter_at_offset (g_e_buffer, &bound, g->bound);
    gtk_text_buffer_select_range (g_e_buffer, &insert, &bound);
    if (moved) editor_scroll_to_cursor (g_active_editor);
}

static void mark_error (GuGotoGui* g, gboolean error) {
    GtkStyleContext* context = gtk_widget_get_style_context (GTK_WIDGET (g->entry));

    if (error)
        gtk_style_context_add_class (context, GTK_STYLE_CLASS_ERROR);
    else
        gtk_style_context_remove_class (context, GTK_STYLE_CLASS_ERROR);
}

static void on_entry_changed (GtkEditable* editable, GuGotoGui* g) {
    const gchar* text = gtk_entry_get_text (g->entry);

    if (*text) {
        mark_error (g, !editor_goto (g_active_editor, text, g->line));
    }
    else {
        mark_error (g, FALSE);
        restore_place (g);
    }
}

static void on_entry_activate (GtkEntry* entry, GuGotoGui* g) {
    gotogui_close (g);
}

/*On the popover, which gets a key before the entry does and closes itself at
Escape.*/
static gboolean on_popover_key_press (GtkWidget* popover, GdkEventKey* event,
        GuGotoGui* g) {
    if (event->keyval != GDK_KEY_Escape) return FALSE;
    restore_place (g);
    gotogui_close (g);
    return TRUE;
}

/*A key gets here from the entry only if the entry has no use for it. Such a key
closes the popover and then works as a shortcut, so that Ctrl+S saves, but does
not reach the text, where Tab would insert a tab character.*/
static gboolean on_mainwindow_key_press (GtkWidget* window, GdkEventKey* event,
        GuGotoGui* g) {
    if (!gtk_widget_is_focus (GTK_WIDGET (g->entry))) return FALSE;
    if (event->is_modifier) return FALSE; // Ctrl alone; the key it modifies follows
    gotogui_close (g);
    gtk_window_activate_key (GTK_WINDOW (window), event);
    return TRUE;
}

GuGotoGui* gotogui_init (GtkBuilder* builder) {
    g_return_val_if_fail (GTK_IS_BUILDER (builder), NULL);

    GuGotoGui* g = g_new0 (GuGotoGui, 1);
    GtkWidget* box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* label = gtk_label_new_with_mnemonic (_("_Line:"));

    g->notebook = GTK_WIDGET (gtk_builder_get_object (builder, "tab_notebook"));
    g->entry = GTK_ENTRY (gtk_entry_new ());
    gtk_entry_set_width_chars (g->entry, ENTRY_CHARS);
    gtk_widget_set_tooltip_text (GTK_WIDGET (g->entry),
            _("A line, such as 120; 120:8 for its column 8; "
              "+5 or -5 for lines down or up"));
    gtk_label_set_mnemonic_widget (GTK_LABEL (label), GTK_WIDGET (g->entry));
    gtk_container_set_border_width (GTK_CONTAINER (box), 6);
    gtk_box_pack_start (GTK_BOX (box), label, FALSE, FALSE, 0);
    gtk_box_pack_start (GTK_BOX (box), GTK_WIDGET (g->entry), TRUE, TRUE, 0);
    gtk_widget_show_all (box);

    g->popover = gtk_popover_new (g->notebook);
    gtk_popover_set_position (GTK_POPOVER (g->popover), GTK_POS_BOTTOM);
    gtk_container_add (GTK_CONTAINER (g->popover), box);

    g_signal_connect (g->entry, "changed", G_CALLBACK (on_entry_changed), g);
    g_signal_connect (g->entry, "activate", G_CALLBACK (on_entry_activate), g);
    g_signal_connect (g->popover, "key-press-event",
            G_CALLBACK (on_popover_key_press), g);
    g_signal_connect (gtk_builder_get_object (builder, "mainwindow"),
            "key-press-event", G_CALLBACK (on_mainwindow_key_press), g);
    return g;
}

/*Open the popover in the top right corner of the active tab's text, with the
number of the cursor's line selected, so that typing replaces it.*/
void gotogui_main (GuGotoGui* g) {
    GtkTextIter insert, bound;
    GdkRectangle corner = { 0, 0, 1, 1 };
    GtkWidget* text;
    gchar* number;
    gint width = 0;

    if (!g_active_editor) return; // no tab is open

    /*After a click elsewhere the popover takes a moment to fade away. Shown
    again meanwhile, it would vanish all the same.*/
    gotogui_close (g);

    editor_get_current_iter (g_active_editor, &insert);
    gtk_text_buffer_get_iter_at_mark (g_e_buffer, &bound,
            gtk_text_buffer_get_selection_bound (g_e_buffer));
    g->line = gtk_text_iter_get_line (&insert);
    g->insert = gtk_text_iter_get_offset (&insert);
    g->bound = gtk_text_iter_get_offset (&bound);

    /*Blocked, because the cursor stays where it is until something is typed.*/
    number = g_strdup_printf ("%d", g->line + 1);
    g_signal_handlers_block_by_func (g->entry, on_entry_changed, g);
    gtk_entry_set_text (g->entry, number);
    g_signal_handlers_unblock_by_func (g->entry, on_entry_changed, g);
    g_free (number);
    mark_error (g, FALSE);

    /*Shown first, since a hidden widget has no width; this also gives the entry
    the focus. The popover is centered on the point that it points to.*/
    gtk_widget_show (g->popover);
    text = g_active_tab->page->scrollw;
    gtk_widget_get_preferred_width (g->popover, NULL, &width);
    gtk_widget_translate_coordinates (text, g->notebook,
            gtk_widget_get_allocated_width (text) - width / 2, 0,
            &corner.x, &corner.y);
    gtk_popover_set_pointing_to (GTK_POPOVER (g->popover), &corner);

    gtk_editable_select_region (GTK_EDITABLE (g->entry), 0, -1);
}

/*Close the popover, if it is open, and leave the cursor where it is.*/
void gotogui_close (GuGotoGui* g) {
    if (!gtk_widget_get_visible (g->popover)) return;
    gtk_widget_hide (g->popover);
    if (g_active_editor) gtk_widget_grab_focus (GTK_WIDGET (g_active_editor->view));
}
