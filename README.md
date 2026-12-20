# Release staging

Each folder under `staging/<tag>/` holds a release that's ready to publish:
`title.txt`, `notes.md`, `target.txt` (the branch the tag points at) and `assets/` (the files to attach).

To publish: **Actions > Publish release > Run workflow** on `main`. Leave the tag empty to publish the newest folder.
