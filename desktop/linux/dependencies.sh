#!/bin/sh
# Installs what building on Ubuntu or Debian needs, and with "test" also what the tests need.
set -e
export DEBIAN_FRONTEND=noninteractive
packages="g++ cmake make pkg-config curl ca-certificates file dpkg-dev libgtk-3-dev libxtst-dev libssl-dev libcurl4-openssl-dev ca-certificates libavahi-client-dev libavahi-glib-dev libayatana-appindicator3-dev"
[ "$1" = test ] && packages="$packages xvfb x11-xserver-utils x11-utils xdotool imagemagick openbox picom xterm python3-cryptography zbar-tools dbus fonts-dejavu-core librsvg2-common"
apt-get update -q
apt-get install -qy --no-install-recommends $packages
