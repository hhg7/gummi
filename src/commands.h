/**
 * @file    commands.h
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

#ifndef __GUMMI_COMMANDS_H__
#define __GUMMI_COMMANDS_H__

#include <glib.h>

/*A package that a document loads.*/
typedef struct {
    gchar* name; // class-article for a class, as in commands.txt
    gchar* options; // separated by commas, NULL = none
} GuPackage;

typedef struct {
    /*With its arguments: "\textcolor{color}{text}", or "\begin{center}" for an
    environment.*/
    const gchar* text;
    const gchar* package; // the name to show
    gboolean unusual; // more for the authors of packages than for documents
} GuCommand;

/*Whether the commands of the package called name are known.*/
gboolean commands_has_package (const gchar* name);

/*Return an array of GuCommand: those of packages, an array of GuPackage, of
the packages that these load, and of LaTeX itself. A command that several define
comes once for each, first for the one that a document names itself. The array
is valid until the next call.*/
const GArray* commands_of_packages (const GPtrArray* packages);

/*Free a GuPackage.*/
void commands_package_free (gpointer data);

#endif /* __GUMMI_COMMANDS_H__ */
