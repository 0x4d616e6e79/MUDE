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
WRITE(CONTAINER_DELETE, 0, "DELETE FROM containers WHERE container_id = ?1")
WRITE(CHUNK_PUT, 1, "INSERT INTO chunks(cx, cy, cz, data) VALUES(?1, ?2, ?3, ?4) ON CONFLICT(cx, cy, cz) DO UPDATE SET data = excluded.data")
WRITE(PLACED, 0, "INSERT INTO map_placements(map, x, y, z, object) VALUES(?1, ?2, ?3, ?4, ?5) ON CONFLICT DO NOTHING")

READ(META, "SELECT key, value FROM meta")
READ(OBJECTS, "SELECT obj_id, name, ref_total FROM objects")
READ(CONTAINER, "SELECT kind, owner_ref, version, data FROM containers WHERE container_id = ?1")
READ(CHUNK, "SELECT data FROM chunks WHERE cx = ?1 AND cy = ?2 AND cz = ?3")
READ(IS_PLACED, "SELECT 1 FROM map_placements WHERE map = ?1 AND x = ?2 AND y = ?3 AND z = ?4 AND object = ?5")
READ(ANY_CHUNK, "SELECT 1 FROM chunks LIMIT 1")
READ(ALL_CHUNKS, "SELECT cx, cy, cz, data FROM chunks")
READ(ALL_CONTAINERS, "SELECT container_id, kind, owner_ref, version, data FROM containers")
READ(ALL_BODIES, "SELECT container_id FROM characters")

/* Accounts */
WRITE(ACCOUNT_ADD, 1, "INSERT INTO accounts(name, pass_hash, created_at) VALUES(?1, ?2, ?3)")
WRITE(ACCOUNT_MAKE, 1, "INSERT INTO accounts(name, pass_hash, must_change, level, created_at) VALUES(?1, ?2, 1, ?3, ?4)")
WRITE(ACCOUNT_PASSWORD, 1, "UPDATE accounts SET pass_hash = ?2, must_change = ?3 WHERE account_id = ?1")
WRITE(ACCOUNT_REHASH, 0, "UPDATE accounts SET pass_hash = ?3 WHERE account_id = ?1 AND pass_hash = ?2")
WRITE(ACCOUNT_SEEN, 0, "UPDATE accounts SET last_seen_at = ?2 WHERE account_id = ?1")
WRITE(ACCOUNT_LEVEL, 1, "UPDATE accounts SET level = ?2 WHERE account_id = ?1")
WRITE(AUDIT, 1, "INSERT INTO audit(at, account, address, action, target, outcome) VALUES(?1, ?2, ?3, ?4, ?5, ?6)")

#define ACCOUNT_COLUMNS "account_id, name, pass_hash, must_change, level, locked_until, lock_reason, muted_until, created_at, last_seen_at"
READ(ACCOUNT_NAMED, "SELECT " ACCOUNT_COLUMNS " FROM accounts WHERE name = ?1")
READ(ACCOUNT_BY_ID, "SELECT " ACCOUNT_COLUMNS " FROM accounts WHERE account_id = ?1")
#undef ACCOUNT_COLUMNS
READ(AUDIT_LAST, "SELECT at, account, address, action, target, outcome FROM audit ORDER BY audit_id DESC LIMIT ?1")

/* Characters */
WRITE(CHARACTER_PUT, 1, "INSERT INTO characters(char_id, account_id, name, container_id, x, y, z, created_at, last_played_at) "
                        "VALUES(?1, ?2, ?3, ?1, ?4, ?5, ?6, ?7, ?8)")
WRITE(CHARACTER_AT, 1, "UPDATE characters SET x = ?2, y = ?3, z = ?4, last_played_at = ?5 WHERE char_id = ?1")
WRITE(CHARACTER_DELETE, 0, "DELETE FROM characters WHERE char_id = ?1")

READ(CHARACTER_BY_ID, "SELECT char_id, account_id, x, y, z, created_at, last_played_at, name FROM characters WHERE char_id = ?1")
READ(CHARACTERS_OF, "SELECT char_id, name, last_played_at FROM characters WHERE account_id = ?1 ORDER BY char_id")
READ(CHARACTER_NAMED, "SELECT char_id, account_id, x, y, z, created_at, last_played_at, name FROM characters WHERE name = ?1")

#undef READ
#undef WRITE
