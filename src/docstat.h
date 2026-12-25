/**
 * @file   docstat.h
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

#ifndef __GUMMI_DOCSTAT_H__
#define __GUMMI_DOCSTAT_H__

#include <gio/gio.h>

/*What a GuDocStatSection starts at. The headings are ordered from the outermost
in, so that a section contains those after it with a larger level.*/
typedef enum {
    DOCSTAT_TOP = 0,    // text before the first heading, contains nothing
    DOCSTAT_PART,       // \part
    DOCSTAT_CHAPTER,    // \chapter
    DOCSTAT_SECTION,    // \section
    DOCSTAT_SUBSECTION, // \subsection; its \subsubsections count with it
    DOCSTAT_BREAK       // a "%TC:break title" line, texcount's own marker
} GuDocStatLevel;

/*The totals that texcount reports for the whole document.*/
typedef enum {
    DOCSTAT_WORDS_TEXT = 0,
    DOCSTAT_WORDS_HEADERS,
    DOCSTAT_WORDS_CAPTIONS,
    DOCSTAT_N_HEADERS,
    DOCSTAT_N_FLOATS,
    DOCSTAT_N_MATH,  // inline and displayed
    DOCSTAT_N_TOTALS // how many there are, not a total
} GuDocStatTotal;

typedef struct {
    GuDocStatLevel level;
    gchar* title; // as it reads on the page, NULL = none
    gint words;   // in the text, with that of the sections it contains
} GuDocStatSection;

typedef struct {
    gint totals[DOCSTAT_N_TOTALS]; // -1 = not in texcount's output
    GPtrArray* sections; // of GuDocStatSection, in the order of the document
} GuDocStat;

/*Count the words of text, a LaTeX document, with texcount, and call callback
when that is done. The files that text names with \input or \include are counted
as part of it; dir is where their names are relative to, NULL if text has no
file. A count takes from 0.1 s to half a minute, by the length of text.*/
void docstat_count_async (const gchar* text, const gchar* dir,
                          GCancellable* cancellable,
                          GAsyncReadyCallback callback, gpointer user);

/*Return the result, to be freed with docstat_free(), or NULL and set error.*/
GuDocStat* docstat_count_finish (GAsyncResult* result, GError** error);

void docstat_free (GuDocStat* stat);

#endif /* __GUMMI_DOCSTAT_H__ */
