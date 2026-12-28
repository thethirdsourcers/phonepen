#!/bin/sh
# Builds mac/build/PhonePen.app for this Mac's processor (ARCHS="arm64 x86_64" for both, as in releases).
# macOS ties the Accessibility permission to the signature. Put the hash of a certificate from
# `security find-identity -v -p codesigning` in mac/.codesign-id (not in git) to keep the permission across builds.
# SIGN_ID overrides it. Without either the signature changes with every build and the permission has to be given again.
set -e
cd "$(dirname "$0")"
app=build/PhonePen.app/Contents
mkdir -p "$app/MacOS" "$app/Resources"
if [ ! -f AppIcon.icns ]; then
  swift icon.swift build/AppIcon.iconset
  iconutil -c icns build/AppIcon.iconset -o AppIcon.icns
fi
cp AppIcon.icns "$app/Resources/"
cat > "$app/Info.plist" <<'P'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleExecutable</key><string>PhonePen</string>
<key>CFBundleIconFile</key><string>AppIcon</string>
<key>CFBundleIdentifier</key><string>com.phonepen.mac</string>
<key>CFBundleName</key><string>PhonePen</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>VERSION</string>
<key>LSMinimumSystemVersion</key><string>14.0</string>
<key>NSHighResolutionCapable</key><true/>
<key>NSLocalNetworkUsageDescription</key><string>PhonePen receives your pen strokes from your phone over Wi-Fi.</string>
<key>NSBonjourServices</key><array><string>_phonepen._tcp</string></array>
</dict></plist>
P
sed -i '' "s/>VERSION</>$(cat ../VERSION)</" "$app/Info.plist"
set --
for arch in ${ARCHS:-$(uname -m)}; do
  swiftc -O -swift-version 5 -target "$arch-apple-macos14.0" App.swift Targets.swift Model.swift Canvas.swift Pointer.swift Link.swift ScreenVideo.swift Updates.swift SelfCheck.swift -o "build/PhonePen-$arch"
  set -- "$@" "build/PhonePen-$arch"
done
lipo -create "$@" -output "$app/MacOS/PhonePen"
rm "$@"
id=${SIGN_ID:-$(cat .codesign-id 2>/dev/null || true)}
codesign --force --sign "${id:--}" build/PhonePen.app
"$app/MacOS/PhonePen" --selfcheck
