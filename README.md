# Omazip

![Omazip listing a zip archive](docs/screenshot.png)

Omazip opens an archive, lists what's inside, and extracts it into a new
folder next to it, either everything or only the entries you mark. It opens
zip, tar (plain, `.gz`, `.bz2`, `.xz` and `.zst`), 7z and rar archives. It never
changes the archive and never writes over an existing file or folder. If the
archive holds one folder at the top, that folder lands next to the archive as
it is, so a zip of `photos/` doesn't turn into `photos/photos/`.

It follows the Omarchy theme and language, and reads archives with `bsdtar`
from libarchive. Password-protected archives aren't supported yet.

## Shortcuts

| Key     | Action                                          |
|---------|-------------------------------------------------|
| Space   | Extract everything                              |
| Enter   | Extract the marked entries, or the selected one |
| X       | Mark or unmark the selected entry               |
| A       | Mark or unmark everything                       |
| ↑ ↓     | Move the selection                              |
| S       | Show the extracted folder                       |
| O       | Open another archive                            |
| Esc     | Cancel extracting                               |
| ?       | Show or hide the shortcuts                      |
| Q       | Quit                                            |

## Install

Build it from source, as below. The last step installs it for your user, so
Omazip shows up in the app launcher. An AUR package is on its way.

## Build

```sh
bin/build
bin/test
cmake --install build --prefix ~/.local
```
