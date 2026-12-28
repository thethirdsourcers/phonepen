# Changelog

## 1.3.0

- **See the computer's screen on the phone while you draw on it.** In Draw on Screen, tap the eye button on the phone, or use the
  menu bar icon on the Mac. Your ink still shows at once, on top. It's off at every start, and needs PhonePen 1.3.0 on both.
  macOS asks you to allow Screen Recording first, and wants PhonePen reopened after that. Mac only for now, and it uses more battery.
  Tried only on a Galaxy S24 Ultra so far: on phones without a Qualcomm chip the picture may run
  behind, or stay on an older one once the screen stops changing.
  [Tell us](https://github.com/thethirdsourcers/phonepen/issues) how it does on yours.
- Nothing new in the Windows and Linux apps, which still haven't been tried with a real pen.

## 1.2.0

- **Your ink shows on the phone too**, under the pen.
- **Any colour you like:** the swatch with the rainbow around it opens a colour picker, for the pen and the highlighter.
- **Scan the QR code upright.** The phone only turns sideways to write.
- **Signal bars** on the phone and the computer show how good the connection between them is right now.
- **Kinder to the battery:** the phone's screen may turn off when no computer is connected, or after ten minutes without the pen.
- **All apps tell you when a new version is out.** They only tell: you download it yourself.
- **Safer:** a scanned code goes only to the computer it came from, and changes every 5 minutes. Strangers' connections no longer
  use up the computer's places for phones, and the phone gives up on a silent computer after 5 seconds. Broken messages end the connection instead of the app.
- Delete Page deletes the page you confirmed, even if the phone turned the page meanwhile.
- The phone app says "computer" where it said "Mac".
- The Windows and Linux apps still haven't been tried with a real pen.
  Something doesn't work? [Tell us](https://github.com/thethirdsourcers/phonepen/issues).

Old and new versions work together. The ink on the phone and the connection need 1.2.0 on both.

## 1.1.0

PhonePen for Windows and Linux.

- Everything the Mac app does: notes, Draw on Screen over a display or one app's window, mouse, S Pen button, pairing by QR code.
- **New and lightly tested:** both apps pass automatic tests with a simulated phone, but haven't been tried with a real pen yet.
  Something doesn't work? [Tell us](https://github.com/thethirdsourcers/phonepen/issues).
- Windows 10 (1809) or later, 64-bit. Linux: Ubuntu 22.04 or Debian 12 and later, 64-bit Intel and AMD. On Wayland, the list of apps
  to draw over shows only those that use X11.
- The phone app works with all three. It still says "Mac" on screen where it means your computer.
- The Mac and phone apps are unchanged.

## 1.0.0

First public release.

- Write with an S Pen on the phone, see it live on the Mac: pen, highlighter, eraser, thickness, undo, pages, paper styles.
- Draw on Screen: over a whole display or one app's window.
- Mouse: the pen moves and clicks the Mac's mouse.
- S Pen button and air gestures.
- Pairing by QR code, encrypted, local network only.
