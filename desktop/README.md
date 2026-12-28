# PhonePen for Windows and Linux

One native C++20 app for both. It does what the [Mac app](../mac) does and speaks the same protocol, so the phone app is the same.

**Status: in testing.** Every change runs on Windows and Linux with a pretend phone (`tests/`). Not tried yet with a real pen.

| Folder | What |
|--------|------|
| `core/` | The notebook, the connection, and the window's content, buttons and menus. No system calls apart from sockets. |
| `windows/` | Win32, Direct2D, DirectComposition, CNG. One `.exe` that needs nothing installed. |
| `linux/` | GTK 3, Cairo, X11, Avahi, OpenSSL. A `.deb`. |

`core/model.cpp` follows `mac/Model.swift` rule for rule: change them together.

## Build

- Windows (Visual Studio with C++): `cmake -S desktop -B build -A x64`, then `cmake --build build --config Release`
- Linux: `sudo desktop/linux/dependencies.sh`, then `desktop/linux/package.sh`

`phonepen --selfcheck` runs the built-in tests. `tests/linux.sh` and `tests/windows.py` run the real app with a pretend phone.

## Good to know

- **Firewall:** when Windows asks on first start, allow PhonePen on the network you use. Otherwise the phone can't reach it.
  On Linux with `ufw` on: `sudo ufw allow from 192.168.0.0/16 to any port 45454 proto tcp`.
- **Mouse mode on Windows** can't click in programs run as administrator. Windows only allows that to programs with the same rights.
- **Linux with Wayland** (the default on Ubuntu and Fedora): drawing over a whole screen goes through XWayland. Wayland hides other
  apps' windows, so only apps that use X11 show up in the list. Mouse mode uses the kernel's virtual mouse, which the `.deb` allows
  for the person logged in; log out and in once after installing.
- Mouse mode doesn't pass on pen pressure.
- Notes are in `%LOCALAPPDATA%\PhonePen` and `~/.local/share/phonepen`. `notes.json` is the same as on the Mac and can be copied across.
