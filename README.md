# GitDesk Qt

**English** | [Tiếng Việt](README.vi.md)

A lightweight Git client written in C++ with Qt 6 Widgets. It runs on **Windows and Linux** and also builds on macOS.
Every operation calls the `git` command line asynchronously through `QProcess`, so the UI never freezes.
With a repository open it uses about 45–50 MB of RAM.

## Building on Windows (Qt 6.12 MinGW in C:\Qt)

```
build.bat
```

Output: `build\GitDeskQt.exe`. `windeployqt` has already been run, so the whole `build` folder can be copied anywhere and run.

To make an installer, install [Inno Setup 6](https://jrsoftware.org/isdl.php) and run `build-installer.bat`.
It builds the app and writes `dist\GitDeskQt-<version>-setup.exe`, which installs per user by
default (no admin rights needed) and adds a Start menu entry and an uninstaller.

## Building on Linux

Requires Qt **≥ 6.4**, CMake, a C++17 compiler and git.

```bash
# Ubuntu 24.04+ / Debian 12+
sudo apt install build-essential cmake ninja-build qt6-base-dev qt6-svg-dev git qtkeychain-qt6-dev
# Fedora
sudo dnf install gcc-c++ cmake ninja-build qt6-qtbase-devel qt6-qtsvg-devel git qtkeychain-qt6-devel
# Arch
sudo pacman -S base-devel cmake ninja qt6-base qt6-svg git qtkeychain-qt6

chmod +x build.sh
./build.sh
./build-linux/GitDeskQt

# (optional) install system-wide and add it to the application menu
sudo cmake --install build-linux
```

If your distribution ships a Qt older than 6.4 (e.g. Ubuntu 22.04), install Qt with the Qt Online Installer and run:
`QT_DIR=~/Qt/6.12.0/gcc_64 ./build.sh`

On Linux, "Open in terminal" tries `$TERMINAL`, x-terminal-emulator, gnome-terminal, konsole,
xfce4-terminal, kitty, alacritty, tilix and xterm in that order. Discarded new files go to the desktop Trash.

Without the QtKeychain package, CMake downloads QtKeychain 0.14.0 (checked against a pinned SHA-256)
and builds it; that also needs `pkg-config` and libsecret (`libsecret-1-dev`). On Windows this happens
automatically on the first `build.bat`.

## Tests

`tests/tst_operations.cpp` drives the real main window against throw-away repositories (a local
bare remote plus two clones) and checks the result with git: commit, picked lines, amend, undo,
push/publish, fetch/pull (also diverged), tags, branches, merge conflicts, cherry-pick, rebase,
revert, stash, discard, force push and switching repositories. It also measures every dialog it
opens for clipped text and saves screenshots of them.

```
cmake -S . -B build-tests -G Ninja -DGITDESK_BUILD_TESTS=ON
cmake --build build-tests --target GitDeskQtTests
set QT_QPA_PLATFORM=offscreen& set QT_QPA_FONTDIR=C:\Windows\Fonts& build-tests\GitDeskQtTests.exe
```

Settings, git config and HOME are redirected to a temporary folder; nothing of yours is touched.

## Features

- Top bar: repository and branch pickers (popups with a filter box) and a smart sync button.
  The branch picker lists local branches, each with the remote branch it tracks (or "local only"), then the remote
  branches you do not have yet; picking one of those checks it out as a local branch.
  The sync button shows what to do next: Add remote / Publish branch / Pull ↓n / Push ↑n / Fetch, with "Last fetched …"
- **Changes** tab: changed files with checkboxes; commit only the checked files (Ctrl+Enter);
  discard (new files go to the Trash / Recycle Bin); add to .gitignore
- **History** tab: the latest 500 commits with their files and diffs; copy SHA, revert, create a branch from a commit.
  **View → Date format** sets how commit dates are shown: a ready-made format or your own (e.g. `dd/MM/yyyy HH:mm`)
- Diff: **Unified** or **Split** (side by side) view, switched with the header buttons or Ctrl+Shift+D.
  Split view pairs removed and added lines and highlights the part of the line that changed.
  The diff pane shows old and new line numbers and +/− counts.
  **Wrap long lines** (Options in the diff header, View menu, or Alt+Z) shows long lines in full, in both views.
- Branches: switch, create, delete, merge, check out a remote branch; stash / pop. To delete a local branch, open the
  branch picker and right-click it, or use **Delete branch…** there or in the Branch menu (not for the current branch)
- **Check out a commit**: History → right-click → Check out this commit… puts your files at that commit, without a
  branch. Pick a branch at the top to go back; commits made meanwhile are offered a branch before you leave them
- **Group files by folder** (folder button above the list, or View → Group files by folder): a collapsible tree
  like an IDE's, with a checkbox per folder
- **Changelists** (like Android Studio): split your changes into named lists (right-click a file → Move to
  changelist → New changelist…), drag files from one list to another, tick a whole list to commit just it
  ("Commit only this changelist" also fills the summary). New changes go to the *active* list. Stored locally
  per repository, nothing is written to the repository
- **Images**: PNG, JPEG, GIF, BMP, ICO, WebP, TIFF and SVG files are shown as pictures, before and after
  side by side
- **History**: the selected commit's message, author, date, refs, SHA (with Copy) and parents are shown in a
  resizable panel above its changes; git's header lines (`diff --git`, `index`, `---`, `+++`) are hidden
- **Commit only some lines**: click a line number (or a hunk header) in the diff to leave it out of the commit;
  the file then shows a partial checkbox. Works in both unified and split view, for modified files.
- **Amend** the last commit (checkbox above the Commit button, or History → right-click the top commit) and
  **undo** the last commit (its changes and message come back); both warn if the commit was already pushed
- **Find in the diff**: F3, or Ctrl+F while the diff has the focus (elsewhere Ctrl+F finds commits). Enter / Shift+Enter
  go to the next / previous match, Esc closes the bar
- **Syntax colors** in diffs for common languages, chosen by file name (Options → Syntax colors turns them off)
- **Patch files**: right-click changed files, a changelist or commits → Save as patch…; Repository → Apply patch… shows the
  changes first, then changes the files only or creates the commits with their messages and authors. A patch that does
  not fit changes nothing
- **Tags**: create (lightweight or annotated) from History, shown as chips; push or delete them; push all tags
- **Cherry-pick** commits from another branch (Branch → Cherry-pick from branch…, pick commits in a list)
- **Rebase** the current branch onto another (Branch → Rebase current branch onto…) and **force push with lease**
- **Conflicts**: while a merge, rebase, cherry-pick or revert is in progress a banner shows the state with
  Continue / Skip / Abort; a conflicted file is shown with both sides (side by side in split view) and can be
  resolved from its context menu: take my version, take the incoming version, or mark as resolved after editing
- **Merge editor**: double-click a conflicted file (or right-click → Merge…) for three columns: your version, the
  editable result and the incoming one. Take a side, both or neither for each conflict, or type the result; it is
  saved and marked as resolved once every conflict is settled. For UTF-8 text files with consistent line ends
- **Branch graph**: the list under History shows the current branch, all branches or any single one, with coloured
  lines where branches split and merge (View → Show branch graph in History). **Filter…** limits it by author, dates
  and folder or file
- **Find commits by code**: **Filter… → Code** lists the commits that add or remove a text (`git log -S`, any case). It
  reads every change, so add a path or a date in a large repository
- **File history** and **Annotate** (right-click a file in Changes or in a commit): every commit that changed the file,
  across renames, and who last changed each line, with that commit's diff below and "Before this commit" to go further back
- **Restore one file** as it was at, or just before, any commit (right-click a file in a commit)
- **Change old commits** (History → right-click): edit a message, drop commits, squash, drag to reorder, or reset the
  branch (soft / mixed / hard, with your uncommitted changes put in a stash first). Commits already pushed ask first
- **Cherry-pick from History**: show another branch in the list, select its commits and right-click
- **Push preview**: the commits and their changes are shown before they are pushed
  (Repository → Show commits before pushing turns it off)
- Light, dark or system theme (View → Theme); the Windows title bar follows the theme
- Refreshes automatically when the window regains focus or you change tabs (F5 to refresh manually)
- **GitHub / GitLab accounts** (File → Accounts…), including self-hosted GitHub Enterprise / GitLab,
  Sign-ins that git has already saved (for example with Git Credential Manager) are found automatically for
  github.com, gitlab.com and the GitHub / GitLab servers of your listed repositories. For another server, add the
  account and leave the token empty. You can also connect with a personal access token. The token is stored only in the system credential store
  (Windows Credential Manager, Secret Service / KWallet, macOS Keychain) via QtKeychain and is used for
  clone / fetch / pull / push over HTTPS to that host. With an account you can pick a repository to clone,
  publish a local repository (creates it on the server, adds `origin`, pushes), open the repository in the
  browser (Ctrl+Shift+G) and start a pull / merge request for the current branch (Ctrl+R).
- **Name and email for commits**: when git has none for a repository, the app offers those of another listed repository on
  the same server, or those of your GitHub / GitLab account, saves them for that repository only and finishes the commit
- Git settings editor for the whole computer (File → Git settings for this computer…, Ctrl+,) and per repository
  (Repository → Repository git settings…): name/email, line endings, pull strategy, plus any other key

## Where data is stored

The repository list, last opened repository, theme and window layout are kept in an INI file:

- Windows: `%APPDATA%\GitDeskQt\GitDesk Qt.ini`
- Linux: `~/.config/GitDeskQt/GitDesk Qt.ini`

File → Open app settings folder opens it. Set `GITDESK_CONFIG_DIR` to use another folder (handy for testing).

## Limitations

- Pull / merge requests are created and reviewed in the browser; there is no in-app PR list yet.
- Hosts without a token entered in the app use git's own credential helper (Git Credential Manager, an SSH key, …).
- Commits cannot be split, and a range that contains a merge commit cannot be reordered, edited or dropped.
- Line picking works for modified files only (not new, deleted or renamed files) and not during a merge.
- Syntax colors come from a small built-in scanner (comments, strings, numbers, keywords), not a parser. Annotate and the
  merge editor have none.

## Security notes

- Tokens never go into the settings file, environment variables or command lines. When git needs credentials
  for a connected host it runs this executable as `GIT_ASKPASS`; it reads the token from the credential store
  and answers only for `https://` URLs of exactly that host.
- A sign-in saved by git is asked from git's credential helper each time it is needed and is not copied;
  the settings file only holds the account name. Removing such an account does not delete git's sign-in.
- API calls go only to `https://<account host>`, and redirects to other hosts are not followed.
- Opening a script or executable from a repository asks for confirmation first.
- Like any git client, opening a repository runs git in it: only add folders you trust
  (a repository's `.git/config` and hooks can run commands).

## Layout

| File | Purpose |
|---|---|
| `src/git/` | Runs git asynchronously, parses its output, reads patch files, computes the branch graph |
| `src/diff/` | Diff pane (unified and split), syntax colors (`Syntax.cpp`: one table entry per language), image previews, and the text pane used by Annotate and the merge editor |
| `src/dialogs/` | Clone, git settings, file history, annotate and merge editor windows |
| `src/hosting/` | Accounts (QtKeychain), GitHub / GitLab REST calls, askpass helper and their dialogs |
| `src/ui/` | Theme and stylesheet, icons painted with QPainter, shared widgets and list delegates |
| `src/mainwindow/` | The main window, one file per area: `MainWindow` (layout, menus), `…Repositories` (open, refresh), `…Changes`, `…Changelists`, `…Commit`, `…History`, `…Files`, `…Rewrite`, `…Branches`, `…Conflicts`, `…Patches`, `…Remote`; `…Shared` holds common helpers |
| `packaging/linux/` | `.desktop` file for the Linux application menu |

Starting a git process costs 30–70 ms on Windows, so a refresh first reads where HEAD, the branches and the tags point,
and runs `git log` and the ahead / behind count only when one of them has changed. F5 always reads everything.
