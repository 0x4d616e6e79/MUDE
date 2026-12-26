-- SPDX-License-Identifier: GPL-2.0-only
-- The configuration of the server (DESIGN.md, section 16). Every setting is
-- shown with its default; take away the first "--" of a line to change one.
-- Those marked R need a restart, the others take effect with @config reload.
-- Check this file with: mud --check-config

return {
  dir = {
    -- content = "content",         -- R Scripts and maps, relative to the configuration file
    -- var = "var",                 -- R Database, logs and backups, relative to the configuration file
  },
  net = {
    -- port = 4000,                 -- R Plain telnet; 0 to 65535
    -- proxy_port = 4001,           -- R From the TLS proxy, loopback only; 0 to 65535
    -- max_sessions = 500,          -- R Connected sessions; 1 to 4000
    -- output_max = 65536,          -- Output bytes waiting per session; 4096 to 16777216
    -- memory_mb = 64,              -- R Memory of all sessions together; 4 to 65536
  },
  admin = {
    -- require_tls = true,          -- Admin commands need a secure connection
  },
  input = {
    -- raw_bytes = 2048,            -- R Raw buffer per session; 256 to 65536
    -- line_max = 512,              -- R Longest line; 80 to 4096
    -- subneg_max = 64,             -- R Longest telnet subnegotiation; 16 to 1024
    -- dropped_per_min = 50,        -- Bad characters before a warning, then a disconnect; 1 to 100000
  },
  rate = {
    -- cmd_burst = 10,              -- Commands at once; 1 to 1000
    -- cmd_per_sec = 4,             -- Commands per second; 1 to 1000
    -- cmd_queue = 20,              -- Lines that may wait; 1 to 1000
    -- bytes_per_sec = 1024,        -- Input rate; 64 to 1048576
    -- conn_per_ip_min = 10,        -- New connections per address per minute; 1 to 100000
    -- sessions_per_ip = 5,         -- Concurrent sessions per address; 1 to 4000
    -- signups_per_ip_hour = 5,     -- New accounts per address per hour; 1 to 100000
    -- admin_factor = 5,            -- Admin limits are this many times higher; 1 to 100
  },
  budget = {
    -- window_ms = 10000,           -- Window for the time budget; 1000 to 600000
    -- cpu_ms = 250,                -- Server time allowed per window; 1 to 600000
  },
  hold = {
    -- base_sec = 10,               -- First hold; 1 to 3600
    -- max_strikes = 3,             -- Holds before a disconnect; 1 to 100
  },
  act = {
    -- cone_degrees = 60,           -- Width of a directional action; 1 to 180
    -- distance_max = 20,           -- Farthest spread; 1 to 32
    -- depth_max = 16,              -- Chain depth per command; 1 to 32
    -- queue_max = 1000,            -- Facts per command; 1 to 100000
  },
  obj = {
    -- mods_max = 32,               -- Modifiers per reference; 1 to 1000
    -- refs_max = 1000,             -- References per container; 1 to 100000
    -- chunk_max = 10000,           -- References lying in the locations of a chunk; 1 to 1000000
    -- nest_max = 8,                -- Containers inside containers; 1 to 32
  },
  value = {
    -- bytes_max = 4096,            -- Size of one value; 64 to 65536
    -- depth_max = 8,               -- Depth of one value; 1 to 16
  },
  script = {
    -- handler_instr = 200000,      -- Instructions per handler; 1000 to 100000000
    -- command_instr = 2000000,     -- Instructions per command, everything included; 1000 to 1000000000
    -- command_ms = 100,            -- Deadline per command; 1 to 60000
    -- pattern_steps = 1000000,     -- Steps inside C library loops per command; 1000 to 1000000000
    -- memory_mb = 128,             -- R Lua memory; 4 to 4096
    -- tasks_max = 2000,            -- Commands and tasks waiting; 1 to 100000
    -- tasks_per_pc = 10,           -- Commands and tasks waiting for one player; 1 to 1000
  },
  world = {
    -- memory_mb = 256,             -- R World memory; 4 to 65536
    -- tick_ms = 100,               -- Tick length; 10 to 1000
    -- command_ms = 50,             -- Time slice for commands; 1 to 1000
    -- timer_ms = 20,               -- Time slice for timers; 1 to 1000
    -- unload_sec = 300,            -- Idle time before a chunk unloads; 1 to 86400
  },
  db = {
    -- save_ms = 5000,              -- Save interval; 50 to 600000
    -- backup_keep = 14,            -- Backups kept; 1 to 1000
  },
  log = {
    -- bytes_max = 10485760,        -- Log size before rotation; 4096 to 1073741824
    -- keep = 10,                   -- Old logs kept; 0 to 100
  },
  session = {
    -- login_sec = 60,              -- Time to sign in; 5 to 3600
    -- idle_sec = 1800,             -- Idle time in play before signing out; 10 to 86400
    -- linkdead_sec = 60,           -- Time a character stays after a lost connection; 0 to 3600
  },
  account = {
    -- characters_max = 10,         -- Characters per account; 1 to 100
  },
  auth = {
    -- memory_kb = 65536,           -- Argon2 memory; 64 to 4194304
    -- passes = 3,                  -- Argon2 passes; 1 to 100
  },
}
