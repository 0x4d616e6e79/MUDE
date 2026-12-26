# Running the server

The server needs one directory of its own, here `/srv/mud`, and a user of its own, here `mud`.
It writes only to `var/` in that directory.

## Installing it on Linux

Build it where the source is:

```sh
make -j MODE=release
```

Then, as root and still in that directory:

```sh
useradd --system --home-dir /srv/mud --shell /usr/sbin/nologin mud
mkdir -p /srv/mud
cp -r build/release/mud mud.conf.lua content /srv/mud/
cp setup/mud.service /etc/systemd/system/
install -d -o mud -g mud -m 700 /srv/mud/var
cd /srv/mud
./mud --check-config
./mud --check-content
```

The last two tell what is wrong with the settings and with the game. The second loads every
script and tries every map. `mud.conf.lua` shows all settings with their defaults.

Make the first admin while the server does not run. This prints a password for one sign-in:

```sh
runuser -u mud -- ./mud --make-admin yourname
```

Then start it:

```sh
systemctl daemon-reload
systemctl enable --now mud
systemctl status mud
```

It starts again after a crash and after `@restart`, but not after `@shutdown`. What it has to
say is in `var/log` and in `journalctl -u mud`.

Now `telnet localhost 4000` on that machine shows the game. Sign in with the name and the
password from above.

Whoever gives the program to others gives them `LICENSE`, `third_party/lua/LICENSE` and the
source as well.

## Installing it on macOS

Build it where the source is:

```sh
make -j MODE=release
```

Then, as root (`sudo -s`) and still in that directory. If `dscl . -list /Users UniqueID` shows
that somebody has the number 380 already, take another one.

```sh
dscl . -create /Groups/_mud PrimaryGroupID 380
dscl . -create /Users/_mud UniqueID 380
dscl . -create /Users/_mud PrimaryGroupID 380
dscl . -create /Users/_mud UserShell /usr/bin/false
dscl . -create /Users/_mud NFSHomeDirectory /usr/local/mud
mkdir -p /usr/local/mud
cp -R build/release/mud mud.conf.lua content /usr/local/mud/
cp setup/mud.plist /Library/LaunchDaemons/
install -d -o _mud -g _mud -m 700 /usr/local/mud/var
cd /usr/local/mud
./mud --check-config
./mud --check-content
```

Make the first admin while the server does not run. This prints a password for one sign-in:

```sh
sudo -u _mud ./mud --make-admin yourname
```

Then start it:

```sh
launchctl bootstrap system /Library/LaunchDaemons/mud.plist
launchctl print system/mud
```

It starts again after a crash and after `@restart`, but not after `@shutdown`; then
`launchctl kickstart system/mud` does it. `launchctl bootout system/mud` stops it for good.
What it has to say is in `var/log`. If it does not start at all, `sudo -u _mud ./mud` tells why.

## TLS

Install stunnel (`apt-get install stunnel4` on Debian and Ubuntu) and get a certificate for
the name of the machine, from Let's Encrypt for example. Copy `setup/stunnel.conf` to
`/etc/stunnel/mud.conf`, write the paths of the certificate and its key into it, and start it:

```sh
systemctl enable --now stunnel@mud
openssl s_client -quiet -connect localhost:4002
```

The second shows the game if everything is right. `systemctl restart stunnel@mud` after each
new certificate; players who came through it are disconnected and can sign in again.

## Ports

| Port | For |
| --- | --- |
| 4000 | Plain telnet. Anybody on the way can read it, passwords included |
| 4001 | From the TLS proxy; listens on this machine only. Never open it to others |
| 4002 | TLS, by stunnel with `stunnel.conf` |

Admin commands work only over TLS or from the machine itself. From there,
`telnet localhost 4000` through SSH is as good as TLS.

To allow nothing but TLS, close port 4000 in the firewall.

## Changing the game

Copy changed files into `content/` while the server runs, then, as an admin in the game:

1. `@script check all` tells what is wrong with them, and changes nothing.
2. `@script reload all` switches to them. People go on playing.
3. `@map check all` shows what the maps would change, `@map import all` puts it into the world.

Try them before on a copy of the directory: `mud --check-content` needs no running server.

## A new version of the program

1. `@backup now`, then `@shutdown 5 New version`.
2. Copy the new `mud` over the old one.
3. `mud --check-config` and `mud --check-content`, then start the server. If the database has
   to change, it makes a backup first. An older program refuses a newer database, so going
   back means going back to that backup.

## Backups

The server makes one a day in `var/backups` and keeps the newest 14 (`db.backup_keep`);
`@backup now` makes one at once. Copy them to another machine: a broken disk takes both.

To go back to one:

1. Stop the server.
2. Move `var/mud.db` and `var/mud.db-wal` out of the way. The second belongs to the old
   file and would damage the new one.
3. Copy the backup to `var/mud.db`, and run `mud --check-db`.
4. Start the server.
