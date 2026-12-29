/**
 * @file    completion.h
 * @brief   complete labels in \ref{} and bibliography keys in \cite{}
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

#ifndef __GUMMI_COMPLETION_H__
#define __GUMMI_COMPLETION_H__

#include <gtksourceview/gtksource.h>

/*Offer commands in view while the name of one is typed, labels while the
argument of a reference command such as \ref{} is, and bibliography keys while
that of a citation command such as \cite{} is.*/
void completion_attach (GtkSourceView* view);

/*Prepare view, which had completion_attach(), to be destroyed.*/
void completion_detach (GtkSourceView* view);

/*Whether cursor is in the braces of a reference or citation command.*/
gboolean completion_in_reference (const GtkTextIter* cursor);

/*Return the title that starts at p, LaTeX text, as it reads on the page, on one
line and cut to a length that fits a list. It ends at a closing brace that does
not match one in it. Returns NULL if the title is blank.*/
gchar* completion_title_text (const gchar* p);

#endif /* __GUMMI_COMPLETION_H__ */
