/**
 * @file   gui-goto.h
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

#ifndef __GUMMI_GUI_GOTO_H__
#define __GUMMI_GUI_GOTO_H__

#include <gtk/gtk.h>

typedef struct _GuGotoGui GuGotoGui;

/*Search > Go to Line. The last three members describe the active tab when the
popover opened.*/
struct _GuGotoGui {
    GtkWidget* notebook; // of the document tabs; the popover points into it
    GtkWidget* popover;
    GtkEntry* entry;
    gint line; // of the cursor, from 0; "+5" and "-5" count from it
    gint insert; // offset of the cursor, which Escape restores
    gint bound; // offset of the other end of the selection, or the same
};

GuGotoGui* gotogui_init (GtkBuilder* builder);
void gotogui_main (GuGotoGui* g);
void gotogui_close (GuGotoGui* g);

#endif /* __GUMMI_GUI_GOTO_H__ */
