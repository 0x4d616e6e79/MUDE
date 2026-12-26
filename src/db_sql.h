/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Every SQL statement the server uses. No statement is ever put together from
 * text at run time. The numbers in the comments are the parameters.
 *
 * WRITE(id, must, sql): with must, it is an error when no row is changed.
 * READ(id, sql)
 */
#ifndef READ
#define READ(id, sql)
#endif
#ifndef WRITE
#define WRITE(id, must, sql)
#endif

/* The world */
WRITE(META_PUT, 1, "INSERT INTO meta(key, value) VALUES(?1, ?2) ON CONFLICT(key) DO UPDATE SET value = excluded.value")
WRITE(OBJECT_PUT, 1, "INSERT INTO objects(obj_id, name, ref_total) VALUES(?1, ?2, ?3) "
                     "ON CONFLICT(obj_id) DO UPDATE SET ref_total = excluded.ref_total WHERE name = excluded.name")
WRITE(OBJECT_DELETE, 0, "DELETE FROM objects WHERE obj_id = ?1")
WRITE(CONTAINER_PUT, 1, "INSERT INTO containers(container_id, kind, owner_ref, version, data) VALUES(?1, ?2, ?3, ?4, ?5) "
                        "ON CONFLICT(container_id) DO UPDATE SET kind = excluded.kind, owner_ref = excluded.owner_ref, "
                        "version = excluded.version, data = excluded.data")
/* A character that wrongly claims the container would make the whole batch fail, now and every time. */
WRITE(CONTAINER_DELETE, 0, "DELETE FROM containers WHERE container_id = ?1 AND NOT EXISTS(SELECT 1 FROM characters WHERE container_id = ?1)")
WRITE(CHUNK_PUT, 1, "INSERT INTO chunks(cx, cy, cz, data) VALUES(?1, ?2, ?3, ?4) ON CONFLICT(cx, cy, cz) DO UPDATE SET data = excluded.data")
WRITE(PLACED, 0, "INSERT INTO map_placements(map, x, y, z, object) VALUES(?1, ?2, ?3, ?4, ?5) ON CONFLICT DO NOTHING")

READ(META, "SELECT key, value FROM meta")
READ(OBJECTS, "SELECT obj_id, name, ref_total FROM objects")
READ(CONTAINER, "SELECT kind, owner_ref, version, data FROM containers WHERE container_id = ?1")
READ(CHUNK, "SELECT data FROM chunks WHERE cx = ?1 AND cy = ?2 AND cz = ?3")
READ(IS_PLACED, "SELECT 1 FROM map_placements WHERE map = ?1 AND x = ?2 AND y = ?3 AND z = ?4 AND object = ?5")
/* What needs the counters: the highest number in use, and whether there is anything at all. */
READ(IN_USE, "SELECT coalesce(max(container_id), 0), EXISTS(SELECT 1 FROM objects) OR EXISTS(SELECT 1 FROM chunks) FROM containers")
READ(ANY_CHUNK, "SELECT 1 FROM chunks LIMIT 1")
READ(ALL_CHUNKS, "SELECT cx, cy, cz, data FROM chunks")
READ(ALL_CONTAINERS, "SELECT container_id, kind, owner_ref, version, data FROM containers")
READ(ALL_BODIES, "SELECT container_id, (SELECT kind FROM containers c WHERE c.container_id = p.container_id) FROM characters p")

/* Accounts */
WRITE(ACCOUNT_ADD, 1, "INSERT INTO accounts(name, pass_hash, created_at) VALUES(?1, ?2, ?3)")
WRITE(ACCOUNT_MAKE, 1, "INSERT INTO accounts(name, pass_hash, must_change, level, created_at) VALUES(?1, ?2, 1, ?3, ?4)")
WRITE(ACCOUNT_PASSWORD, 1, "UPDATE accounts SET pass_hash = ?2, must_change = ?3 WHERE account_id = ?1")
WRITE(ACCOUNT_REHASH, 0, "UPDATE accounts SET pass_hash = ?3 WHERE account_id = ?1 AND pass_hash = ?2")
WRITE(ACCOUNT_SEEN, 0, "UPDATE accounts SET last_seen_at = ?2 WHERE account_id = ?1")
/* Whatever happens, one admin who can sign in is left: these change nothing otherwise. */
#define ANOTHER_ADMIN "EXISTS(SELECT 1 FROM accounts o WHERE o.level >= 100 AND o.account_id <> ?1 AND o.locked_until BETWEEN 0 AND unixepoch())"
WRITE(ACCOUNT_LEVEL, 1, "UPDATE accounts SET level = ?2 WHERE account_id = ?1 AND (?2 >= 100 OR level < 100 OR " ANOTHER_ADMIN ")")
WRITE(ACCOUNT_LOCK, 1, "UPDATE accounts SET locked_until = ?2, lock_reason = ?3 WHERE account_id = ?1 AND (?2 = 0 OR level < 100 OR " ANOTHER_ADMIN ")")
WRITE(ACCOUNT_DELETE, 0, "DELETE FROM accounts WHERE account_id = ?1 AND (level < 100 OR " ANOTHER_ADMIN ")")
#undef ANOTHER_ADMIN
WRITE(ACCOUNT_MUTE, 1, "UPDATE accounts SET muted_until = ?2 WHERE account_id = ?1")
WRITE(ACCOUNT_RENAME, 1, "UPDATE accounts SET name = ?2 WHERE account_id = ?1")
WRITE(NOTE_ADD, 1, "INSERT INTO account_notes(account_id, author, at, body) VALUES(?1, ?2, ?3, ?4)")
WRITE(SETTING_PUT, 1, "INSERT INTO settings(key, value) VALUES(?1, ?2) ON CONFLICT(key) DO UPDATE SET value = excluded.value")
WRITE(SETTING_DELETE, 0, "DELETE FROM settings WHERE key = ?1")
WRITE(BAN_PUT, 1, "INSERT INTO bans(range, until, reason, created_by, created_at) VALUES(?1, ?2, ?3, ?4, ?5) "
                  "ON CONFLICT(range) DO UPDATE SET until = excluded.until, reason = excluded.reason, created_by = excluded.created_by, created_at = excluded.created_at")
WRITE(BAN_DELETE, 0, "DELETE FROM bans WHERE range = ?1")
WRITE(AUDIT_OUTCOME, 0, "UPDATE audit SET outcome = ?2 WHERE audit_id = ?1 AND outcome = 'started'")
WRITE(AUDIT, 1, "INSERT INTO audit(at, account, address, action, target, outcome) VALUES(?1, ?2, ?3, ?4, ?5, ?6)")

#define ACCOUNT_COLUMNS "account_id, name, pass_hash, must_change, level, locked_until, lock_reason, muted_until, created_at, last_seen_at"
READ(ACCOUNT_NAMED, "SELECT " ACCOUNT_COLUMNS " FROM accounts WHERE name = ?1")
READ(ACCOUNT_BY_ID, "SELECT " ACCOUNT_COLUMNS " FROM accounts WHERE account_id = ?1")
READ(ALL_ACCOUNTS, "SELECT " ACCOUNT_COLUMNS " FROM accounts")
#undef ACCOUNT_COLUMNS
/* ?1 part of the name, ?2 least level, ?3 locked until later than this (or forever) when not 0, ?4 last seen before */
READ(ACCOUNTS_LIKE, "SELECT name, level, locked_until, muted_until, last_seen_at, (SELECT count(*) FROM characters c WHERE c.account_id = a.account_id) FROM accounts a "
                    "WHERE instr(lower(name), ?1) > 0 AND level >= ?2 AND (?3 = 0 OR locked_until < 0 OR locked_until > ?3) "
                    "AND (?4 = 0 OR coalesce(last_seen_at, created_at) < ?4) ORDER BY name COLLATE NOCASE LIMIT 1000")
READ(NOTES, "SELECT at, author, body FROM account_notes WHERE account_id = ?1 ORDER BY note_id")
READ(FAILED_SIGN_INS, "SELECT at, address FROM audit WHERE account = ?1 AND action IN ('sign-in', 'password', 'admin password') AND outcome = 'failed' ORDER BY at DESC LIMIT 5")
READ(SETTING, "SELECT value FROM settings WHERE key = ?1")
READ(BANS, "SELECT range, until, reason, created_by FROM bans")
/* ?1 account, ?2 part of the action, ?3 not before; empty text for any */
READ(AUDIT_FIND, "SELECT at, account, address, action, target, outcome FROM audit WHERE (?1 = '' OR account = ?1 COLLATE NOCASE) "
                 "AND (?2 = '' OR instr(action, ?2) > 0) AND at >= ?3 ORDER BY audit_id DESC LIMIT 500")
READ(AUDIT_LAST, "SELECT at, account, address, action, target, outcome FROM audit ORDER BY audit_id DESC LIMIT ?1")

/* Characters */
WRITE(CHARACTER_PUT, 1, "INSERT INTO characters(char_id, account_id, name, container_id, x, y, z, created_at, last_played_at) "
                        "VALUES(?1, ?2, ?3, ?1, ?4, ?5, ?6, ?7, ?8)")
WRITE(CHARACTER_AT, 1, "UPDATE characters SET x = ?2, y = ?3, z = ?4, last_played_at = ?5, name = ?6, account_id = ?7 WHERE char_id = ?1")
WRITE(CHARACTER_DELETE, 0, "DELETE FROM characters WHERE char_id = ?1")

/* The last column: it has an account, and a container that is its own. Otherwise it could never be saved. */
#define A_CHARACTER "SELECT char_id, account_id, x, y, z, created_at, last_played_at, name, container_id = char_id AND EXISTS(SELECT 1 FROM accounts a " \
                    "WHERE a.account_id = c.account_id) AND (SELECT count(*) FROM characters o WHERE o.container_id = c.char_id) = 1 FROM characters c"
READ(CHARACTER_BY_ID, A_CHARACTER " WHERE char_id = ?1")
READ(ALL_CHARACTERS, A_CHARACTER)
#undef A_CHARACTER
READ(CHARACTERS_LIKE, "SELECT c.name, a.name, c.x, c.y, c.z, c.last_played_at FROM characters c JOIN accounts a USING (account_id) "
                      "WHERE instr(lower(c.name), ?1) > 0 ORDER BY c.name COLLATE NOCASE LIMIT 1000")
READ(CHARACTERS_OF, "SELECT char_id, name, last_played_at FROM characters WHERE account_id = ?1 ORDER BY char_id")
READ(CHARACTER_NAMED, "SELECT char_id, account_id, x, y, z, created_at, last_played_at, name FROM characters WHERE name = ?1")

#undef READ
#undef WRITE
