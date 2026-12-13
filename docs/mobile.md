# Kiri in air/OS Mobile

Under air/OS Mobile (MobileShell) Kiri lays itself out as a touch code editor,
in the style of Textastic or Runestone on an iPad. It declares the Mobile Kit
resource (`resource(1, "Mobile Kit") #'MOBV' $"01";` in `resources/Kiri.rdef`)
and calls `BMobileKit::PrepareWindow` at the end of the workspace and launcher
constructors. `B_MOBILE_VIEW_CHANGED` switches between the touch layout and the
desktop one, both ways and any number of times, with documents open. Leaving
the shell gives back the desktop window exactly as it was: menu bar, status
bar, symbol bar, document tabs, terminal and Problems panels, Files pane, and
the window's frame and size limits.

The touch code is in `src/ui/WorkspaceMobile.cpp`, `src/ui/LauncherMobile.cpp`
and the `SetTouch` parts of `Editor.cpp` and `Explorer.cpp`. The Mobile Kit
header is pinned in `vendor/mobile-kit` so older SDKs build Kiri too.

| Phone (720×1280) | Tablet (1280×800) |
| --- | --- |
| ![Kiri editor on a phone](screenshots/mobile-phone-editor.png) | ![Kiri on a tablet with the find bar](screenshots/mobile-tablet.png) |

## The file browser

The launcher becomes Kiri's file browser: a navigation bar with **Edit**, the title
and **Done** (back to the open workspace, shown only when one is open), and a
table with

- **Start**: Open Folder…, Open File… (the file panel, which the shell sizes
  to the screen) and New File;
- **Recent**: the recent folders and files with their parent folder. Tap one to
  open it. **Edit** shows delete buttons that remove an item from the list
  (never the file).

## The editor

The editor fills the screen. The top bar has:

- **Files** (back). On a phone with a folder open it shows the project name
  and opens the Files page: the project tree in rows a finger can hit, where a
  tap opens a file or folds a folder. Without a project it returns to the file
  browser.
- On a tablet, a folder button that shows or hides the Files column beside the
  editor.
- The file name (with • when unsaved).
- **Undo** and **Redo**, enabled as Scintilla allows.
- **Find** (magnifier): the find and replace bar.
- On a phone, the open-files button with their count: a sheet to switch,
  open or close files. On a tablet the open files are a tab bar under the top
  bar instead.
- **⋯**: an action sheet with New File, Open File, Open Folder and Settings,
  then Save, Save As…, Save All (when a file is unsaved), Go to
  Line…, Language: *name*…, Open Quickly… and Search Project… (with a folder
  open), Show/Hide Terminal (tablet with a folder open) and Close *file*.
  Settings has Text Size, Theme, Word Wrap, Show Whitespace and Preview Tabs.

Text is sized for reading and the line numbers stay. A finger drag scrolls the
text one to one (whole lines vertically, pixels horizontally when wrapping is
off). Opening a file does not raise the keyboard: the first tap into the text
does, so a file opens for reading with the whole screen. A long press selects
the word under the finger and the shell's edit menu offers Cut, Copy, Paste and
Select All.

### Extra keys

While editing, a row of keys sits above the shell's keyboard: Tab, the four
arrows, `{ } ( ) [ ]`, then `; " < > = : ' / \ | & # _` as far as the width
allows (11 keys on a phone in portrait, 19 on a tablet). They type into the
editor, or into the find bar's fields while one of them has the focus.

### Find and replace

The find bar has a search field (results as you type, Enter for the next
match), the match count, previous and next, **Done**, a Replace field, **Aa**
(Match Case, Regular Expression, Whole Word, In Selection) and **Replace** /
**All**. It uses the same search as the desktop find bar. A one-line selection
seeds the search.

### Go to line

Go to Line… opens a bar with a number field, **Go** and **Cancel** instead of
the desktop prompt window.

## Phone and tablet

A window narrower than 18 times the Mobile Kit target size (810 px at the
default font) is a phone: the Files page and the editor take turns on the
screen, open files are a sheet, and the terminal stays hidden. A wider window
is a tablet: the Files column beside the editor, a tab bar for the open
files, and the terminal on request. The layout follows `FrameResized`, so
turning the device or the keyboard rising re-lays the window out. The editor
shrinks above the keyboard; an open action sheet moves with the window.

Opening a folder in the touch layout keeps the editor full screen; the
terminal Kiri starts for a project stays collapsed until asked for.

## Testing

Tested in an air/OS x86_64 VM under MobileShell at 720×1280 (phone) and
1280×800 (tablet): launcher table, opening recent folders and files, the files
page, tabs sheet and tab bar, the keyboard and extra keys, Undo/Redo, finger
scrolling, long-press selection with Copy, find and replace, the ⋯ and Settings
sheets, theme and text size changes, Save, Go to Line, the terminal toggle,
and desktop → mobile → desktop with documents open. The host and Haiku test
suites pass.

## Gaps

- Tapping above an open action sheet does not close it (the Mobile Kit sheet is
  a modal window); use Cancel.
- Desktop-only windows (Search Project results, project-wide rename, document
  settings, the theme editor, Git) open as ordinary windows, which the shell
  shows full screen.
- The Git workspace and Problems panel are not part of the touch layout.
