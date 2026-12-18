Manga Reader for Fallout 4
==========================

Read your own manga in the game. Read a manga in the Pip-Boy (Manga Collector's volumes, or any book named
"<Series> Vol. <number>") and its pages open in the reader, if you have its CBZ file.
Or press Home for your manga library: every series you've started, with each volume's own cover. Volumes you
haven't found yet are faded.

Works on Old-gen (1.10.163), Next-gen and Anniversary Edition. Needs F4SE and Address Library for F4SE Plugins.
Optional: F4SE Menu Framework, for a settings page in game.

Your files
----------
    Data\MangaReader\<Series>\Vol 01.cbz
See "Put your manga here.txt" in Data\MangaReader.

Reading
-------
    Turn pages       Left / Right arrows, A / D, or click the left or right side of the screen
                     Space / Page Down: next page, Backspace / Page Up: previous page
    Zoom             mouse wheel (where the cursor points), + and -, double-click the middle; Z to zoom out
    Move around      drag with the mouse, Up / Down arrows, W / S
    One or two pages T, or the two-pages button
    Direction        R, or the book button (right to left, the Japanese way, is the default)
    Shift pairs      G (when every double page is split in the wrong place)
    Close            Esc (back to the library if you came from it), Tab, or right-click
    Progress bar     drag along it to jump
    Hide controls    H, the eye button or the controller's Start button: only the manga is left, and an eye to
                     bring the controls back
    Move the window  drag its title bar
    Library          wheel, or drag the up/down slider on the right (click its track to jump)
    Window size      the gear button in the reader (size, text size, background dim); the reader and the library
                     each have their own, set both on the F4SE Menu Framework page

    Controller       D-pad / bumpers turn pages, triggers zoom, sticks move, Y one/two pages, X direction, B back

Each volume reopens where you left it (Data\F4SE\Plugins\MangaReader\Progress.txt).

Settings: F4SE Menu Framework > Manga Reader (each window's size, text size, position and background, the
          accent colour, the library key...), or Data\F4SE\Plugins\MangaReader.ini
Log:      Documents\My Games\Fallout4\F4SE\MangaReader.log

Source code: https://github.com/evodube/MangaReader (GPL-3.0, see LICENSE.txt)
