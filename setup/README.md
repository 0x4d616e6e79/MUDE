# Running the server

1. `make -j MODE=release`, then copy `build/release/mud` and `content/` to a directory of
   its own, such as `/srv/mud`. The server writes only to `var/` below it. Whoever gives the
   program to others gives them `LICENSE`, `third_party/lua/LICENSE` and the source as well.
2. Settings go in `mud.conf.lua` beside them; the one in the top directory shows all of
   them. Without the file, all have their defaults.
   `mud --check-config` and `mud --check-content` tell what is wrong with either. The
   second loads every script and tries every map.
3. `mud --make-admin <name>` makes the first admin and prints a password for one sign-in.
   Run it as the user the server runs as, while the server is stopped.
4. Start it with `mud.service` (systemd) or `mud.plist` (launchd). Both start it again after
   a crash and after `@restart`, but not after `@shutdown`.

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
