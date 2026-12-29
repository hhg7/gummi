/**
 * @file   latex.c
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

#include "latex.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <gtk/gtk.h>
#include <glib.h>
#include <glib/gstdio.h>

#include "biblio.h"
#include "configfile.h"
#include "constants.h"
#include "editor.h"
#include "environment.h"
#include "external.h"
#include "gui/gui-main.h"
#include "gui/gui-preview.h"
#include "utils.h"

#include "compile/rubber.h"
#include "compile/latexmk.h"
#include "compile/texlive.h"

extern Gummi* gummi;

GuLatex* latex_init (void) {
    GuLatex* l = g_new0 (GuLatex, 1);
    l->compilelog = NULL;
    l->modified_since_compile = FALSE;
    g_mutex_init (&l->result_mutex);

    l->tex_version = texlive_init ();
    rubber_init ();
    latexmk_init ();
    return l;
}



GuCompileJob* latex_job_new (const GuEditor* ec) {
    GuCompileJob* job = g_new0 (GuCompileJob, 1);

    job->serial = ec->serial;
    job->filename = g_strdup (ec->filename);
    job->basename = g_strdup (ec->basename);
    job->workfile = g_strdup (ec->workfile);
    return job;
}

void latex_job_free (GuCompileJob* job) {
    g_free (job->filename);
    g_free (job->basename);
    g_free (job->workfile);
    g_free (job);
}

gboolean latex_method_active (gchar* method) {
    return config_value_as_str_equals ("Compile", "steps", method);
}

gchar* latex_update_workfile (GuEditor* ec) {
    gchar *text;

    text = editor_grab_buffer (ec);

    // bit of a dirty hack, but only write the buffer content when
    // there is not a recovery in progress, otherwise the workfile
    // will be overwritten with empty text
    if (!STR_EQU (text, "")) {
        utils_set_file_contents (ec->workfile, text, -1);
    }
    return text;
}

gchar* latex_set_compile_cmd (const GuCompileJob* job) {

    const gchar* method = config_get_string ("Compile", "steps");
    gchar* combined = NULL;
    gchar* texcmd = NULL;

    if (rubber_active()) {
        texcmd = rubber_get_command (method, job->workfile);
    }
    else if (latexmk_active()) {
        texcmd = latexmk_get_command (method, job->workfile, job->basename);
    }
    else {
        texcmd = texlive_get_command (method, job->workfile, job->basename);
    }

    combined = g_strdup_printf("%s %s", C_TEXSEC, texcmd);
    g_free(texcmd);

    return combined;
}

gchar* latex_analyse_log (gchar* log, gchar* filename, gchar* basename) {
    /* Rubber does not post the pdftex compilation output to tty, so we will
     * have to open the log file and retrieve it I guess */
    if (rubber_active()) {
        gchar* logpath = NULL;
        if (filename == NULL) {
            logpath = g_strconcat (basename, ".log", NULL);
        }
        else {
            logpath = g_strconcat (C_TMPDIR, C_DIRSEP,
                                   g_path_get_basename(basename), ".log", NULL);
        }
        g_file_get_contents (logpath, &log, NULL, NULL);
    }
    return log;
}




/*Fill lines, BUFSIZ zeroed entries, with the line numbers of the errors in log, or -1 if it names none.*/
static void latex_analyse_errors (const gchar* log, gint* lines) {
    gchar* result = NULL;
    GError* err = NULL;
    GRegex* match_str = NULL;
    GMatchInfo* match_info;

    if (! (match_str = g_regex_new (":(\\d+):", G_REGEX_DOTALL, 0, &err))) {
        slog (L_ERROR, "g_regex_new (): %s\n", err->message);
        g_error_free (err);
        return;
    }

    if (g_regex_match (match_str, log, 0, &match_info)) {
        gint count = 0;
        while (g_match_info_matches (match_info)) {
            if (count + 1 == BUFSIZ) break;
            result = g_match_info_fetch (match_info, 1);
            lines[count++] = atoi (result);
            g_free (result);
            g_match_info_next (match_info, NULL);
        }
    }
    if (!lines[0])
        lines[0] = -1;
    g_match_info_free (match_info);
    g_regex_unref (match_str);
}

/*The typesetter's passes in one compile, as many as ~/Scripts/makelatex.pl makes
at most: one that writes the citations to the .aux file for bibtex, one that
reads the bibliography, and one that reads the numbers which the second gave to
its entries. A document without a bibliography seldom needs the third.*/
#define MAX_PASSES 3

/*The files nested by \@input that bibtex 0.99d reads, its aux_stack_size.*/
#define MAX_AUX_DEPTH 20

typedef enum {
    BIB_NONE, // the document has no bibliography for bibtex to make
    BIB_SAME, // the last pass read the bibliography as it is now
    BIB_CHANGED, // another pass is needed
    BIB_FAILED // bibtex reported an error and made no use of the .bib files
} GuBibState;

/*Return the path of the file with suffix that the typesetter writes for job.*/
static gchar* latex_output_path (const GuCompileJob* job, const gchar* suffix) {
    gchar* base = g_path_get_basename (job->basename);
    gchar* name = g_strconcat (base, suffix, NULL);
    gchar* tmpdir = C_TMPDIR;
    gchar* path = g_build_filename (tmpdir, name, NULL);

    g_free (tmpdir);
    g_free (name);
    g_free (base);
    return path;
}

/*Whether the run is no longer wanted: its tab was left, or Gummi is closing.*/
static gboolean latex_run_stopped (void) {
    return g_atomic_int_get (&gummi->motion->typesetter_killed)
        || !gummi->motion->keep_running;
}

/*Append the lines of the .aux file at path to out, with those of the files that
it inputs, one for each \include, in their place.

bibtex would look for those files in the document's directory first and find
the ones that another program's compile left there.*/
static void latex_read_aux (const gchar* path, GString* out, guint depth) {
    const gchar* input = "\\@input{";
    gchar* text = NULL;
    gchar** lines = NULL;

    if (depth > MAX_AUX_DEPTH || !g_file_get_contents (path, &text, NULL, NULL))
        return;
    lines = g_strsplit (text, "\n", -1);
    for (gchar** line = lines; *line; ++line) {
        gchar* end = strchr (*line, '}');
        if (g_str_has_prefix (*line, input) && end) {
            gchar* tmpdir = C_TMPDIR;
            gchar* file = NULL;
            *end = '\0';
            file = g_build_filename (tmpdir, *line + strlen (input), NULL);
            latex_read_aux (file, out, depth + 1);
            g_free (file);
            g_free (tmpdir);
        } else if (**line) {
            g_string_append_printf (out, "%s\n", *line);
        }
    }
    g_strfreev (lines);
    g_free (text);
}

/*Bring job's .bbl file up to date with its citations and .bib files, after a
pass of the typesetter in dir. *output becomes what bibtex printed, or NULL.

An error in one entry leaves the others usable, so the list is then used and
*flawed set to TRUE; makelatex.pl stops there. A .bib file that does not exist
fails the compile, as it does in makelatex.pl.

bibtex works on files of its own and the .bbl is replaced only by a different
one, which tells whether another pass is needed. Without a citation, or with
none that a .bib file has, the .bbl is removed: LaTeX stops with an error at the
empty list that bibtex writes then.*/
static GuBibState latex_run_bibtex (const GuCompileJob* job, const gchar* dir,
                                    gchar** output, gboolean* flawed) {
    GuBibState state = BIB_NONE;
    gchar* aux = latex_output_path (job, ".aux");
    gchar* bbl = latex_output_path (job, ".bbl");
    gchar* own = latex_output_path (job, "-bibtex");
    gchar* own_aux = g_strconcat (own, ".aux", NULL);
    gchar* own_bbl = g_strconcat (own, ".bbl", NULL);
    gchar* own_blg = g_strconcat (own, ".blg", NULL);
    GString* text = g_string_new ("\n"); // so that each line follows a \n
    gchar *made = NULL, *old = NULL;

    latex_read_aux (aux, text, 0);
    if (!strstr (text->str, "\n\\bibdata{")) goto cleanup;
    if (!external_exists ("bibtex")) {
        *output = g_strdup (_("bibtex is not installed, so the bibliography "
                              "was not updated.\n"));
        goto cleanup;
    }

    state = BIB_SAME;
    if (strstr (text->str, "\n\\citation{")) {
        gchar* quoted = g_shell_quote (own);
        gchar* env = g_strdup (C_TEXSEC);
        gchar* command = NULL;
        Tuple2 result;

#ifndef WIN32
        /*The typesetter's directory too, for a .bib file that the document
        writes itself with filecontents. An empty last part stands for TeX's
        own directories.*/
        const gchar* inputs = g_getenv ("BIBINPUTS");
        gchar* tmpdir = C_TMPDIR;
        gchar* value = g_strdup_printf ("BIBINPUTS=.:%s:%s", tmpdir,
                                        inputs ? inputs : "");
        gchar* setting = g_shell_quote (value);
        g_free (env);
        env = g_strdup_printf ("%s %s", C_TEXSEC, setting);
        g_free (setting);
        g_free (value);
        g_free (tmpdir);
#endif
        utils_set_file_contents (own_aux, text->str, -1);
        command = g_strdup_printf ("%s bibtex %s", env, quoted);
        result = utils_popen_r (command, dir);
        *output = result.second;
        g_file_get_contents (own_bbl, &made, NULL, NULL);
        /*bibtex exits with 0 after warnings, such as one for a citation that
        no .bib file has.*/
        if ((glong) result.first != 0) {
            if (made && strstr (made, "\\bibitem") && *output
                    && !strstr (*output, "couldn't open database file"))
                *flawed = TRUE;
            else
                state = BIB_FAILED;
        }
        g_free (command);
        g_free (env);
        g_free (quoted);
    }

    if (state == BIB_SAME) {
        if (made && strstr (made, "\\begin{thebibliography}")
                && !strstr (made, "\\bibitem")) {
            g_free (made);
            made = NULL;
        }
        g_file_get_contents (bbl, &old, NULL, NULL);
        if (g_strcmp0 (made, old) != 0) {
            state = BIB_CHANGED;
            if (made) utils_set_file_contents (bbl, made, -1);
            else g_remove (bbl);
        }
    }

cleanup:
    g_remove (own_aux);
    g_remove (own_bbl);
    g_remove (own_blg);
    g_string_free (text, TRUE);
    g_free (made);
    g_free (old);
    g_free (own_blg);
    g_free (own_bbl);
    g_free (own_aux);
    g_free (own);
    g_free (bbl);
    g_free (aux);
    return state;
}

/*Return what the next pass of the typesetter would read in job's .aux file:
labels, entries of the table of contents and the like.

Left out are the lines that mean nothing to it and would cost a pass after each
new citation or page: those for bibtex, and the page count, which LaTeX uses
only for a hook. Without them, the file of a document that refers to nothing is
as good as no file.*/
static gchar* latex_aux_state (const GuCompileJob* job) {
    const gchar* skipped[] = { "\\relax", "\\citation{", "\\bibstyle{",
                               "\\bibdata{", "\\gdef \\@abspage@last{" };
    gchar* aux = latex_output_path (job, ".aux");
    GString* text = g_string_new (NULL);
    GString* state = g_string_new (NULL);
    gchar** lines = NULL;

    latex_read_aux (aux, text, 0);
    lines = g_strsplit (text->str, "\n", -1);
    for (gchar** line = lines; *line; ++line) {
        guint i = 0;
        while (i < G_N_ELEMENTS (skipped)
                && !g_str_has_prefix (*line, skipped[i])) ++i;
        if (i == G_N_ELEMENTS (skipped) && **line)
            g_string_append_printf (state, "%s\n", *line);
    }
    g_strfreev (lines);
    g_string_free (text, TRUE);
    g_free (aux);
    return g_string_free (state, FALSE);
}

/*Run command, one pass of the typesetter on job, in dir. *rerun, unless rerun is
NULL, becomes whether the PDF lacks what this pass learned.

LaTeX asks for a rerun after a changed label, but not after a changed table of
contents, so the .aux file is compared as well.*/
static Tuple2 latex_run_pass (const GuCompileJob* job, const gchar* command,
                              const gchar* dir, gboolean* rerun) {
    gchar* before = rerun ? latex_aux_state (job) : NULL;
    Tuple2 result = utils_popen_r (command, dir);

    if (rerun) {
        gchar* after = latex_aux_state (job);
        *rerun = !STR_EQU (before, after)
            || (result.second && strstr (result.second, "Rerun to "));
        g_free (after);
        g_free (before);
    }
    return result;
}

/*Whether log has an error in job's .bbl file, which is then removed.

Left there, it would stop the first pass of every later compile, and bibtex
would never run on the corrected .bib file.*/
static gboolean latex_drop_bad_bbl (const GuCompileJob* job, const gchar* log) {
    gchar* bbl = latex_output_path (job, ".bbl");
    gchar* base = g_path_get_basename (bbl);
    gchar* error = g_strconcat (base, ":", NULL);
    /*TeX breaks its lines after 79 characters, also inside a path.*/
    gchar** parts = g_strsplit (log ? log : "", "\n", -1);
    gchar* joined = g_strjoinv (NULL, parts);
    gboolean bad = strstr (joined, error) != NULL;

    if (bad) g_remove (bbl);
    g_free (joined);
    g_strfreev (parts);
    g_free (error);
    g_free (base);
    g_free (bbl);
    return bad;
}

/*Run command in dir, and bibtex and command again as job's bibliography, labels
and table of contents need.

Returns the exit status of what failed, or 0. *log becomes the output of the
last pass and of bibtex. *bib_error becomes whether the bibliography is what
failed, and *bib_flawed is GuLatex.bib_flawed. rubber and latexmk see to all of
it themselves.

bibtex, which takes some hundredths of a second, runs every time, and a pass is
repeated only for a changed bibliography, or for what latex_run_pass()
finds, which most edits do not change. The PDF is the one that
~/Scripts/makelatex.pl makes with a fixed two or three passes.*/
static glong latex_typeset (const GuCompileJob* job, const gchar* command,
                            const gchar* dir, gchar** log,
                            gboolean* bib_error, gboolean* bib_flawed) {
    gchar* bib_output = NULL;
    GuBibState state = BIB_NONE;
    const gboolean texlive = texlive_active ();
    gboolean rerun = FALSE;
    Tuple2 result = latex_run_pass (job, command, dir, texlive ? &rerun : NULL);

    *bib_error = FALSE;
    *bib_flawed = FALSE;
    if (!texlive) {
        *log = result.second;
        return (glong) result.first;
    }

    /*The .bbl file was left by an earlier session or tab.*/
    if (result.first && !latex_run_stopped ()
            && latex_drop_bad_bbl (job, result.second)) {
        g_free (result.second);
        result = latex_run_pass (job, command, dir, &rerun);
    }
    if (!result.first && !latex_run_stopped ())
        state = latex_run_bibtex (job, dir, &bib_output, bib_flawed);

    if (state == BIB_FAILED) {
        result.first = GINT_TO_POINTER (1);
        *bib_error = TRUE;
    }
    for (gint pass = 2; pass <= MAX_PASSES; ++pass) {
        if (result.first || latex_run_stopped ()) break;
        if (state != BIB_CHANGED && !rerun) break;
        state = BIB_SAME;
        g_free (result.second);
        result = latex_run_pass (job, command, dir, &rerun);
        if (result.first) *bib_error = latex_drop_bad_bbl (job, result.second);
    }

    if (bib_output) {
        *log = g_strconcat (result.second ? (gchar*) result.second : "", "\n",
                            bib_output, NULL);
        g_free (result.second);
        g_free (bib_output);
    } else {
        *log = result.second;
    }
    return (glong) result.first;
}

/*Return the line of job's \bibliography{}, or -1 if a file that the document
inputs has it.*/
static gint latex_bibliography_line (const GuCompileJob* job) {
    gchar* text = NULL;
    gint line = 0;

    if (g_file_get_contents (job->workfile, &text, NULL, NULL)) {
        g_strfreev (biblio_find_databases (text, &line));
        g_free (text);
    }
    return line ? line : -1;
}

/*Run the typesetter on job if modified, that is if the document changed since
the last run; the caller takes and clears latex->modified_since_compile.

*ran tells the caller whether the typesetter ran; the return value is whether
it succeeded, or the last run's result when it did not run. The status bar's
compile indicator is set to running here, once the run is certain, so it never
shows a run for a document that was not compiled.*/
gboolean latex_update_pdffile (GuLatex* lc, const GuCompileJob* job,
                               gboolean modified, gboolean* ran) {
    static glong cerrors = 0;

    *ran = FALSE;
    if (!modified) return cerrors == 0;

    const gchar* typesetter = config_get_string ("Compile", "typesetter");
    if (!external_exists (typesetter)) {
        // Set to default first detected typesetter
        config_set_string ("Compile", "typesetter", "pdflatex");
        typesetter = "pdflatex";
    }
    statusbar_queue_compile_state (job->serial, COMPILE_RUNNING, typesetter);
    *ran = TRUE;

    /* create compile command */
    gchar* curdir = g_path_get_dirname (job->workfile);
    gchar *command = latex_set_compile_cmd (job);

    /* run pdf compilation */
    gchar* coutput = NULL;
    gboolean bib_error = FALSE, bib_flawed = FALSE;
    cerrors = latex_typeset (job, command, curdir, &coutput, &bib_error,
                             &bib_flawed);

    gchar* log = latex_analyse_log (coutput, job->filename, job->basename);
    gint* lines = g_new0 (gint, BUFSIZ);

    /* find error line */
    if (bib_error) {
        lines[0] = latex_bibliography_line (job);
    } else if (cerrors && log && *log) {
        latex_analyse_errors (log, lines);
    }

    /*The last run's result stays in place until here: the main thread may
    still be about to show it when a queued run starts.*/
    g_mutex_lock (&lc->result_mutex);
    g_free (lc->compilelog);
    lc->compilelog = log;
    lc->bib_flawed = bib_flawed;
    ++lc->runs;
    memcpy (lc->errorlines, lines, sizeof (lc->errorlines));
    g_mutex_unlock (&lc->result_mutex);
    g_free (lines);

    g_free (command);
    g_free (curdir);

    return cerrors == 0;
}

void latex_update_auxfile (GuEditor* ec) {
    gchar* dirname = g_path_get_dirname (ec->workfile);
    gchar* command = g_strdup_printf ("%s %s "
                                      "--draftmode "
                                      "-interaction=nonstopmode "
                                      "--output-directory=\"%s\" \"%s\"",
                                      C_TEXSEC,
                                      config_get_string ("Compile", "typesetter"),
                                      C_TMPDIR,
                                      ec->workfile);
    Tuple2 res = utils_popen_r (command, dirname);
    g_free (dirname);
    g_free (res.second);
    g_free (command);
}

int latex_remove_auxfile (GuEditor* ec) {
    gchar* auxfile = NULL;
    int res = -1;
    // TODO: merge this into function with several other instances.
    // for instance the lines in analyse_log
    if (ec->filename == NULL) {
        auxfile = g_strconcat (ec->basename, ".aux", NULL);
    }
    else {
        auxfile = g_strconcat (C_TMPDIR, C_DIRSEP,
                  g_path_get_basename(ec->basename), ".aux", NULL);
        }

    // TODO: extend for other build files
    if (g_file_test (auxfile, G_FILE_TEST_EXISTS)) {
        res = g_remove (auxfile);
    }
    g_free (auxfile);
    return res;
}

gboolean latex_precompile_check (gchar* editortext) {
    /* both documentclass and documentstyle appear to be valid.
     * http://pangea.stanford.edu/computing/unix/formatting/parts.php
     * TOD: Improve and add document scan tags and make compatible with
     * upcoming master/slave document system */

    // TODO: see issue #269

    gboolean class = utils_subinstr("\\documentclass", editortext, FALSE);
    gboolean style = utils_subinstr("\\documentstyle", editortext, FALSE);
    gboolean input = utils_subinstr("\\input", editortext, FALSE);

    return (class || style || input);
}

void latex_export_pdffile (GuLatex* lc, GuEditor* ec, const gchar* path,
        gboolean prompt_overrite) {
    gchar* savepath = NULL;
    GError* err = NULL;
    gint ret = 0;

    if (!STR_EQU (path + strlen (path) -4, ".pdf"))
        savepath = g_strdup_printf ("%s.pdf", path);
    else
        savepath = g_strdup (path);

    if (prompt_overrite && utils_path_exists (savepath)) {
        ret = utils_yes_no_dialog (_("The file already exists. Overwrite?"));
        if (GTK_RESPONSE_YES != ret) {
            g_free (savepath);
            return;
        }
    }
    if (!utils_copy_file (ec->pdffile, savepath, &err)) {
        slog (L_G_ERROR, _("Unable to export PDF file: %s\n"),
                            err->message);
        g_error_free (err);
    }

    g_free (savepath);
}

gboolean latex_run_makeindex (GuEditor* ec) {
    int retcode = 1;

    if (g_find_program_in_path ("makeindex")) {

        gchar* command = g_strdup_printf ("%s makeindex \"%s.idx\"",
                                          C_TEXSEC,
                                          g_path_get_basename(ec->basename));

        Tuple2 res = utils_popen_r (command, C_TMPDIR);
        retcode = (glong)res.first;
        g_free (command);
    }
    if (retcode == 0) return TRUE;
    return FALSE;
}

gboolean latex_can_synctex (void) {
    if (gummi->latex->tex_version >= 2008) {
        return TRUE;
    }
    return FALSE;
}


gboolean latex_use_synctex (void) {
    return (config_get_boolean ("Compile", "synctex") &&
            config_get_boolean ("Preview", "autosync"));
}

gboolean latex_use_shellescaping (void) {
    return config_get_boolean ("Compile", "shellescape");
}
