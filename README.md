# Cardputer Zero Terminal

Cardputer Zero Shell stock application, versioned independently in `VERSION`.
On Fedora AArch64, run `./build.sh` with a C compiler, libc headers, tar and
curl. Set `LIBVTERM_TARBALL` to use a local copy. The script checks the upstream
libvterm 0.3.3 archive, links its code into the application and emits its license
beside the binary. The handheld needs no compiler or separate libvterm package. `./build/cardputer-zero-terminal --version` reports its own version.

The Shell supplies the display, key focus and CZAPP protocol 1 connection.
The app starts the account's normal interactive shell on a PTY, as the same
non-root user. Type normally, including Escape and the letter keys used by the
launcher. Ctrl-] closes the terminal and returns to Apps. Ctrl-^ shows screen
lock. Ctrl-underscore pages backwards through up to 96 screen lines.
Ctrl-backslash pages forwards. The next ordinary input returns to the live
screen. The first renderer uses the Shell's monochrome font and approximates
unsupported glyphs with question marks.

Follow the [Shell app packaging guide](https://github.com/hydro-workshop/cardputer-zero-shell/blob/main/docs/apps.md)
to assemble an official bundle, update just Terminal, or roll it back.
