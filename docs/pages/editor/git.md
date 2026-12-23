@page editor_manual_git Git integration

@tableofcontents

Toast Engine projects are git repositories. A new project gets `git init` and a first
commit when it's opened, and the editor has enough git built in for the daily
loop of an artist or designer: see what changed, commit, pull, push, and lock
binary files so two people don't edit the same level at once. Anything fancier
(branches, rebases, resolving merge conflicts) is for your usual git client.

## What it needs

- `git` on your `PATH`. The editor doesn't ship its own.
- `git-lfs` for locking. Without it, everything else works and the lock features
  say "git-lfs is not installed".
- An `origin` remote for pull and push.

If the project folder isn't inside a git repository, the git features hide and the
log says "Git: project is not in a git repository, git features are disabled".

\note A GitHub `origin` gets you avatars in the Locks panel. Any git host works for
everything else, as long as it implements the git-lfs locking API for locks.

## The branch badge

Top right of the main window, next to the window buttons: the current branch, with
↑ commits you haven't pushed and ↓ commits you haven't pulled.

@image html editor_git_badge.svg "The branch badge on main with two commits to push and one to pull (1). Hovering it shows the same counts in words and when the editor last fetched (2)"

Hover for "main: 2 to push, 1 to pull", when it last fetched, and "Click to open
the commit window". A branch with no upstream says "main: no upstream branch".

The editor fetches in the background every 5 minutes (`editor.git.fetch_seconds`,
10 s to 2 h) to keep the ↓ count honest. It never pulls on its own.

## The Git menu

| Item | Shortcut | Does |
|---|---|---|
| Commit... | | Opens the commit window (same as clicking the badge) |
| Pull | Ctrl+P | `git pull --ff-only` behind a progress window |
| Push | Ctrl+Shift+P | `git push`; sets the upstream to `origin/<branch>` the first time |
| Lock Artwork... | | Picks source files to lock (see below) |

Pull only fast-forwards. If your branch and the remote have both moved, it fails
with git's own message, and you merge or rebase in a git client. That's
deliberate: an editor that silently merges `.tnode` files is an editor that
silently breaks levels. If a pull brings in files, the asset database is rebuilt
afterwards.

## The commit window

@image html editor_git_commit_window.svg "The Commit window: the Changes list (1), a changed file with its project:// path (2), the Staged list (3), the message and description boxes (4), and Commit and Commit and Push (5), grayed out until something is staged and a message is typed"

The left side has two lists. **Changes** is what's modified but not staged,
**Staged** is what the next commit will contain. Each row shows a status icon, the
asset type chip, the name and the path. An asset and its `.meta` are one row,
because committing one without the other is never what you want.

| Where | Action | How |
|---|---|---|
| Changes | Stage the selection | **Stage**, Enter, or double-click |
| Changes | Stage everything | **Stage All** |
| Changes | Throw away the selection | **Discard**, or Delete |
| Changes | Throw away everything | **Discard All** |
| Staged | Unstage the selection | **Unstage**, Enter, or double-click |
| Staged | Unstage everything | **Unstage All** |

On the right: "Commit message" (the summary line), "Description" (the body,
optional), the branch you're on, then **Commit** and **Commit and Push**. If the
commit works but the push doesn't, you get "Committed, but the push failed:"
and git's message; the commit is safe locally.

### Discarding

Discard asks first: "Discard the changes to 3 files? This can't be undone." If
some of them are new files, it adds that they "are not in git yet and will be
deleted".

Despite that wording, nothing is destroyed outright any more. Discarded files go
to the recycle bin (the trash on Linux and macOS) before `git restore` puts back
the committed version, so you can get your work back from there. Only if the
recycle bin refuses a file is it deleted, and the log says so. Staged changes are
never touched by Discard.

@image html editor_git_discard_confirm.svg "The discard confirmation for three files, one of them new; new files go to the recycle bin instead of back to a git version"

### Status colors

| Status | Badge |
|---|---|
| Added or untracked | green + |
| Modified | orange pencil |
| Moved | blue ↔ |
| Deleted | red − (in the commit window only) |

The same badges appear on cards in the Asset Browser, and folders show the
strongest status of anything inside them (moved beats added beats modified).

Moves are worked out from uids. If a `.meta` disappeared and a new one with the
same uid appeared somewhere else, the new file is shown as Moved rather than as an
unrelated delete and add. Git itself doesn't know that; it's the editor reading
the uid on both sides.

## Locking files

Binary files can't be merged. If two people edit the same `.tnode` and both
commit, one of them loses their work. git-lfs locks solve that: you lock a file
before working on it, everyone else sees it's locked, and the server refuses
their push of that file until you release it.

### Which files are lockable

The editor treats a file as lockable when `.gitattributes` marks it `lockable`, or
failing that, when it's tracked by LFS (`filter=lfs`). A typical project has:

```
*.tnode  filter=lfs diff=lfs merge=lfs -text lockable
*.png    filter=lfs diff=lfs merge=lfs -text lockable
*.blend  filter=lfs diff=lfs merge=lfs -text lockable
```

Only three attribute files are read: `.git/info/attributes`, the repository root's
`.gitattributes`, and the project folder's. Rules in later files win, so the
project folder's file has the last word.

\note That's the reverse of git, where `.git/info/attributes` has the highest
priority. If you rely on `.git/info/attributes` to override the shared rules, the
editor won't agree with git about what's lockable.

### What the editor does with locks

You mostly don't lock by hand. The editor does it when it matters:

@htmlonly
<pre class="mermaid">
flowchart TD
  O[Open a lockable file] --> Q{{Who holds the lock?}}
  Q -->|nobody| T[Editor takes it for you]
  Q -->|you| E[Edit normally]
  Q -->|someone else| D["File locked: level.tnode is locked by Sam."]
  D -->|Save As| C[Work on a copy with a new uid]
  D -->|Open anyway| R[Opens; saving will ask again]
  D -->|Cancel| X[Tab closes]
  T --> E
</pre>
@endhtmlonly

Saving checks again. If nobody holds the lock it takes it and saves. If someone
else does, it asks the server again (they may have released it meanwhile), and if
they still hold it you get "File locked" with **Save As**, **Discard** (throw away
your changes and reload from disk) or **Cancel**. Save As writes a copy with a new
uid, locks the copy and opens it, so your work isn't lost.

If the server is slow, offline or broken, the editor logs it and saves anyway.
Locks protect you from colleagues, not from your Wi-Fi.

@image html editor_git_file_locked.svg "File locked, shown when you save a file someone else holds the lock on"

The Data Editor, the Schema Editor and scene tabs all go through these checks.

### The Locks panel

**Tools > Locks** (enabled when git works). It lists every lock on the server:

@image html editor_git_locks_panel.svg "The Locks panel with five locks held by three people, each shown by colored initials when there is no avatar to download: the summary line (1), Refresh and the button that releases all of your locks (2), Lock artwork (3), and the release button that only your own locks get (4)"

- A summary: "5 locked, 2 by you", or "No locks".
- Each row: status, type chip, name, path, and the owner as an avatar (or colored
  initials) with their name and email on hover. Your own locks have an `Unlock`
  button.
- Header buttons: **Artwork** (opens Lock Artwork), refresh, and `Unlock all your locks`, which asks "Release your 2 locks? Anyone will be able to edit these
  files again."

The list refreshes every 60 seconds (`editor.git.locks_seconds`, 10 to 600) and
whenever you press refresh. An empty list says why: "Git is not available for this
project", "git-lfs is not installed", or "Nothing is locked".

### Locking artwork

Source art isn't opened in the editor, so the editor can't lock it for you. Before
you open a `.blend` in Blender, use **Git > Lock Artwork...** (or the Artwork
button in the Locks panel).

@image html editor_git_lock_artwork.svg "Search (1) filters artwork:// as you type. A folder with only some files ticked shows a filled square (2) instead of a tick (3); the button counts what will be locked (4)"

It shows a tree of every lockable file under `artwork/` that nobody has locked,
with checkboxes and file counts per folder. "Search artwork://" filters it,
"Expand all" and "Collapse all but the selected" tidy it up, and the button at the
bottom says "Lock 3 selected". If everything locks, the window closes. If some
fail, usually because someone got there first, it says "Locked 2 of 3. 1 couldn't
be locked, most likely because someone else locked them first" and reloads the
tree.

## Passwords and passphrases

When git or ssh needs a password or a key passphrase, the editor shows its own
prompt instead of hanging on a terminal you can't see. It tells you what's being
asked, and the answer is "Kept in memory until the editor closes". If the server
rejects it, the same prompt comes back with "That answer was rejected, try again".

@image html editor_git_passphrase.svg "The prompt git and ssh get routed to when they need a passphrase or token. The answer stays in memory until the editor closes"

Canceling a prompt makes that prompt fail until you next start a pull, push, lock
or release yourself. Background fetches then fail quietly instead of nagging you
every five minutes.

\warning On Linux, if you have no `credential.helper` configured, the editor runs
git with `credential.helper=store`, which saves HTTPS passwords in
`~/.git-credentials` **as plain text**. Configure a proper helper (libsecret, or
SSH keys) if that matters to you. Windows uses Git Credential Manager as usual.

## Privacy

Avatars in the Locks panel come from Gravatar (an MD5 hash of the lock owner's
email) and, when `origin` is on GitHub, from `github.com/<login>.png`. So those
services see which emails and logins appear in your project's locks. Avatars are
cached for 7 days in `.toast/avatars/`.

\hood
Every git command runs with `GIT_TERMINAL_PROMPT=0`, `GCM_INTERACTIVE=never` and
`GIT_OPTIONAL_LOCKS=0`; commands that touch the index run one at a time, and a
timeout kills the whole process tree. Status comes from `git status
--porcelain=v2 -z --branch --untracked-files=all`, refreshed 300 ms after the last
change the file watcher sees (it ignores `.git/` except `index`, `HEAD`,
`MERGE_HEAD` and `ORIG_HEAD`, and ignores `.toast/`). Locks come from `git lfs
locks --verify --json`, falling back to `--json` with ownership guessed from
`user.name` when the server lacks the verify API. Releasing a lock on a file that
no longer exists retries with `--force`. Passwords reach the editor through a
named pipe from a helper copy of the editor set as `GIT_ASKPASS` and
`SSH_ASKPASS`. The timer settings are read when the project opens, so changing
them needs a reopen. Code: `app/Git/`.
\endhood

Next: @ref editor_manual_settings.
