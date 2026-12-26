#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Installs the server on this machine with the very commands of setup/README.md, and lets
# systemd or launchd look after it: does it come back when it should, and only then? This
# needs root and changes the machine, so it is for one that nobody needs afterwards.
set -eu
[ "${CI:-}" ] || { echo "This installs a server on this machine. Say CI=1 if you mean it."; exit 2; }
[ "$(id -u)" = 0 ] || { echo "This needs root."; exit 2; }
cd "$(dirname "$0")/.."

work=$(mktemp -d)
secret="seven green teapots sing"
case $(uname) in
  Linux)
    title="## Installing it on Linux" dir=/srv/mud
    pid() { systemctl show -p MainPID --value mud; }
    begin() { systemctl start mud; }
    halt() { systemctl stop mud; }
    as_mud() { runuser -u mud -- "$@"; }
    more() { systemctl status mud; journalctl -u mud -u "stunnel@mud" --no-pager | tail -60; } ;;
  Darwin)
    title="## Installing it on macOS" dir=/usr/local/mud
    pid() { launchctl print system/mud 2>/dev/null | awk '/^[ \t]*pid = /{ print $3; n = 1 } END { if (!n) print 0 }'; }
    begin() { launchctl kickstart system/mud; }
    halt() { launchctl bootout system/mud; }
    as_mud() { sudo -u _mud "$@"; }
    more() { launchctl print system/mud; } ;;
  *) echo "Nobody has written down how to install it here."; exit 2 ;;
esac

fail() {
  echo "FAIL  $*"
  for f in "$work"/*.txt "$dir"/var/log/*.log; do [ -f "$f" ] && { echo "--- $f"; tail -60 "$f"; }; done
  more || true
  exit 1
}

# Types these lines all at once. What the server says is in seen.txt.
client="nc localhost 4000"
play() {
  { sleep 3; for line; do printf '%s\r\n' "$line"; done; sleep 6; } | $client > "$work/seen.txt" 2>&1 &
  nc_job=$!
  sleep 10
  kill "$nc_job" 2>/dev/null || true
  wait "$nc_job" 2>/dev/null || true
}
saw() { grep -q -a -e "$1" "$work/seen.txt" || fail "$2: not seen: $1"; }

# Until another process than $1 runs, and people can sign in again.
comes_back() {
  i=0
  while p=$(pid); [ "$p" = 0 ] || [ "$p" = "$1" ] || ! nc -z localhost 4000 2>/dev/null; do
    i=$((i + 1))
    [ "$i" -lt 60 ] || fail "$2: it does not come back"
    sleep 1
  done
  echo "ok    $2: process $1, now $p"
}
goes() {
  i=0
  while [ "$(pid)" != 0 ]; do i=$((i + 1)); [ "$i" -lt 60 ] || fail "$1: it still runs"; sleep 1; done
}
is_good() { (cd "$dir" && as_mud ./mud --check-db) > "$work/check.txt" 2>&1 || fail "$1: the database"; }

awk -v title="$title" '/^## /{ on = $0 == title } on && /^```/{ code = !code; next } on && code' setup/README.md > "$work/install"
[ "$(wc -l < "$work/install")" -ge 10 ] || fail "the guide has no commands"
sh -ex "$work/install" > "$work/install.txt" 2>&1 || fail "installing it"
once=$(sed -n 's/.*for one use: *//p' "$work/install.txt")
[ "$once" ] || fail "no password for the admin"
comes_back 0 "installed"

play yourname "$once" "$secret" "$secret" 1 1 Hero @status "drop 2 coins" @save look
saw "The Rusty Anchor" "the first visit"
saw "Program" "the admin"
saw "You drop 2 silver coins" "the game"
echo "ok    an admin signs in and plays"

p=$(pid)
kill -9 "$p"
comes_back "$p" "killed"
play yourname "$secret" 1 "get 2 coins"
saw "You take 2 silver coins" "after it was killed"

p=$(pid)
play yourname "$secret" 1 "@restart 0 A test" yes
comes_back "$p" "@restart"

play yourname "$secret" 1 "@shutdown 0 The end" yes
goes "@shutdown"
sleep 15
[ "$(pid)" = 0 ] || fail "@shutdown: it came back"
is_good "@shutdown"
echo "ok    @shutdown ends it"

begin
comes_back 0 "started again"
if [ "$(uname)" = Linux ]; then
  # TLS as in the guide, with a certificate that nobody trusts.
  apt-get install -y stunnel4 openssl > "$work/apt.txt" 2>&1 || fail "installing stunnel"
  openssl req -x509 -newkey rsa:2048 -nodes -keyout /etc/stunnel/mud.key -out /etc/stunnel/mud.crt -days 2 -subj /CN=localhost 2> "$work/key.txt"
  sed -e 's|^cert = .*|cert = /etc/stunnel/mud.crt|' -e 's|^key = .*|key = /etc/stunnel/mud.key|' setup/stunnel.conf > /etc/stunnel/mud.conf
  [ -e /proc/net/if_inet6 ] || sed -i 's|^accept = .*|accept = 4002|' /etc/stunnel/mud.conf
  systemctl enable --now stunnel@mud
  i=0
  until nc -z localhost 4002 2>/dev/null; do i=$((i + 1)); [ "$i" -lt 30 ] || fail "stunnel does not listen"; sleep 1; done
  client="openssl s_client -quiet -connect localhost:4002"
  play yourname "$secret" 1 @who
  saw "Yourname *Hero *playing *[:1][:2]" "TLS"          # 127.0.0.1 or ::1
  echo "ok    an admin plays through the TLS proxy"
fi
halt
goes "stopped"
is_good "stopped"
tail -1 "$dir/var/log/server.log"
echo "ok    stopped by the system"
rm -rf "$work"
