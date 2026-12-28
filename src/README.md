# Application source

- `app/` — main window/menu wiring plus the action layer:
  `OperationRunner` (worker thread + progress dialog),
  `ExternalToolController` (view/edit/diff/drag materialization and write-back),
  `HashController` (local and streamed archive hashing, checksum files) and
  `TransferController` (local/archive/archive-to-archive copy and move).
  `FileManagerMenus` holds the one table of right-click actions and writes it in
  every file manager's format, `CommandLine` runs those actions, and
  `DesktopServices` talks to the desktop over D-Bus.
- `integration/` — the GNOME Files extension: plain C, no Qt, as it runs inside
  the file manager.
- `backend/` — 7-Zip adapter and callback bridge. No 7-Zip headers in public Qt
  headers; implementation details stay behind pimpl.
- `models/` — `LocalFsModel`, `RootModel`, archive-folder model.
- `ui/` — panels, dialogs, widgets, menus and toolbar resources.
  `ui/widgets/FileView.*` implements selection-preserving drag and drop;
  `ui/widgets/PanelTransfer.*` carries local/archive selections through drags,
  drops and the clipboard.

Rules:

1. Do not include 7-Zip headers from Qt public headers.
2. No UI calls from worker threads; use signals or blocking queued prompts.
3. Centralize all `UString`/`QString` conversion in `backend/Unicode.*`.
   User-facing UI strings use `tr()`; run `scripts/update-translations.sh` after
   adding new ones.
4. Route all archive paths through 7-Zip sanitizers; never join untrusted entry
   names manually.
5. Every destructive action must be confirmable.

See `../README.md` and `../docs/BUILD.md` for build and architecture details.
