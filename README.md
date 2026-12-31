# Gummi
The simple LaTeX editor

### About this branch

This `personal` branch of [hhg7/gummi](https://github.com/hhg7/gummi) is Gummi 0.8.3 with local changes. The branch `master` tracks upstream [alexandervdm/gummi](https://github.com/alexandervdm/gummi) unchanged.

Gummi 0.8.3 does not build on current distributions without fixes, so the first three commits are patches that Debian's gummi 0.8.3+really0.8.3-6 package applies:

- Build against gtksourceview-4 (Martin Dosch, upstream pull request [#193](https://github.com/alexandervdm/gummi/pull/193))
- Build with gcc 15 (Petr Gajdos, for openSUSE; upstream issue [#197](https://github.com/alexandervdm/gummi/issues/197))
- Fix minor spelling mistakes (Nilesh Patra, Debian)

The remaining commits change Gummi's behavior:

- **Search wrap:** Find continues from the other end of the document when it reaches the end, without the "Bottom reached, search from top?" dialog. Whole-word searches no longer skip matches next to a rejected one.
- **Match count:** the Find window shows how many times the text occurs in the document, such as "7 matches". The count follows the text, the options, the document and the active tab. Find highlights every match that is counted. Using the Find window after closing the last tab no longer crashes Gummi.
- **Replace:** Replace All with "Match entire word only" no longer stops at the first match that is part of a longer word. Replace with "Search backwards" replaces the selected match, not the one before it. With an empty search text, neither button changes the document.
- **Compile indicator:** the status bar shows whether a compile is running, succeeded, or reported errors.
- **Cursor position:** the right end of the status bar shows the line and column of the cursor, such as "Ln 11, Col 19", then INS, or OVR after the Insert key has switched the tab to overwriting. A tab character counts up to the next tab stop, as in gedit.
- **Go to line:** Search > Go to Line (Ctrl+L) opens an entry in the top right corner of the text, as gedit does. The cursor follows the number as you type it. Return keeps the new place, and Escape goes back to the old one. `+5` and `-5` count lines down and up from the cursor, and `120:8` names a column too. The entry turns red when the document has no such place.
- **Show in Preview:** Search > Show in Preview (F7), or Ctrl+click in the text, scrolls the preview to the text at the cursor and highlights it for 2.5 seconds. In a paragraph typed as one long line, the words around the cursor choose the typeset line. The place is that of the last compile, and during a compile Gummi waits for it to end. It needs Enable SyncTeX in Preferences > Compilation. Ctrl+click in the preview still goes the other way, from the preview to the text.
- **About:** Help > About says that this is David E. Condon's modification of Gummi.
- **Reload on external change:** when another program changes an open file, Gummi offers to reload it, keeping the cursor on the same line, and it reports a file that another program deleted. Autosave does not overwrite another program's change until you have answered. Gummi compares the file's contents, not its modification time, so `touch` raises no question.
- **Toggle comment:** Edit > Toggle Comment (Ctrl+/) puts `%` in column 0 of every selected line, or removes it when every selected line is already a comment. A selection that mixes comments and other lines is commented, so its comment lines get a second `%`. One Ctrl+Z undoes it.
- **Delete line:** Edit > Delete Line (Ctrl+D) deletes the line of the cursor, as gedit does. With a selection, it deletes every line that the selection touches, but not a line where the selection ends at column 0. One Ctrl+Z undoes it.
- **Bold, italics and underlining:** Ctrl+B, Ctrl+I and Ctrl+U, also in the Edit menu, turn them on and off as in Word, with `\textbf`, `\emph` and `\underline`. With a selection they act on it and keep it selected; without one they act on the word that the cursor is in. Elsewhere they put the cursor inside an empty `\textbf{}`, and the same key at the end of the bold text moves the cursor past its brace. Part of a bold text can be made plain. A selection of several paragraphs, list items or table cells gets a command for each, and displayed formulas are left alone. The toolbar's three buttons do the same. One Ctrl+Z undoes it. `\underline` does not break across lines, so a long underlined text runs into the margin. Centering text with accented letters from the toolbar no longer selects text before it.
- **Compile button:** the toolbar has a Compile button next to Save. It does the same as Document > Compile Document (F9). It is a pill in the compile indicator's color: yellow during a run, then light green, red after errors, or gray without a `\documentclass`. It is dark green with white text before the first run, in every theme. It darkens clearly under the pointer, as DocStat does.
- **Document statistics by section:** a DocStat button at the right end of the toolbar opens Document > Document Statistics, which now also lists the words in each part, chapter, section and subsection. A section's count includes its subsections. The count is of the text in the editor, saved or not, and of the files it names with `\input` or `\include`, as saved. It no longer blocks the window, and closing the statistics stops it. The numbers of float captions and floats, which stayed blank with texcount 3.1.1, are back, and the number of math environments includes displayed ones, not only inline ones. It needs `texcount`, from Ubuntu's `texlive-extra-utils`.
- **Command completion:** typing a backslash and a letter opens a list of the commands and environments that start with it or, from two letters on, contain it. Each line shows the command's arguments and, at the right, the package it comes from. The list covers LaTeX, the class and packages that the document loads, the packages that those load, and the commands that the document, its `\input` files and a `.sty` file beside it define. Within each group of matches, commands that the document already uses come first. Tab or Return inserts the selected command with empty arguments, and Tab then moves from one argument to the next. An environment is inserted with its `\end`. After `\ref` or `\cite` the list of labels or keys opens at once. Return still ends the line after a command typed in full, such as `\item`. The commands of 4,400 packages and classes come from [TeXstudio](https://github.com/texstudio-org/texstudio)'s completion files; `data/commands/commands.txt`, which holds them, is under the GPL, version 2 or later.
- **Label completion:** typing `\ref{`, `\eqref{`, `\autoref{`, `\cref{` and similar commands opens a list of the document's labels, each with its kind and its caption or section title. Typing narrows the list to labels that contain the text; Tab or Return inserts the selected one, Escape closes the list and Ctrl+Space reopens it. The list does not open in a comment. Labels come from the text in the editor, saved or not, and from files it names with `\input`, `\include` or `\subfile`. A file without a `\documentclass`, such as a chapter, also offers the labels of the other open chapters and of an open document that includes it.
- **Equation completion:** `\eqref{` lists the labels of equations only, each with the equation as written. `\eq{`, which LaTeX does not define, is short for it: choosing a label writes `\eqref{...}`, unless the document defines an `\eq` of its own. `\eqref` needs the `amsmath` package.
- **Citation completion:** `\cite{` and the citation commands of natbib and biblatex list the bibliography, each key with its authors, year and title, also after options such as `[p.~5]` and for each key of a list. Entries come from the `.bib` files that `\bibliography` or `\addbibresource` names, and from `\bibitem`. A `.bib` file is read again when it changes.
- **Compile after a change of the bibliography:** when a `.bib` file that the document names with `\bibliography` is saved, in gedit for example, Gummi updates the Bibliography pane and compiles the document again, so that a citation typed before its entry was saved does not stay a question mark until the next edit. With the preview paused, only the pane is updated. Gummi compares the file's contents, so `touch` starts no compile.
- **Black_Cobalt color scheme:** installed with Gummi and listed under Preferences > Font & Colors. The scheme is Will Farrington's, under the LGPL.
- **Compile log race:** clicking Compile again during a run no longer makes Gummi show a log that the next run has already freed.
- **Closing a tab during its compile:** no longer makes Gummi read the closed tab's freed memory, which could crash it. Saving under another name during a compile had the same defect.
- **Closing a window twice:** closing Preferences, the snippets or the templates with the window's own close button no longer leaves that window blank the next time it opens.
- **Quiet exit:** Gummi no longer prints an ASCII-art owl to the terminal when it quits.
- **Saved tab marked saved:** saving a tab other than the active one, as autosave and a tab's close button do, no longer marks the active tab as saved. Autosave used to skip the active tab's edits after that, and closing it did not ask to save them.
- **ISO-8859-1 files:** a file that is not in the locale's encoding loads as ISO-8859-1 without stray text after its end.
- **Failed saves:** a save that cannot write the file says so and leaves the tab unsaved. Closing a tab or quitting stops instead of discarding the text.
- **Save As from a background tab:** closing a never-saved background tab and saving it gives the new name to that tab; it used to rename the active tab.
- **Compile at startup:** opening several files compiles the active one; a compile requested while another runs is no longer lost.

To build and install it on Ubuntu or Debian:

```sh
sudo apt install --no-install-recommends autoconf automake intltool libgtk-3-dev \
	libgtksourceview-4-dev libgtkspell3-3-dev libpoppler-glib-dev \
	libsynctex-dev libglib2.0-dev
./autogen.sh
./configure --prefix=/usr/local
make
sudo make install
```

The sections below are upstream's README.

[![Version](https://img.shields.io/github/release/alexandervdm/gummi.svg?maxAge=360)](https://github.com/alexandervdm/gummi/releases)
[![License](https://img.shields.io/github/license/alexandervdm/gummi.svg?maxAge=360000)](https://github.com/alexandervdm/gummi/blob/master/COPYING)

### Screenshot

![alt text](https://gummi.app/gummi-080-main-small.png)

### Getting Gummi

For end users we recommend using official stable releases. Gummi is available through the official channels for most Linux/BSD distributions. Please see [this wiki page](https://github.com/alexandervdm/gummi/wiki/Installing-Gummi#install-for-your-platform) for more information on availability for your specific platform.

Developers may also be interested in running the latest sourcecode. More information on building Gummi from source can be found [here.](https://github.com/alexandervdm/gummi/wiki/Installing-Gummi#compile-from-source).

### Packaging Gummi

Thank you for helping to distribute this software. Feel free to contact me directly if you have any questions or comments about packaging Gummi. 

### Contributing to Gummi

Please check the Getting Involved section of our wiki for more information on contributing to Gummi.

### Contact

If you wish to contact me, please use the details on my Github profile.
