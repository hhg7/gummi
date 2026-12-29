/**
 * @file   latex.h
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

#ifndef __GUMMI_LATEX_H__
#define __GUMMI_LATEX_H__

#include <glib.h>

#include "editor.h"
#include "gui/gui-preview.h"

#define GU_LATEX(x) ((GuLatex*)x)
typedef struct _GuLatex GuLatex;

struct _GuLatex {
    gchar* typesetter;
    /* use fixed size for errorlines in consider of performance */
    gint errorlines[BUFSIZ];
    gchar* compilelog;
    /*Whether bibtex reported an error in the last run but made a list of
    references all the same. Guarded by result_mutex.*/
    gboolean bib_flawed;
    /*Runs of the typesetter that ended so far. The compile thread changes it
    holding both compile_mutex and result_mutex, so either will do to read it.*/
    guint runs;
    gboolean modified_since_compile;

    int tex_version;

    /*Guards compilelog and errorlines, which the compile thread replaces when
    a run ends and the main thread copies to show.*/
    GMutex result_mutex;

};

/*What a compile run uses of the editor it compiles.

A run holds no lock while the typesetter works, and the main thread may close
the tab or save it under another name meanwhile, which frees the editor or its
paths. The run therefore works on copies.*/
typedef struct {
    guint serial; // GuEditor.serial, to find the editor again afterwards
    gchar* filename; // NULL for a document never saved
    gchar* basename;
    gchar* workfile;
} GuCompileJob;

GuLatex* latex_init (void);
/*Call latex_job_new() with the GDK lock held. Free with latex_job_free().*/
GuCompileJob* latex_job_new (const GuEditor* ec);
void latex_job_free (GuCompileJob* job);
gboolean latex_precompile_check (gchar* editortext);
gchar* latex_update_workfile (GuEditor* ec);
gboolean latex_update_pdffile (GuLatex* lc, const GuCompileJob* job,
                               gboolean modified, gboolean* ran);
void latex_update_auxfile (GuEditor* ec);
void latex_export_pdffile (GuLatex* lc, GuEditor* ec, const gchar* path,
        gboolean prompt_overrite);

gboolean latex_typesetter_detected (GuLatex* lc, gchar* typesetter);
gboolean latex_typesetter_active (gchar* typesetter);
gboolean latex_method_active (gchar* method);
gboolean latex_run_makeindex (GuEditor* ec);
int latex_remove_auxfile (GuEditor* ec);

gboolean latex_can_synctex (void);
gboolean latex_use_synctex (void);

gboolean latex_use_shellescaping (void);

#endif /* __GUMMI_LATEX_H__ */
