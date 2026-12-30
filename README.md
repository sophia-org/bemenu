bemenu
======

Dynamic menu library and client program inspired by dmenu

![preview](.github/preview.svg)

## Releases

Releases are signed with [29317348D687B86B](http://pgp.mit.edu/pks/lookup?op=vindex&search=0x29317348D687B86B) and published [on GitHub](https://github.com/Cloudef/bemenu/releases).

## Building

### Sophia native launcher

`make bemenu-sophia` builds the persistent launcher with the pinned standalone
C desktop SDK. It uses only 9P2000.L: Session must supply
`SOPHIA_SHELL_9P_SOCKET`. Any presence of the retired `SOPHIA_SHELL_SOCKET`
variable is refused, including an empty value. Application activation remains
Session's responsibility.

When `SOPHIA_LAUNCH_AUTH_FD` is present, startup validates that inherited channel
and marks it close-on-exec before font setup. The file adapter authenticates the
`shell` / `launcher` claim through the SDK while polling both transports, then
continues on the admitted root without another attach. It retains the generation
channel until disposal. Invalid descriptors or failed authentication terminate
startup; neither retries plain attach. Standalone supplied-endpoint fixtures
without that variable retain their plain-attach path. This changes no menu,
filtering, raster or application-launch authority.

Run `make -j"$(nproc)" check-sophia EXTRA_WARNINGS=-Werror` for the file transport,
menu, input and CPU raster checks. The fixtures supply Session outcomes; this
gate does not prove physical presentation. The upstream backends below are
unchanged.

The launcher test starts the real executable twice. A private peer checks
the relay and the shell claim, refuses authentication and watches for
a retry. On the second run it requests shutdown during authentication.
No credentials are issued. On Darwin the service uses a pipe to wake
`poll` on shutdown and reads fonts from `/System/Library/Fonts`. The
Linux SDK pin still needs a Darwin peer adapter to build on a Mac.
The Niltempus guest check supplies a separate SDK build.

The supervised check in `tests/sophia/private.c` takes separate private
role and relay streams. Its revision 7 build uses the launcher's login,
object fetch, catalog model and sizing code. It verifies the selected
item and the surface grant on each launch before acknowledging the
result. Only the owner can report success. The other build uses the
launcher's normal revision 10 offer and expects the owner to refuse it
when the image channel is unavailable. Neither test paints a frame.

For the matched Linux desktop, run
`make check-bemenu-pull PULL_SDK=/path/to/sophia-desktop-sdk-c`
with SDK revision `6b8e86d06bcc413481d0934f4cac3948e40c63ef`.
The separate `bemenu-sophia-pull --serve` executable requires the protected
launch channel and a sealed 4 MiB source via `SOPHIA_PIXEL_SOURCE_FD`.
It offers only revision 19. The ordinary build keeps its vendored SDK.
The pull checks cover SDK records and invalid launch inputs. A successful
opening requires the matching Session.

### Upstream backends

```sh
# Build everything
make

# To build only certain features, pass the targets which you are interested into
#
# You can also use the following meta-targets for common features:
# - clients (bemenu, bemenu-run)
# - x11
# - wayland
# - curses
#
# For example this would build the bemenu and bemenu-run binaries and the x11 backend:
make clients x11

# To install the built features, simply run:
make install

# NOTE: You may get errors during install when not building all the features.
#       These errors are free to ignore if `Install OK!` is printed.

# By default that will install to /usr/local, but you can change this with PREFIX
make install PREFIX=/usr

# Other usual variables are available for modifying such as DESTDIR, bindir, libdir and mandir
# Note that if you want a custom PREFIX or libdir, you should pass those during build as well,
# since they will be used compile-time to figure out where to load backends from!

# HTML API documentation (requires doxygen installed):
make doxygen

# To test from source, you have to point the LD_LIBRARY_PATH and BEMENU_RENDERERS variables:
LD_LIBRARY_PATH=. BEMENU_RENDERERS=. ./bemenu-run
```

## OSX

### Homebrew

```sh
# Make sure you have GNU Make and pkg-config installed
brew install make pkg-config

# You may need to setup your pkg-config to point to the brew version of the libraries
# For example to build curses backend, you'd do:
PKG_CONFIG_PATH="/usr/local/opt/ncurses/lib/pkgconfig" sh build-osx.sh curses

# Other than that, follow the normal build steps, but use `build-osx.sh` instead of make
```

### Nix

There is default.nix provided in this repo, you can install bemenu with it by running
```sh
nix-env -i -f default.nix
```

This installs only the curses backend.

## Dependencies

- C compiler
- scdoc to generate manpage

### Backend-specific

All dependencies below are searched with `pkg-config`

| Backend  | Dependencies                                                           |
|----------|------------------------------------------------------------------------|
| curses   | ncursesw                                                               |
| x11      | x11, xinerama, cairo, pango, pangocairo                                |
| Wayland  | wayland-client, wayland-protocols, cairo, pango, pangocairo, xkbcommon |

Currently, pasting from clipboard is done at runtime with `wl-paste` and `xclip`, attempted in that order.

### Installing the dependencies

#### Ubuntu 20.04

```sh
sudo apt install scdoc wayland-protocols libcairo-dev libpango1.0-dev libxkbcommon-dev libwayland-dev
```

## Environment variables

| Variable         | Description                             | Value                |
|------------------|-----------------------------------------|----------------------|
| BEMENU_OPTS      | Options for bemenu, bemenu-run from env | Any cli argument     |
| BEMENU_BACKEND   | Force backend by name                   | x11, wayland, curses |
| BEMENU_RENDERER  | Force backend by loading a .so file     | Path to the .so file |
| BEMENU_RENDERERS | Override the backend search path        | Path to a directory  |
| BEMENU_SCALE     | Override the rendering scale factor     | Float value          |

## About Wayland support

Wayland is only supported by compositors that implement the [wlr-layer-shell](https://github.com/swaywm/wlr-protocols/tree/master/unstable) protocol.
Typically [wlroots](https://github.com/swaywm/wlroots)-based compositors.

## Keybindings

### Default Bindings
|         Key         |                             Binding                            |
|---------------------|----------------------------------------------------------------|
| Left Arrow          |  Move cursor left                                              |
| Right Arrow         |  Move cursor right                                             |
| Up Arrow            |  Move to previous item                                         |
| Down Arrow          |  Move to next item                                             |
| Shift + Left Arrow  |  Select previous item                                          |
| Shift + Right Arrow |  Select next item                                              |
| Shift + Alt + <     |  Select first item in actual list                              |
| Shift + Alt + >     |  Select last item in actual list                               |
| Shift + Page Up     |  Select first item in actual list                              |
| Shift + Page Down   |  Select last item in actual list                               |
| Page Up             |  Select first item in displayed list                           |
| Page Down           |  Select last item in displayed list                            |
| Tab                 |  Move to next item                                             |
| Shift + Tab         |  Select item and place it in filter                            |
| Esc                 |  Exit bemenu                                                   |
| Insert              |  Return filter text or selected items if multi selection       |
| Shift + Return      |  Return filter text or selected items if multi selection       |
| Return              |  Execute selected item                                         |
| Home                |  Curses cursor set to 0                                        |
| End                 |  Cursor set to end of filter text                              |
| Backspace           |  Delete character at cursor                                    |
| Delete              |  Delete character at cursor                                    |
| Delete Left         |  Delete text before cursor                                     |
| Delete Right        |  Delete text after cursor                                      |
| Word Delete         |  Delete all text in filter                                     |
| Alt + v             |  Select last item in displayed list                            |
| Alt + j             |  Select next item                                              |
| Alt + d             |  Select last item in display list                              |
| Alt + l             |  Select previous item                                          |
| Alt + f             |  Select next item                                              |
| Alt + 0-9           |  Execute selected item with custom exit code                   |
| Ctrl + Return       |  Select item but don't quit to select multiple items           |
| Ctrl + g            |  Exit bemenu                                                   |
| Ctrl + n            |  Select next item                                              |
| Ctrl + p            |  Select previous item                                          |
| Ctrl + a            |  Move cursor to beginning of text in filter                    |
| Ctrl + e            |  Move cursor to end of text in filter                          |
| Ctrl + h            |  Delete character at cursor                                    |
| Ctrl + u            |  Kill text behind cursor                                       |
| Ctrl + k            |  Kill text after cursor                                        |
| Ctrl + w            |  Kill all text in filter                                       |
| Ctrl + m            |  Execute selected item                                         |
| Ctrl + y            |  Paste clipboard                                               |

### Vim Bindings
Vim bindings can be activated via the `--binding vim` option. All bindings are in vim
`normal` mode. When bemenu is started with vim bindings it will be in `insert` mode. By 
pressing `escape`, `normal` mode can be activated.

**Note**: The default bindings can still be used for actions that do not have a separate
vim binding such as launching a program or pasting.

|  Key  |                    Binding                    |
|-------|-----------------------------------------------|
|  j/n  | Goto next item                                |
|  k/p  | Goto previous item                            |
|  h    | Move cursor left                              |
|  l    | Move cursor right                             |
|  q    | Quit bemenu                                   |
|  v    | Toggle item selection                         |
|  i    | Enter insert mode                             |
|  I    | Move to line start and enter insert mode      |
|  a    | Move to the right and enter insert mode       |
|  A    | Move to line end and enter insert mode        |
|  w    | Move a word                                   |
|  b    | Move a word backwards                         |
|  e    | Move to end of word                           |
|  x    | Delete a character                            |
|  X    | Delete a character before the cursor          |
|  0    | Move to line start                            |
|  $    | Move to line end                              |
|  gg   | Goto first item                               |
|  G    | Goto last item                                |
|  H    | Goto first item in view                       |
|  M    | Goto middle item in view                      |
|  L    | Goto last item in view                        |
|  F    | Scroll one page of items down                 |
|  B    | Scroll one page of items up                   |
|  dd   | Delete the whole line                         |
|  dw   | Delete a word                                 |
|  db   | Delete a word backwards                       |
|  d0   | Delete to start of line                       |
|  d$   | Delete to end of line                         |
|  cc   | Change the whole line                         |
|  cw   | Change a word                                 |
|  cb   | Change a word backwards                       |
|  c0   | Change to start of line                       |
|  c$   | Change to end of line                         |

## Projects using bemenu

* [pinentry-bemenu](https://github.com/t-8ch/pinentry-bemenu)

## License

* [GNU GPLv3 (or any later version)](LICENSE-CLIENT) for client program[s] and
  other sources except library and bindings
* [GNU LGPLv3 (or any later version)](LICENSE-LIB) for library and bindings
# Sophia fork

`make sophia` builds `bemenu-sophia`, a native launcher for Sophia. Session
starts it with `bemenu-sophia --serve` and gives it `SOPHIA_SHELL_9P_SOCKET`;
it stays running and speaks the 9P launcher role. `make check-sophia` builds
and tests it without a display. The same target also builds a backend module,
but `BEMENU_BACKEND=sophia` still refuses to start: ordinary `bemenu` and
`bemenu-run` do not draw on Sophia through it.
See [the native critical path](docs/notes/plans/b6m2n8cp-native-launcher.md).
Upstream backends and their default build remain unchanged.
