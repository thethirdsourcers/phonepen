# PhonePen

Stop writing with a mouse. Use a Galaxy phone with an S Pen as a pen tablet for Mac, Windows or Linux. What you write shows on both.

**[phonepen.thethirdsourcers.com](https://phonepen.thethirdsourcers.com)** · [Download](https://github.com/thethirdsourcers/phonepen/releases/latest) · [Privacy](https://phonepen.thethirdsourcers.com/privacy)

![PhonePen on a phone and on a Mac](docs/play-store/images/phone-1.png)

## Install

- **Mac** (macOS 14+): [PhonePen-macos.dmg](https://github.com/thethirdsourcers/phonepen/releases/latest/download/PhonePen-macos.dmg).
  It isn't notarized by Apple, so macOS blocks the first launch: open it once, then System Settings > Privacy & Security > Open Anyway.
- **Windows** (10 version 1809 or later): [PhonePen-windows.exe](https://github.com/thethirdsourcers/phonepen/releases/latest/download/PhonePen-windows.exe).
  Windows warns about an unknown publisher: More info > Run anyway. Allow PhonePen when the firewall asks, or the phone can't reach it.
- **Linux** (Ubuntu 22.04, Debian 12 or later): [PhonePen-linux-amd64.deb](https://github.com/thethirdsourcers/phonepen/releases/latest/download/PhonePen-linux-amd64.deb),
  then `sudo apt install ./PhonePen-linux-amd64.deb`. For Mouse mode on Wayland, log out and in once.
- **Phone** (Android 11+): [PhonePen-android.apk](https://github.com/thethirdsourcers/phonepen/releases/latest/download/PhonePen-android.apk).

The Windows and Linux apps haven't been tried with a real pen yet. Their limits are in [desktop/README.md](desktop/README.md).

## Use

Written for the Mac; Windows and Linux work the same, with Ctrl instead of ⌘ and the logo in the system tray instead of the menu bar.

1. Open PhonePen on the Mac, then on the phone, on the same Wi-Fi.
2. The first time only: tap Scan QR Code on the phone and scan the code on the Mac. More phones: PhonePen menu > Pair a Phone.

On the phone, tap the screen or mouse button to choose what the pen covers: a display, or one open app's window.
In those modes the Mac app has no window or Dock icon, only its logo in the menu bar (blue while active).

The signal bars on the phone and in the Mac app show how fast the connection is, with the time there and back in milliseconds.

Hold the pen just above the phone to see where it is on the Mac. Only the pen draws; fingers and palm are ignored.
Tap the buttons with the pen: finger taps are ignored while the pen is near the screen.
Holding the pen button while drawing erases (in Mouse mode it right-clicks).
The swatch with the rainbow picks any colour. The dot below the eraser sets the thickness; pen, highlighter and eraser each keep their own. The info button explains the pen.

**S Pen button away from the screen** (Samsung pens with Air actions, up to the S24 Ultra; PhonePen open on the phone). Turn it on once:
Settings > Advanced features > S Pen > Air actions > App actions > PhonePen. The gestures can be changed there.

| Pen | Does |
|-----|------|
| Press | Pen or eraser |
| Press twice | Undo |
| Hold and flick left / right | Previous / next page |
| Hold and flick up | Next colour |
| Hold and flick down | Notes or Draw on Screen |
| Hold and draw a circle | Clear |

| Mode | What the pen does |
|------|-------------------|
| Notes | Writes on the page. Saved by itself. Next on the last page adds a page. |
| Draw on Screen | Draws over a display or one app's window. Clicks pass through. On an app, the ink moves with its window and hides while another app is in front. Gone when you leave the mode or choose something else. |
| Mouse | Moves and clicks the mouse. Needs System Settings > Privacy & Security > Accessibility > PhonePen. |

Mac shortcuts: ⌘1/2/3 modes, ⌘Z/⇧⌘Z undo and redo, ⌘C copy the page as an image, ⌘E export all pages as PDF,
⌘N new page, ⌘[ and ⌘] change page.

**USB instead of Wi-Fi** (guest networks often block device-to-device traffic): with USB debugging on, run
`adb reverse tcp:45454 tcp:45454` after plugging in. The phone tries USB first.

## Files on the Mac

`~/Library/Application Support/PhonePen/`: `notes.json` (all pages) and `mac.key` (this Mac's identity; deleting it means pairing again).
On Windows `%LOCALAPPDATA%\PhonePen`, on Linux `~/.local/share/phonepen`; the key is called `computer.key` there.

## Security

"Mac" stands for any computer here and under Protocol.

- Pairing: the QR code holds the Mac's public key, a random one-time secret and the Mac's local addresses. The secret works once,
  only while the code is on screen, and is replaced every 5 minutes. The phone sends it only to the Mac whose code it scanned. The phone talks only to Macs it has scanned; the Mac refuses phones that haven't.
- Everything after the greeting is encrypted and authenticated.
- The Mac accepts connections from the local network only (`acceptLocalOnly`). USB counts as local.
- The QR code is read on the phone with ZXing, without Google Play services or internet.
- Pair a Phone > Forget Paired Phones removes all phones, at once.
- The Mac sends its screen to the phone only after you turn that on (the eye button, while drawing on a screen), encrypted like
  everything else. It's off at every start, macOS asks for its Screen Recording permission first, and nothing is recorded or stored.
  Once macOS allows it, any paired phone can turn it on, also with nobody at the Mac, and it stays on until it's turned off or PhonePen quits.
- Checking for a new version only reads a number from the website over HTTPS. The apps never download or install anything themselves.
- What this doesn't protect against: programs already running as you on the same computer (they can read the key file), and someone who
  steals a device's key can decrypt connections they recorded earlier. The names of the phone and the computer are visible on the network.

## Protocol

TCP port 45454, advertised over Bonjour as `_phonepen._tcp`. The Mac owns the notes, tools and undo; the phone reports the pen.

QR code: `PHONEPEN1|<Mac public key>|<secret>|<address,address>` (key and secret in base64).

1. Phone sends `PP2 <public key> <16-byte nonce> <name>\n`, the Mac answers the same way (fields in base64, P-256 keys).
2. Both derive two AES-256-GCM keys: ECDH, then HKDF-SHA256 with salt = phone nonce + Mac nonce, info = `phonepen` + phone key
   + Mac key. The first 32 bytes encrypt phone to Mac, the rest Mac to phone.
3. From then on: 2-byte length, ciphertext, tag. The nonce is a counter per direction. Empty messages are keep-alives.
4. The phone's first message starts with `k <secret>` if it has just scanned. The Mac answers with the state, or
   `{"error":"unpaired"}` / `{"error":"busy"}` and hangs up.

Phone to Mac, one per line, in phone pixels:

| Line | Meaning |
|------|---------|
| `s W H` | pad size |
| `d X Y PRESSURE BUTTON` | pen down (BUTTON is 1 while the pen button is held) |
| `m X Y PRESSURE` | pen moved |
| `u` | pen up |
| `h X Y` / `h` | hovering / stopped hovering |
| `c NAME [VALUE]` | button press, see `Model.command` |
| `i` | send me the ink from now on (1.2.0 and later) |
| `v 0` / `v N` | ready to show the screen, from the start / has N pictures of it on this connection (1.3.0 and later) |
| `p ID MS` | ping, once a second, with the time there and back measured last (-1: none yet) |

Mac to phone: the button state as JSON (`PadState` in `mac/Model.swift`), whenever it changes, and once per app
`{"icon":"<target id>","png":"<base64>"}`.

Phones before 1.2.0 take any other message for the button state and stumble over it, so these go only to a phone that asked:

- `{"pong":ID}` answers a ping at once.
- After the first `i` on a connection, every change of the ink: `{"ink":"cut","at":N,"drop":N}` removes strokes, `{"ink":"add","at":N,"rgb":N,"highlighter":B,"pts":"<base64>","more":B}`
  inserts one (`pts`: x, y, width as little-endian 32-bit floats; `more`: the same stroke continues in the next message, as one message holds
  64 KB), and `{"ink":"show","width":N}` ends the change (`width`: of the page, in the units of `pts`).

- After `v 0`, while `show` in the state is `on` and the pen draws on a screen: the screen as H.264 video, at most 60 pictures a second and
  2 not yet confirmed with `v N`. A picture is cut into messages of byte 1, byte 1 if it's the last piece (else 0), data. Put together:
  byte 0 and the picture, or for one that needs no earlier one (the first, and after every change of size) byte 1, then width, height
  and length of the decoder's settings (2 bytes each, big-endian), the settings (SPS and PPS), the picture. All in Annex B format.
  PhonePen's own ink isn't in it. `show` is `ask` while macOS hasn't allowed it. Windows and Linux don't have it yet.

New kinds of messages need the same care: only after the phone asked.

## Build

- `mac/build.sh` builds `mac/build/PhonePen.app` and runs its self-check (needs Xcode or its command line tools).
- Windows and Linux: see [desktop/README.md](desktop/README.md).
- `cd android && ./gradlew :app:assembleDebug` builds `android/app/build/outputs/apk/debug/app-debug.apk` (needs JDK 21 and the Android SDK).

macOS ties the Accessibility permission to the app's signature. `mac/build.sh` signs with the certificate whose hash is in
`mac/.codesign-id` (not in git; list them with `security find-identity -v -p codesigning`), so the permission survives rebuilds.
Without that file every build counts as a new app: the switch in Settings looks on but does nothing. To clear such an entry:
`tccutil reset Accessibility com.phonepen.mac`.

## Release

1. Change `VERSION` and add a `## <version>` section to `CHANGELOG.md`; commit and push.
2. `git tag v<version> && git push origin v<version>`. GitHub Actions builds and publishes the Mac, Windows and Linux apps and the APK (the Mac app and the APK are signed).
3. When the release has its files, set `latest` in `site/public/version.json` and deploy the site: this is what tells the apps about it.
   `play` is the version Google Play has; raise it only once it's live there.
4. Google Play: download `google-play` from that workflow run and upload it, see [docs/play-store/README.md](docs/play-store/README.md).

`site/` is the website, on Cloudflare. A push to `main` that changes it deploys it.

Repository secrets: `MACOS_CERT_P12`, `MACOS_CERT_PASSWORD`, `ANDROID_KEYSTORE_B64`, `ANDROID_KEYSTORE_PASSWORD`, `CLOUDFLARE_API_TOKEN`, `CLOUDFLARE_ACCOUNT_ID`.

## License

[MIT](LICENSE). The Android app includes [ZXing](https://github.com/zxing/zxing) (Apache 2.0). S Pen and Galaxy are trademarks of
Samsung, Mac of Apple; PhonePen is not affiliated with either.
