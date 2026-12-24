@page editor_manual_assets The asset browser and asset editors

@tableofcontents

The Asset Browser is the first tab of the drawer (hold Space to peek, Ctrl+Space
to pin it). It shows your project's content databases, `assets://` by default,
plus the read-only engine and extension assets under `core://`. What an asset
*is*, how it loads and what the `.meta` file next to it holds are covered in
@ref manual_assets. This page is about the window and what each part of it does
to the files on disk.

@image html editor_assets_browser.svg "The Asset Browser at Medium card size: Folders/Tags switch (1), New, Folder and Import (2), breadcrumbs (3), search (4), Filter (5) and the card grid (6)"

## Where the files live

Everything the browser shows is a folder on disk, reached through a scheme:

| Scheme | Folder | Writable |
|---|---|---|
| `assets://` | `<project>/assets` | yes |
| other databases | one per name in the manifest's `databases` list | yes |
| `artwork://` | `<project>/artwork`, the source files you import from | yes |
| `core://` | the SDK's `assets/`; each extension's assets at `core://<extension>/` | no |
| `cache://` | `<project>/.toast`, generated files | hidden by default |
| `config://` | `<project>/config` | settings files |

A new project has one database, `assets`. Add more to `databases` in the `.toast`
manifest if you want separate packs (a DLC, a test level set); each becomes its
own scheme, its own root in the browser and its own `.pak` in a build. Changing
the list needs a project reopen.

## Finding things

The sidebar on the left is a folder tree. Click its title (it reads "Folders")
to switch it to **Tags**, which lists your project tags instead; clicking a tag
fills the search box with `Tag="name"`. Switching back clears that search. The
breadcrumbs above the grid show where you are; click one to go there, or drop
cards on it to move them there.

The search box ("Search…, Type= or Tag=") takes plain text plus two kinds of
filter term:

| You type | It finds |
|---|---|
| `rock` | names that fuzzy-match "rock" (`rk` matches too) |
| `Type=Material` | only that asset type, by its display name |
| `Tag=props` or `Tag="level art"` | assets with that tag |
| `Tag=props Tag=wip` | assets with both tags |
| `Type=Texture Tag=props cliff` | textures tagged "props" whose name looks like "cliff" |

`Type=` takes one word, so a type whose display name has a space in it can't be
typed there. Use the **Filter** button instead: it has "All tags" and one
checkbox per tag, then "All types" and one checkbox per asset type, grouped by
category. Folders never show in search results.

Whether a search covers the whole project ("Everywhere") or only the current
folder and below ("Current folder") is the "Search in" option in the Asset
Browser settings.

## Cards

Each file is a card:

@image html editor_assets_card.svg "Three script cards. On turret: the LUA type chip (1), the green + because git hasn't seen the file yet (2), and two tag chips, enemy and wip (3)"

- The **thumbnail**, or the type's icon in the type's color when there's none.
  Node files get a picture of the scene, taken by the engine after you save it.
- The **type chip** in the corner (turn off with "Show type badge").
- **Tag chips** under the name. If they don't fit you get "+N", and hovering
  shows them all.
- The **git status** badge: green + for new, orange pencil for modified, blue
  arrows for moved. Folders show the strongest status of what's inside.
- A **lock** when the file is a git-lfs lockable file and someone holds the lock:
  green if it's you, orange if it's someone else. Someone else's lock also grays
  the thumbnail out.

You can look at a file someone else has locked, but you can't rename, move or
delete it. See @ref editor_manual_git.

Thumbnails are rendered through the engine at 110 px and cached in
`.toast/thumbnails/<uid>.png`. A fresh clone has none; they fill in during the
first open ("Generate missing thumbnails" on the splash) and keep coming in for a
while after the main window shows, since some need the renderer.

## Selecting, moving, copying

Click selects. Ctrl+click adds or removes, Shift+click extends, Ctrl+A selects
everything in view. Dragging on empty space draws a selection box (hold Ctrl to
add to what's selected). Double-click a folder to enter it, a file to open it.

@image html editor_assets_marquee.svg "Dragging from empty space: every card the box touches is selected while you drag, and the footer counts them (4 selected)"

Drag cards onto a folder (a card in the grid, a row in the tree, or a breadcrumb)
to move them. The asset keeps its uid, so nothing that references it breaks. When
you drag several selected cards, the whole selection goes.

You can also drag a card *out* of the browser:

| Drop it on | Result |
|---|---|
| an asset field in the Inspector | sets the field, if the type fits (the field highlights) |
| a Hierarchy row (node files) | spawns the node file as a child of that row |
| the viewport | whatever the renderer or an extension does with it |

@image html editor_assets_drag_inspector.svg "The yard card (1) dragged from the Asset Browser onto the Spawns field (2) of a node in the Inspector. The field takes it because yard is a node file, the type Spawns asks for"

| Keys | Does |
|---|---|
| F2 | Rename |
| Delete | Delete (asks first unless "Confirm delete" is off) |
| Ctrl+C / Ctrl+X / Ctrl+V | Copy, cut, paste files |
| Ctrl+D | Duplicate |
| Ctrl+A | Select all |

None of them fire while you're typing in a text box or while a game owns the
keyboard. Copies and duplicates get a new uid and are independent assets. Rename
and Delete are grayed out for anything in `core://`, anything outside a content
database, and files locked by someone else.

## Making new assets

**New** (or right-click on empty space) opens a menu that's rebuilt every time it
opens, so freshly loaded extension types show up without a restart:

1. Folder and Import.
2. Node, Node 3D, and "Other nodes..." (pick any node type for the root).
3. Material, Script and Data, the three types everybody makes.
4. One submenu per category with every creatable type, extension types included
   (toast-input's "Haptic Effect" sits under "Input", toast-curves' curves under
   theirs).
5. Refresh.

@image html editor_assets_new_menu.svg "The New menu with the Data category open (1). Categories come from asset type definitions, so extension types land in the same submenus"

**Folder** next to New makes a folder in the current one. Nothing can be created
inside `core://`; the buttons gray out there.

## Context menus

Right-click a **file**:

| Item | Shortcut | Notes |
|---|---|---|
| Rename | F2 | |
| Cut / Copy / Paste | Ctrl+X / C / V | |
| Duplicate | Ctrl+D | new uid |
| Tags ▸ | | one checkbox per tag (see below) |
| Manage Tags… | | opens the tag list in Project Settings |
| Reimport | | reruns the importer from the original artwork |
| Lock / `Unlock` | | only on git-lfs lockable files |
| Delete | Delete | |

Right-click a **folder** (in the grid or the tree) for Rename, New Folder and
Delete.

The Tags submenu has one checkbox per project tag. If you right-click a card
that's part of a selection, it acts on the whole selection: a tag is ticked only
when every selected card has it, and clicking it sets or clears it on all of them.
It's grayed out, with a tooltip saying why, when the project has no tags or none
of the files can be tagged.

@image html editor_assets_tags_menu.svg "Tags on three selected scripts. enemy is ticked because all three have it; wip isn't (1). Clicking an unticked tag adds it to every selected file; clicking a ticked one takes it off all of them"

\note Tags are stored in each `.meta` as ids, so renaming a tag touches no asset
files. Removing a tag from the list hides it but leaves the ids in the metas;
"delete" on the settings page is what scrubs it from every file.

## Importing artwork

Source files (meshes, images, sounds) live under `artwork/` and become assets
through an importer. Importers come from extensions: the engine has none for
meshes by itself, mafia-voxels adds the ones we use. Each importer says which
file extensions it reads and which import settings it takes (booleans, numbers,
strings, dropdowns).

@htmlonly
<pre class="mermaid">
flowchart LR
  A[File from Explorer] -->|drop on browser| B{{Known?}}
  B -->|an importer reads it| C[Compact import window]
  B -->|already an asset type| D[Copied in, new uid]
  B -->|neither| E[Ignored]
  C -->|copied into artwork/ first| F[Importer runs]
  G[Import button] --> H[Full import window]
  H -->|new files ticked| F
  H -->|imported files ticked| R[Reimport in place]
  F --> I[Asset files + .meta in assets://]
</pre>
@endhtmlonly

**Drag files** from Explorer or your file manager onto the browser. Drop them on a
folder card or tree row to target that folder, or on empty grid space for the
current one. Files an importer understands open the compact import window, with
the destination, the importer's settings, and "Move to artwork folder" (on by
default: the file is copied into `artwork/` first, so the project keeps its
source). Files that already are assets, like a `.tmat` from another project, are
copied in with a fresh uid. Anything else is ignored.

@image html editor_assets_compact_import.svg "The compact import window after dropping crate.glb and barrel.glb on the props folder. (1) Destination, the folder you dropped on. (2) Move to artwork folder, on by default. (3) Where the source copies go. (4) One settings card per importer, shared by every dropped file it handles; the Mesh importer comes from mafia-voxels, and fields with a Group show it as a prefix"

**Import** opens the full window: a searchable tree of everything under
`artwork/` with tri-state checkboxes, and settings cards on the right. Ticked
files that haven't been imported go to the destination; "Keep folder structure"
recreates their folders under it, starting from the first folder the ticked files
share. Ticked files that were imported before are reimported in place. The
"External file import" section brings in one file from anywhere on disk.

@image html editor_assets_import_window.svg "The full import window over artwork/. (1) lospec is partly checked because one of its two files is ticked. (2) ocean.hex, new, ticked to import. (3) forest.hex and sunset.hex were imported before and show in italics; ticking forest marks it green for a reimport in place. (4) The eye button shows or hides files that are already imported. (5) Destination and Keep folder structure. (6) The settings card of the importer for the ticked files. (7) External file, for one file from anywhere on disk"

\warning If you import an external file with "Move to artwork folder" turned off,
the asset remembers a source in `artwork://` that doesn't exist, and Reimport
can't work for it later. Leave the box ticked unless you're sure you won't
reimport.

### Reimporting

**Reimport** reruns the importer from the original artwork, with the settings it
was imported with. The trick is keeping references intact: a mesh import can
produce a model, three textures and two materials, and scenes point at those by
uid. So the new outputs are staged in `cache://import_staging/` and matched to the
old assets first. A match must have the same type, and the editor tries, in order:
same content and path, same content and name, same content, same path, same name.
Every match keeps its old uid. References inside the new files (a material naming
a texture, a node file naming a material) are rewritten to the old uids before
anything is written, in dependency order: textures and the like, then materials
and voxel files, then node files.

If an old asset has no match, a review window asks what to do with each one:
**keep** it as it is, **replace** it with one of the unmatched new outputs of the
same type (the new file takes over the old uid), or **delete** it. Each new output
can replace one asset at most. **Apply** stays disabled until every row has an
answer.

@image html editor_assets_reimport_review.svg "Reimporting crate.fbx: 3 new outputs, 4 changed, 2 old assets with no match (1). The lid mesh is answered with Replace, and its button now undoes that (2). The material still shows keep, replace and delete (3), so Apply Reimport stays disabled (4)"

Nothing is written until everything succeeds. If one file can't be installed, the
ones already written are rolled back from backups. If the editor changes its mind
between planning and applying (someone edited a file meanwhile), it refuses
rather than guess.

\note Reference rewriting only knows `.tmat`, `.tvox` and `.tnode`. If your extension
adds a new file format that points at imported assets by uid, a reimport keeps
the uids stable but won't rewrite references inside your format.

## Dialogs at project open

Opening a project checks the asset database against the disk, and three things can
stop and ask:

| Dialog | Means | Buttons |
|---|---|---|
| Missing file | An asset's file is gone and its `.meta` didn't turn up anywhere else | Relocate (pick the file; the uid survives), Discard (forget the asset), Skip, Discard All |
| Missing artwork | The source of imported assets is gone | Relocate (repoints every asset made from it), Discard |
| Artwork changed | A source file differs from when it was imported | Ok (reimport now), Don't import (accept it as is), Skip (ask again next time) |

@image html editor_assets_missing_file.svg "The Missing file dialog: Relocate opens a file picker, Discard drops this file's record, Discard All drops every missing file left, and Skip asks again next time"

If an asset's file is gone but its `.meta` (same uid) exists elsewhere, the editor
assumes you moved the pair outside the editor and follows it without asking. That's
why moving a file *together with its `.meta`* in Explorer is fine, and moving it
without is what triggers the dialog. Moving things in the browser always works.

Files that have no `.meta` yet get one with a new uid ("Generate missing
metadata"), so dropping a valid asset file into `assets/` by hand also works.

## Opening assets

Double-clicking a file opens it in whatever editor its type names:

| Type | Opens in |
|---|---|
| Node file (`.tnode`) | a scene tab (@ref editor_manual_workspace) |
| Data (`.toml`), project settings | the **Data Editor** dock panel |
| Schema (`.schema.json`) | the **Schema Editor** dock panel |
| Extension types | the extension's tool or window: curves in toast-curves' editor, haptic effects in the Haptics Editor, detail textures in mafia-voxels' window |
| Lua script | only if an extension claims it; otherwise nothing, use your code editor |

The Data and Schema editors are covered on @ref editor_manual_tools. Any editor
with unsaved changes asks before switching to another file, and takes part in
autosave and the quit prompt like a scene does (@ref editor_manual_history).

## Settings

Project Settings > Editor > Asset Browser:

| Option | Default | Effect |
|---|---|---|
| Show tags | on | tag chips under card names |
| Show type badge | on | the type chip on each card |
| Card size | Medium | Small, Medium or Large |
| Show core:// | on | the read-only engine and extension assets |
| Show cache:// | off | the `.toast` folder (manifests, thumbnails, compiled output) |
| Sort by | Name | Name, Type, or Modified (newest first) |
| Folders first | on | off lists folders after assets |
| Search in | Everywhere | or Current folder |
| Confirm delete | on | ask before deleting |
| Hidden patterns | empty | comma separated, `*` and `?` wildcards, matched against names: `*.bak, _wip*` |

These are per user. The tag list on the same page ("Add tag", a color and a name
per tag, move up and down) is per project and lives in `config/editor.toml`, so
it's shared through git.

@image html editor_assets_settings.svg "Project Settings, Asset Browser page. Each tag row (1) has up and down arrows for its order, its color, its name and how many assets carry it; Add tag (2) makes a new one. Display and Behavior hold the card and search options"

\hood
The browser reads a SQLite cache at `.toast/cache/assets.db`, rebuilt from the
`.meta` files on every open and whenever a meta changes (only metas whose mtime
moved are re-read). Deleting it is safe: the links come back from the metas'
`source` keys. The artwork hashes don't, though, so every source then looks
changed until you accept or reimport. Dropped files are classified by
`ImporterRegistry`: the longest matching extension wins, then the type with fewer
sources. Import settings travel to the engine as JSON keyed by field name.
Packed builds get a `game.db` written from the same cache. Code: `app/Assets/`
in the editor repo; formats in @ref arch_assets.
\endhood

Next: @ref editor_manual_history.
