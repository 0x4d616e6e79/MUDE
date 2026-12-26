/* SPDX-License-Identifier: GPL-2.0-only */
/* What admins read after each command, and visitors after each answer: mostly
 * after mistakes. See DESIGN.md, sections 11 and 12.
 *
 * A row has the lines that are typed, separated by |, and what must be seen
 * from the first to the last of them, separated by |. What starts with ~ must
 * not be seen. A line with ! is not typed: it makes something happen, see
 * happens(). Alice is the admin. Bob plays, Carol has a character that is not
 * in the world, Dave has none, and Erin is an admin, too. */
#include "game.h"
#include "platform_file.h"
#include <stdlib.h>

typedef struct talk { const char *lines, *want; } talk;

static const talk orders[] = {
  /* Words */
  { "@", "There is no such command. Type @help to see all of them." },
  { "@ help", "There is no such command." }, { "@helpme", "There is no such command." }, { "@hel", "There is no such command." }, { "@HELP motd", "There is no such command." },
  { "@@help", "There is no such command." }, { "@{red}", "There is no such command." }, { "@%s%n", "There is no such command." },
  { "@account", "Usage: @account list|@account delete|~There is no such command" }, { "@account lst", "Usage: @account list" }, { "@account LIST", "Usage: @account list" }, { "@accountlist", "There is no such command." },
  { "@help", "@help [group]|@status|How the server is doing." }, { "@help account", "@account show Alice|~@shutdown" }, { "@help nothing", "There is no help about that. Type @help for everything." },
  { "@help @account", "There is no help about that." }, { "@help account list", "Usage: @help [group]" }, { "@help goto", "Needs a character in the world." },
  { "@who x", "Usage: @who" }, { "@save x", "Usage: @save" }, { "@status x", "Usage: @status" }, { "@backup now x", "Usage: @backup now" }, { "@db check x", "Usage: @db check" }, { "@session stop x", "Usage: @session stop" },
  /* Accounts */
  { "@account list", "Alice|Bob|Carol|Dave|Erin" }, { "@account list bo", "Bob|~Carol" }, { "@account list BO", "Bob|~Carol" }, { "@account list a", "Alice|Carol|Dave|~Erin|~Bob" }, { "@account list zzz", "No account fits.|~Bob" },
  { "@account list b%", "No account fits.|~Bob" }, { "@account list _ob", "No account fits.|~Bob" }, { "@account list *", "No account fits." }, { "@account list '", "No account fits." }, { "@account list \\", "No account fits." },
  { "@account list admin", "Alice|Erin|~Bob" }, { "@account list admin e", "Erin|Alice|~Bob" }, { "@account list erin admin", "Erin|~Alice" }, { "@account list locked", "No account fits." },
  { "@account lock bob 1h|yes|@account list locked", "Bob|locked until|~Carol" }, { "@account lock bob forever|yes|@account list bob", "locked forever" },
  { "@account list unseen", "Since when? For example: unseen 30d|~Bob" }, { "@account list unseen 5x", "5x is not a duration. Use 30m, 12h, 7d or forever.|~Bob" }, { "@account list unseen 1d", "No account fits." }, { "@account list unseen forever", "Bob|Carol" },
  { "@account list a b", "Only one part of a name, please.|~Bob" }, { "@account list a b c d e f", "Usage: @account list" },
  { "@account show", "Usage: @account show <account>|Example: @account show Alice" }, { "@account show nobody", "There is no account nobody." }, { "@account show b", "There is no account b." }, { "@account show bob x", "Usage: @account show" },
  { "@account show {red}", "There is no account {red}." }, { "@account show bob'--", "There is no account bob'--." }, { "@account show %s%s%n", "There is no account %s%s%n." },
  { "@account show aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "There is no account aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.|~aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa." },
  { "@account show BOB", "Bob|player|signed in now, session|127.0.0.1|Bob" }, { "@account show carol", "Carol|~signed in now" }, { "@account show dave", "Dave|~signed in now" }, { "@account show erin", "admin" },
  { "@account create", "Usage: @account create" }, { "@account create ab", "The name of an account needs 3 to 16 letters and nothing else, and a few words cannot be used.|~shown only now" }, { "@account create new", "a few words cannot be used" }, { "@account create here", "a few words cannot be used" },
  { "@account create bob", "~shown only now" }, { "@account create Fred", "Its password, shown only now and good for one sign-in" }, { "@account create Fred|@account show fred", "has a one-time password" }, { "@account create Fr3d", "needs 3 to 16 letters" },
  { "@account lock bob", "Usage: @account lock" }, { "@account lock bob soon", "soon is not a duration." }, { "@account lock bob 0m", "0m is not a duration." }, { "@account lock bob -5m", "-5m is not a duration." }, { "@account lock bob 5", "5 is not a duration." },
  { "@account lock bob 5M", "5M is not a duration." }, { "@account lock bob 1.5h", "1.5h is not a duration." }, { "@account lock bob 9999999d", "9999999d is not a duration." }, { "@account lock bob 999999d|yes|@account show bob", "Done." },
  { "@account lock alice 5m", "You cannot do this to your own account." }, { "@account lock nobody 5m", "There is no account nobody." }, { "@account lock bob 5m|no", "Nothing was done.|~Done." }, { "@account lock bob 5m|", "Nothing was done." }, { "@account lock bob 5m|YES", "Nothing was done." },
  { "@account lock bob 5m|yes |@account show bob", "locked until" }, { "@account lock bob 5m Because {red}I can{/}.|yes|@account show bob", "(Because {red}I can{/}.)" }, { "@account lock bob 5m|@who", "Nothing was done about your last command." },
  { "@account unlock bob", "~Type yes" }, { "@account lock carol 5m|yes|@account unlock carol|yes|@account show carol", "~locked until 20|Done." }, { "@account unlock nobody", "There is no account nobody." },
  { "@account mute bob 5m|@account show bob", "muted until" }, { "@account mute alice 5m Too loud.", "The staff has muted you until|. Reason: Too loud." }, { "@account mute alice 5m", "The staff has muted you until|~Reason" }, { "@account mute alice forever", "The staff has muted you forever.|~Reason" }, { "@account mute alice 5m x", ". Reason: x" }, { "@account mute bob 5m|@account unmute bob|@account show bob", "Done." }, { "@account unmute bob", "~wrong" }, { "@account mute bob", "Usage: @account mute" },
  { "@account password bob|no", "The password of the account Bob stops working.|Nothing was done." }, { "@account password bob|yes", "Its password, shown only now and good for one sign-in" }, { "@account password alice|no", "whoever is signed in with the account is disconnected.|Nothing was done." }, { "@account password nobody", "There is no account nobody." },
  { "@account level bob", "Usage: @account level" }, { "@account level bob boss", "The level is player or admin." }, { "@account level bob 100", "The level is player or admin." }, { "@account level bob ADMIN", "The level is player or admin." }, { "@account level alice player", "You cannot do this to your own account." },
  { "@account level bob admin|yes|@account show bob", "admin" }, { "@account level erin player|yes|@account show erin", "player" }, { "@account level bob player", "~Type yes" }, { "@account level nobody admin", "There is no account nobody." },
  { "@account rename bob", "Usage: @account rename" }, { "@account rename bob carol", "~Type yes" }, { "@account rename bob x", "The name of an account needs 3 to 16 letters|~Type yes" }, { "@account rename bob none", "a few words cannot be used" }, { "@account rename bob Bobby|yes|@account show bobby|@account show bob", "Bobby|There is no account bob." },
  { "@account rename bob BOB", "The name Bob is taken." }, { "@account rename nobody Bobby", "There is no account nobody." }, { "@account rename bob Bobby|no|@account show bob", "Nothing was done.|~There is no account" },
  { "@account delete bob|no", "Bob| and everything they have.|Nothing was done." }, { "@account delete dave|no", "no characters." }, { "@account delete alice", "You cannot do this to your own account." }, { "@account delete dave|yes|@account show dave", "Done.|There is no account dave." },
  { "@account delete bob|yes|@char show bob|@account show bob", "There is no character bob.|There is no account bob." }, { "@account delete nobody", "There is no account nobody." },
  { "@account note bob", "There are no notes about Bob." }, { "@account note bob Seen {red}twice{/}.|@account note bob", "twice" }, { "@account note bob one|@account note bob two|@account note bob|@account show bob", "one|two|Staff notes" }, { "@account note nobody", "There is no account nobody." },
  /* Characters */
  { "@char list", "Alice|Bob|Carol" }, { "@char list ar", "Carol|~Bob" }, { "@char list %", "No character fits." }, { "@char list dave", "No character fits." }, { "@char list a b", "Usage: @char list" },
  { "@char show nobody", "There is no character nobody." }, { "@char show dave", "There is no character dave." }, { "@char show me", "Alice|coin" }, { "@char show here", "There is no character here." }, { "@char show bob", "Bob|coin|purse|bag|~Carol" }, { "@char show CAROL", "Carol|coin|It carries" },
  { "@char rename bob carol", "~Type yes" }, { "@char rename bob x", "The name of a character needs 3 to 16 letters" }, { "@char rename bob Bobby|yes|@char show bobby|@char show bob", "Bobby|There is no character bob." }, { "@char rename carol Carla|yes|@char show carla", "Carla|coin" }, { "@char rename nobody Bobby", "There is no character nobody." },
  { "@char transfer bob bob", "Bob belongs to that account already." }, { "@char transfer bob nobody", "There is no account nobody." }, { "@char transfer nobody bob", "There is no character nobody." }, { "@char transfer carol dave|yes|@account show dave", "Done.|Carol" }, { "@char transfer bob dave|no", "It leaves the world first.|Nothing was done." },
  { "@char move bob", "Usage: @char move" }, { "@char move bob 1", "A place is here, or three numbers: x y z." }, { "@char move bob 1 2", "A place is here, or three numbers: x y z." }, { "@char move bob 1 2 x", "x is not a number from" }, { "@char move bob 1 2 999|@char show bob", "Done.|1 2 999" }, { "@char move bob 1 2 40000", "That is outside of the world." },
  { "@char move bob 99999999999999999999 0 0", "99999999999999999999 is not a number from" }, { "@char move bob 9000000 0 0", "9000000 is not a number from" }, { "@char move bob -9000000 0 0", "-9000000 is not a number from" }, { "@char move bob 1 2 3 4", "Usage: @char move" }, { "@char move bob here 1", "That is a word too many." }, { "@char move nobody 0 0 0", "There is no character nobody." },
  { "@char move bob 0 0 0", "Done." }, { "@char move carol 0 0 0", "Done." }, { "@char move bob here", "Done." }, { "@char move bob 90000 -90000 5|@char show bob", "Done.|90000 -90000 5" },
  { "@char give bob", "Usage: @char give" }, { "@char give bob dragon", "There is no object dragon." }, { "@char give bob coin 0", "0 is not a number from 1 to" }, { "@char give bob coin -1", "-1 is not a number from 1 to" }, { "@char give bob coin x", "x is not a number" }, { "@char give bob coin 5|@char show bob", "Done.|8" },
  { "@char give carol coin 5", "Carol is not in the world." }, { "@char give nobody coin", "There is no character nobody." }, { "@char give bob coin 1 1", "Usage: @char give" },
  { "@char take bob", "Usage: @char take" }, { "@char take bob #999999", "There is no reference #999999." }, { "@char take bob me", "me is not the number of a reference. @look shows them." }, { "@char take bob $C", "Bob does not have that." }, { "@char take bob $c|yes|@char show bob", "Done.|bag" }, { "@char take bob $b|no", " and everything in it.|Nothing was done." },
  { "@char delete alice", "You are playing this character. Leave the world first." }, { "@char delete me", "You are playing this character." }, { "@char delete carol|yes|@char show carol|@account show carol", "There is no character carol.|~There is no account" }, { "@char delete bob|yes|@who", "Done." }, { "@char delete nobody", "There is no character nobody." },
  /* Connections */
  { "@who", "Alice|Bob|~Carol" }, { "@session show bob", "Address|127.0.0.1|Bob" }, { "@session show me", "Alice" }, { "@session show 0", "There is no session 0." }, { "@session show 999", "There is no session 999." }, { "@session show carol", "Nobody called carol is playing." }, { "@session show 1x", "1x is not a number from 0 to" },
  { "@session show 9999999999999999999", "is not a number from 0 to" }, { "@session show -1", "Nobody called -1 is playing." }, { "@session show #1", "Nobody called #1 is playing." },
  { "@session kick", "Usage: @session kick" }, { "@session kick nobody", "Nobody called nobody is playing." }, { "@session kick me", "~Done." }, { "@session kick bob Calm down.|@session show bob", "Done." },
  { "@session hold bob", "Usage: @session hold" }, { "@session hold bob soon", "soon is not a duration." }, { "@session hold me 5m", "~Done." }, { "@session hold bob 5m|@session show bob", "Done.|on hold now" }, { "@session release bob", "That session is not on hold." }, { "@session hold bob 5m|@session release bob|@session show bob", "Done.|~on hold now" },
  { "@session watch bob|@session show bob", "Watched by" }, { "@session watch me", "~Done." }, { "@session watch bob|@session stop|@session show bob", "~Watched by" }, { "@session stop", "~Done." }, { "@session watch carol", "Nobody called carol is playing." },
  { "@ban", "Usage: @ban add|@ban list|@ban remove" }, { "@ban add 192.0.2.1", "Usage: @ban add" }, { "@ban add 192.0.2 5m", "That is no address, and no range such as 192.0.2.0/24." }, { "@ban add 192.0.2.256 5m", "That is no address" }, { "@ban add 192.0.2.1/33 5m", "That is no address" },
  { "@ban add bob 5m", "That is no address" }, { "@ban add 127.0.0.1 5m", "Your own address is one of these." }, { "@ban add 0.0.0.0/0 5m", "Your own address is one of these." }, { "@ban add ::/0 5m", "~Nobody can connect from 127" }, { "@ban add 192.0.2.1 0d", "0d is not a duration." },
  { "@ban add 192.0.2.1 5m|yes|@ban list", "Nobody can connect from 192.0.2.1 for 5m.|0 sessions disconnected.|192.0.2.1" }, { "@ban add 192.0.2.77/24 forever Flood|yes|@ban list", "192.0.2.0/24|forever|Flood" }, { "@ban add 2001:db8::/32 1h|yes|@ban list", "2001:db8::/32" },
  { "@ban list", "~192" }, { "@ban remove 192.0.2.1", "192.0.2.1 is not banned. @ban list shows the ranges as they were given." }, { "@ban add 192.0.2.0/24 1h|yes|@ban remove 192.0.2.1", "192.0.2.1 is not banned." }, { "@ban add 192.0.2.0/24 1h|yes|@ban remove 192.0.2.0/24|@ban list", "Done.|~192.0.2.0/24  " },
  { "@ban remove x", "That is no address" }, { "@say", "Usage: @say" }, { "@say {red}Hello{/} all", "Hello all" }, { "@tell bob", "Usage: @tell" }, { "@tell nobody hi", "Nobody called nobody is playing." }, { "@tell carol hi", "Nobody called carol is playing." }, { "@tell bob hi", "Done." },
  /* The server */
  { "@status", "Running for|Connected|2, signed in 2|~saving fails" }, { "@stats", "Memory in KB|Main loop, since the start|Batches saved" }, { "@stats memory", "sessions" }, { "@stats time", "Main loop, since the start|~Memory in KB" }, { "@stats db", "Last batch|Waiting to be saved|Jobs for the database" }, { "@stats scripts", "~Usage" }, { "@stats x", "Usage: @stats [memory|time|db|scripts]" },
  { "@save", "~Usage" }, { "@backup list", "There are no backups yet." }, { "@backup now", "The backup has begun." }, { "@backup", "Usage: @backup now" }, { "@db check", "~Usage" }, { "@db", "Usage: @db check" },
  { "@config get db.save_ms", "db.save_ms|Default: " }, { "@config get db.save", "There is no such setting. @config list shows all of them." }, { "@config get net.port", "A change needs a restart." }, { "@config get", "Usage: @config get" }, { "@config list rate.", "rate.cmd_per_sec|~db.save_ms" }, { "@config list nosuch", "No setting begins with that." }, { "@config list %s", "No setting begins with that." },
  { "@config set db.save_ms", "Usage: @config set" }, { "@config set nosuch 5", "There is no such setting." }, { "@config set net.port 5", "net.port cannot change while the server runs. Change it in the configuration file, then use @restart." }, { "@config set db.save_ms x", "~Type yes" }, { "@config set db.save_ms -1", "~Type yes" }, { "@config set db.save_ms 99999999999999999999", "~Type yes" },
  { "@config set db.save_ms 2000|yes|@config get db.save_ms", " until the next reload or restart.|2000" }, { "@config set db.save_ms 2000|no|@config get db.save_ms", "Nothing was done.|~db.save_ms = 2000" }, { "@config reload", "The server was started without a configuration file." },
  { "@maintenance on|no", "From now on only admins can sign in, and nobody can make an account. Those who play go on playing.|Nothing was done." }, { "@maintenance on {bold}Later|yes|@status", "Done.|on: only admins can sign in" }, { "@maintenance off|no", "Everybody can sign in again.|Nothing was done." }, { "@maintenance on|yes|@maintenance off|yes", "Everybody can sign in again.|Done." }, { "@maintenance", "Usage: @maintenance on" },
  { "@motd show", "There is no message of the day." }, { "@motd set Hi {red}all{/}!|@motd show", "Everybody who signs in sees:|Hi all!" }, { "@motd set Hi|@motd clear|@motd show", "The message of the day is gone.|There is no message of the day." }, { "@motd set", "Usage: @motd set" }, { "@motd set One\\nTwo|@motd show", "One|Two|~One\\nTwo\n" }, { "@motd", "Usage: @motd show" },
  { "@shutdown", "Usage: @shutdown <minutes>" }, { "@shutdown now", "now is not a number from 0 to" }, { "@shutdown -1", "-1 is not a number from 0 to" }, { "@shutdown 5|no", "Nothing was done." }, { "@shutdown cancel", "~Done." }, { "@shutdown 5|yes|@status|@shutdown cancel|@status", "Countdown" }, { "@shutdown 5|yes|@restart 9|no", "This replaces the countdown that is running." }, { "@restart 100000", "100000 is not a number" },
  /* The world */
  { "@look", "floor|Alice" }, { "@look 1 2", "A place is here, or three numbers: x y z." }, { "@look here", "floor" }, { "@look here here", "That is a word too many." }, { "@look 0 0 0", "floor" }, { "@look 1 2 3 4", "Usage: @look" }, { "@look 90 90 5", "~Alice" }, { "@look x y z", "x is not a number" },
  { "@goto", "Usage: @goto" }, { "@goto nobody", "There is no character nobody." }, { "@goto carol", "~Usage" }, { "@goto 0 0 0", "Done." }, { "@goto bob", "Done." }, { "@goto 1 1", "A place is here, or three numbers: x y z." }, { "@goto 8388607 -8388608 8191|@look", "Done.|8388607 -8388608 8191" }, { "@goto -8388608 8388607 -8192|@look", "Done.|-8388608 8388607 -8192" }, { "@goto 8388608 0 0", "That is outside of the world." }, { "@goto 0 0 8192", "That is outside of the world." }, { "@goto 0 0 -8193", "That is outside of the world." }, { "@goto 0 -8388609 0", "-8388609 is not a number from" },
  { "@spawn coin 5 -8388608 -8388608 -8192|@look -8388608 -8388608 -8192|@chunk show -8388608 -8388608 -8192", "Done.|coin x5" }, { "@terrain set floor 8388607 8388607 8191|@look 8388607 8388607 8191", "Done.|floor" }, { "@goto 500 500 0|@look", "Done.|500 500 0" }, { "@goto me", "~wrong" }, { "@summon bob", "Done." }, { "@summon carol", "Carol is not in the world." }, { "@summon me", "~wrong" }, { "@summon nobody", "There is no character nobody." },
  { "@ref", "Usage: @ref show" }, { "@ref show", "Usage: @ref show" }, { "@ref show #0", "There is no reference #0." }, { "@ref show ##1", "##1 is not the number of a reference." }, { "@ref show #", "# is not the number of a reference." }, { "@ref show -1", "-1 is not the number of a reference." }, { "@ref show $c", "coin|carried by Bob" },
  { "@ref set $c x", "Usage: @ref set" }, { "@ref set $c {red} 5", "{red} = 5" }, { "@ref set $c 9lives 5", "9lives = 5" }, { "@ref set $c id 5", "Scripts could not read this key: every reference has something of that name." }, { "@ref set $c count 5", "Scripts could not read this key" },
  { "@ref set $c abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyz 5", "That is too long for a key." }, { "@ref set $c value 5|@ref show $c", "value" }, { "@ref unset $c", "Usage: @ref unset" },
  { "@ref move $c", "Usage: @ref move" }, { "@ref move $c nobody", "~Done." }, { "@ref move $c alice|@char show bob", "Done.|bag" }, { "@ref move $c 0 0 0|@ref show $c", "Done.|~carried by Bob" }, { "@ref move $T 0 0 0", "That is a part of a location. Use @terrain set or @region set." }, { "@ref move $b $b", "~Done." },
  { "@ref delete $b|no", ", with everything in it.|Nothing was done." }, { "@ref delete $T", "That is a part of a location." }, { "@ref delete $c|yes|@ref show $c", "There is no reference" }, { "@ref delete #5555555", "There is no reference #5555555." },
  { "@spawn", "Usage: @spawn" }, { "@spawn dragon", "There is no object dragon." }, { "@spawn coin 0", "0 is not a number from 1 to" }, { "@spawn coin 5|@look", "coin" }, { "@spawn coin 5 0", "A place is here, or three numbers: x y z." }, { "@spawn coin 5 0 0|@look 5 0 0", "Done.|coin" }, { "@spawn coin 5 0 0 0", "Done." }, { "@spawn coin 1000001", "1000001 is not a number from 1 to" }, { "@spawn coin 5 900 900 0|@look 900 900 0", "Done.|coin x5" },
  { "@object list", "coin|bag|purse|floor" }, { "@object list co", "coin|~purse" }, { "@object list zzz", "No object fits." }, { "@object show dragon", "There is no object dragon." }, { "@object show bag", "Object|bag|coin" }, { "@object find coin", "carried by|locations of terrain or region" }, { "@object find dragon", "There is no object dragon." },
  { "@object clear", "Usage: @object clear" }, { "@object clear dragon", "There is no object dragon." }, { "@object clear coin", "There is no coin in the locations of that chunk." }, { "@object clear coin 5", "A place is here, or three numbers: x y z." },
  { "@spawn coin 5 3 3 0|@spawn coin 2 4 4 0|@spawn coin 9 40 0 0|@object clear coin|yes|@object clear coin|@object clear coin 40 0 0|yes",
    "This is deleted, with everything in it: 7 of coin, from 0 0 0 to 31 31 0.|7 are deleted, and none is left.|There is no coin in the locations of that chunk.|This is deleted, with everything in it: 9 of coin, from 32 0 0 to 63 31 0.|9 are deleted, and none is left." },
  { "@spawn coin 5 -1 -1 -1|@object clear coin -9 -9 -1|no|@look -1 -1 -1", "from -32 -32 -1 to -1 -1 -1.|Nothing was done.|coin x5" }, { "@object clear coin 8388608 0 0", "That is outside of the world." },
  { "@object delete coin", "Its script is loaded. Remove the file, then reload it." }, { "@object delete dragon", "There is no object dragon." },
  { "@terrain set", "Usage: @terrain set" }, { "@terrain set dragon", "There is no object dragon." }, { "@terrain set floor", "~wrong" }, { "@terrain set floor 5 5 0|@goto 5 5 0", "Done." }, { "@terrain set floor 5 5", "A place is here, or three numbers: x y z." }, { "@region set floor 5 5 0", "~wrong" }, { "@region set dragon", "There is no object dragon." },
  { "@map list", "m" }, { "@map check harbor", "~Done." }, { "@map import harbor", "~Type yes" }, { "@map check ../objects/coin", "~Done." }, { "@map", "Usage: @map list" }, { "@chunk list", "~No chunk is loaded." }, { "@chunk show", "Chunk Locations with things References Characters Idle State|0 0 0 0 0 2" }, { "@spawn coin 5 1 1 0|@spawn bag 1 2 2 0|@chunk show", "0 0 0 2 2 2" }, { "@chunk show 5000 5000 0", "The chunk with that location is not loaded." }, { "@chunk show 1 2", "A place is here, or three numbers: x y z." },
  /* From the account menu, and by one whose character is somewhere else */
  { "quit|@look", "You are nowhere in the world: give a place as x y z." }, { "quit|@look 0 0 0", "Place|0 0 0|floor" }, { "quit|@goto bob", "This needs a character in the world." }, { "quit|@summon bob", "This needs a character in the world." }, { "quit|@goto", "This needs a character in the world.|~Usage" },
  { "quit|@char show me", "You are not in the world." }, { "quit|@char show alice", "Alice|It carries|coin" }, { "quit|@char move bob here", "You are nowhere in the world" }, { "quit|@spawn coin", "You are nowhere in the world" }, { "quit|@spawn coin 1 here", "You are nowhere in the world" },
  { "quit|@terrain set floor", "You are nowhere in the world" }, { "quit|@chunk show", "You are nowhere in the world" }, { "quit|@session show me", "Address|127.0.0.1" }, { "quit|@char delete alice|no", "Nothing was done." }, { "quit|@who", "Alice" }, { "quit|@help goto", "Needs a character in the world." },
  /* Reasons */
  { "@account lock bob 5m Too long for a reason, Too long for a reason, Too long for a reason, Too long for a reason, Too long for a reason, Too long for a reason, Too long for a reason,Z", "The reason is too long.|~Type yes" }, { "@ban add 192.0.2.1 5m Too long for a reason, Too long for a reason, Too long for a reason, Too long for a reason, Too long for a reason, Too long for a reason, Too long for a reason,Z", "The reason is too long.|~Type yes" }, { "@session kick bob Too long for a reason, Too long for a reason, Too long for a reason, Too long for a reason, Too long for a reason, Too long for a reason, Too long for a reason,Z", "Done." }, { "@account mute bob 5m Too long for a reason, Too long for a reason, Too long for a reason, Too long for a reason, Too long for a reason, Too long for a reason, Too long for a reason,Z|@account show bob", "muted until" },
  /* What is stored of whom */
  { "@account level bob player", "The account Bob has this level already." }, { "@account level erin admin", "The account Erin has this level already." }, { "@account show bob", "Account|Bob, player|State|good|Created (UTC)|Last seen (UTC)|Characters" }, { "@char show bob", "Last played (UTC)|It carries:" },
  { "@account lock dave 5m|yes|@char transfer carol dave", "The account Dave is locked." }, { "@account lock erin 5m|yes|@account show erin", "Done.|locked until" }, { "@account lock bob 5m|yes|@char show bob", "Done.|Bob" }, { "@account show erin|@account level erin player|yes|@account level erin player", "Erin, admin|Done.|The account Erin has this level already." },
  { "@session show bob", "~{yellow}" }, { "@session show bob", "127.0.0.1, secure|Last line|ago|Terminal|colors|Output|bytes waiting|Holds|recent" }, { "@who|@session hold bob 5m|@who", "on hold" }, { "@status", "Program|version|built|debug|Scripts|loaded, 0 errors since the start|Last backup|never" }, { "@stats scripts", "scripts, 0 errors since the start, 0 commands and tasks waiting." },
  { "@backup now|@backup now", "A backup is being made already." }, { "@backup now|@status", "being made now" },
  /* The longest name there is, and one letter more */
  { "@account create Abcdefghijklmnop|@account show Abcdefghijklmnop|@account list Abcdefghijklmnop", "shown only now|Abcdefghijklmnop, player" }, { "@account create Abcdefghijklmnopq", "needs 3 to 16 letters" }, { "@account show Abcdefghijklmnopq", "There is no account Abcdefghijklmnopq." }, { "@account rename bob Abcdefghijklmnop|yes|@account show Abcdefghijklmnop|@account mute Abcdefghijklmnop 5m|@account note Abcdefghijklmnop Long|@account note Abcdefghijklmnop", "Done.|Abcdefghijklmnop, player|Long" },
  { "@account rename bob Abcdefghijklmnop|yes|@account lock Abcdefghijklmnop 5m|yes|@account unlock Abcdefghijklmnop|yes|@account level Abcdefghijklmnop admin|yes|@account show Abcdefghijklmnop", "Abcdefghijklmnop, admin" }, { "@account rename bob Abcdefghijklmnop|yes|@account delete Abcdefghijklmnop|yes|@account show Abcdefghijklmnop", "Done.|There is no account Abcdefghijklmnop." }, { "@account rename bob Abcdefghijklmnopq", "needs 3 to 16 letters" },
  { "@char rename bob Abcdefghijklmnop|yes|@char show Abcdefghijklmnop|@tell Abcdefghijklmnop hi|@session show Abcdefghijklmnop|@goto Abcdefghijklmnop|@summon Abcdefghijklmnop", "Done.|Character|Abcdefghijklmnop|Address|~There is no|~Nobody" }, { "@char show Abcdefghijklmnopq", "There is no character Abcdefghijklmnopq." }, { "@char rename bob Abcdefghijklmnop|yes|@char transfer Abcdefghijklmnop dave|yes|@account show dave", "Done.|Abcdefghijklmnop" }, { "@char rename bob Abcdefghijklmnop|yes|@char give Abcdefghijklmnop coin 2|@char delete Abcdefghijklmnop|yes|@char show Abcdefghijklmnop", "Done.|There is no character Abcdefghijklmnop." },
  /* References and objects */
  { "@ref show $c", "Reference|coin|Copies|3|Place|carried by Bob|Its values|none|Values of the object" }, { "@ref set $c value 5|@char show bob", "coin { value = 5 }" }, { "@ref set $c value Too long for a reason, Too long for a reason, Too long for a reason, Too long for a reason, Too long for a reason, Too long for a reason, Too long for a reason,Z", "~Something" }, { "@ref set #2 x 5", "~Something" }, { "@ref show #1", "~Something" }, { "@ref move #2 0 0 0", "That holds what the scripts remember. It stays where it is." }, { "@ref delete #2", "That holds what the scripts remember. It stays where it is." },
  { "@ref show $T", "Kind|terrain without values of its own|Place|0 0 0" }, { "@ref set $T value 5|@ref show $T", "floor { value = 5 }" }, { "@look 5 5 5", "Terrain|none" }, { "@object show bag", "Object|bag, number|Copies|Owns|what it holds: 7 coin, 1 purse" }, { "@object show purse", "Values|value = 0|Owns|nothing" }, { "@object find floor", "locations of terrain or region. In the whole world: 2." },
  /* Scripts and logs */
  { "@script", "Usage: @script list" }, { "@script list", "objects/coin.lua|commands/count.lua" }, { "@script list objects/", "objects/coin.lua|~commands/count.lua" }, { "@script list zzz", "No script fits." }, { "@script check", "Usage: @script check" }, { "@script check objects/none.lua", "~Done." }, { "@script check objects/coin.lua", "~wrong" }, { "@script check all", "~wrong" },
  { "@script check ../mud.conf.lua", "~return" }, { "@script check /etc/passwd", "~root" }, { "@script reload objects/coin.lua", "~wrong" }, { "@script reload none", "~Done." }, { "@script errors", "There were no errors." }, { "@script errors none", "~Something" },
  { "@script disable none", "There is no such script. @script list shows all of them." }, { "@script disable commands/count.lua|yes|count|@script disable commands/count.lua", "Unknown command.|It is disabled already." }, { "@script disable commands/count.lua|yes|@script enable commands/count.lua|yes|count", "commands/count.lua runs again.|coins 3" }, { "@script enable commands/count.lua", "It is enabled already." },
  { "@script trace bob", "Usage: @script trace" }, { "@script trace bob 0", "0 is not a number from 1 to" }, { "@script trace bob 99999", "99999 is not a number from 1 to" }, { "@script trace bob 5", "For 5 seconds you see every activity of" }, { "@script trace nobody 5", "~For 5 seconds" },
  { "@log server", "signs in" }, { "@log server 1", "~Usage" }, { "@log server 0", "~signs in" }, { "@log script", "There are no such lines." }, { "@log server 5 zzz", "There are no such lines." }, { "@log", "Usage: @log server" }, { "@log other", "Usage: @log server" },
  { "@audit", "sign-in" }, { "@audit bob", "Bob from 127.0.0.1: new account: succeeded|~Carol" }, { "@audit nobody", "~Bob" }, { "@audit * nothing", "There are no such entries." }, { "@audit * sign-in 1d", "Alice from 127.0.0.1: sign-in: succeeded|~new account" }, { "@audit * sign-in x", "~Bob" }, { "@audit a b c d", "Usage: @audit [account] [action] [since]" },
  /* What happens elsewhere */
  { "!cut|@tell bob hi", "bob is in the world, but nobody is connected." }, { "!cut|@session show bob", "bob is in the world, but nobody is connected." }, { "!cut|@session kick bob", "bob is in the world, but nobody is connected." }, { "!cut|@char show bob", "Bob|in the world" }, { "!cut|@summon bob", "Done." }, { "!cut|@who", "~Bob" },
  { "!cut|!wait 70|@tell bob hi", "Nobody called bob is playing." }, { "!cut|!wait 70|@summon bob", "Bob is not in the world." }, { "!cut|!wait 70|@goto bob", "Bob is not in the world." }, { "!cut|@char take bob $c|yes|!wait 70|@char show bob", "Done.|It carries: #1016 bag" }, { "!cut|@char delete bob|yes|@goto bob", "There is no character bob." }, { "!cut|@account lock bob 5m|yes|@goto bob", "Done." },
  { "@session watch bob|!bob look around|@session show bob", "look around|Watched by" }, { "@session hold bob 5m|!bob count|@session show bob", "1 lines waiting" }, { "@session hold bob 1m|!wait 61|@session show bob", "~on hold now" }, { "@account mute bob 1m|!wait 61|@account show bob", "~muted until 2026-01|Done." }, { "@session watch bob|!cut|@session stop", "~Something" },
  { "@account delete bob|!cut|yes|@account show bob", "Done.|There is no account bob." }, { "@char transfer bob dave|!cut|yes", "~Something" }, { "@session kick bob|@session kick bob", "Done.|nobody is connected." }, { "@account rename bob Bobby|!cut|yes|@account show bobby", "Done.|Bobby" }, { "@char rename bob Bobby|!cut|yes|@char show bobby", "Done.|Bobby" },
  { "!wait 61|@stats time", "in the last full minute" }, { "@account lock bob 5m|!wait 200|@who", "~Done." }, { "!wait 301|@shutdown 5|yes", "The server stops in 5 minutes.|Your password: " }, { "@shutdown 5|yes|!wait 61|@status", "Countdown" }, { "@shutdown 5|yes|!wait 61|@shutdown cancel|@status", "Done.|~Countdown" },
  { "!crowd 1200|@account list crowd", "Crowdaaa|These are the first 1000 only." }, { "!crowd 30|@account list crowd", "Crowdaaa|~These are the first" }, { "!crowd 700|@account list crowdaaz", "Crowdaaz|~Crowdaaa|~These are the first" }, { "!crowd 700|@account list crowd admin", "No account fits." },
  { "!audit 700|@audit * planted", "These are the newest 500 only." }, { "!audit 700|@audit nobody planted 1d", "There are no such entries.|~newest" }, { "!audit 20|@audit planter planted 1d", "planter from 192.0.2.1: planted {red}: succeeded" }, { "!audit 20|@audit planter planted 1m", "planted" }, { "!audit 1|@audit * %", "There are no such entries." },
  /* The configuration file */
  { "!conf return {}|@config reload|yes|@config reload", "Done.|Nothing changes." }, { "!conf return { db = { save_ms = 777 } }|@config reload|yes|@config get db.save_ms", "becomes 777|Done.|db.save_ms = 777" }, { "!conf return { db = { save_ms = 777 } }|@config reload|no|@config get db.save_ms", "becomes 777|Nothing was done.|~db.save_ms = 777" },
  { "!conf return { db = { save_ms = 777 } }|@config reload|!conf return { db = { save_ms = 888 } }|yes|yes|@config get db.save_ms", "becomes 777|becomes 888|Done.|db.save_ms = 888" }, { "!conf return { db = { save_ms = 777 } }|@config reload|!conf return {|yes|@config get db.save_ms", "becomes 777|Nothing was changed.|~db.save_ms = 777" },
  { "!conf return { net = { port = 23 } }|@config reload", "net.port is another in the file, which needs a restart.|~net.port:" }, { "!conf return { db = { save_ms = -1 } }|@config reload", "Nothing was changed.|~Type yes" }, { "!conf return { nosuch = 1 }|@config reload", "Nothing was changed.|~Type yes" }, { "!conf return 5|@config reload", "Nothing was changed.|~Type yes" },
  { "!conf error('x')|@config reload", "Nothing was changed.|~Type yes" }, { "!conf repeat until false|@config reload", "Nothing was changed.|~Type yes" }, { "!conf |@config reload", "Nothing was changed.|~Type yes" }, { "!conf return string.rep('x', 1e9)|@config reload", "Nothing was changed.|~Type yes" }, { "!conf \x1bLua|@config reload", "Nothing was changed.|~Type yes" },
  /* Scripts that come and go */
  { "!gone objects/coin.lua|!gone objects/bag.lua|@script reload all|@object show coin", "The new version is running|its script is missing" }, { "!gone objects/coin.lua|!gone objects/bag.lua|@script reload all|@object delete coin", "copies. @object find shows those that are loaded." }, { "!gone objects/coin.lua|!gone objects/bag.lua|@script reload all|@spawn coin", "The script of that object is missing." },
  { "!gone objects/coin.lua|!gone objects/bag.lua|@script reload all|@char give bob coin", "The script of that object is missing." }, { "!gone objects/coin.lua|!gone objects/bag.lua|@script reload all|@terrain set coin", "The script of that object is missing." }, { "!gone objects/coin.lua|!gone objects/bag.lua|@script reload all|@ref show $c", "(script missing)" }, { "!gone objects/coin.lua|!gone objects/bag.lua|@script reload all|@ref move $c alice|@char show alice", "Done.|coin" },
  { "!gone objects/coin.lua|!gone objects/bag.lua|@script reload all|@ref delete $c|yes|@ref show $c", "Done.|There is no reference" }, { "!gone objects/coin.lua|@char give bob coin", "Done." }, { "!gone objects/bag.lua|@script reload all|@ref show $b", "(script missing)|It holds|coin" }, { "!gone objects/bag.lua|@script reload all|@ref delete $b|yes|@ref show $b", "Done.|There is no reference" },
  { "!file objects/key.lua=object { id = 'key' }|@script reload all|@spawn key 2|!gone objects/key.lua|@script reload all|@object delete key|@object find key", "There are still 2 copies. @object find shows those that are loaded.|Loaded: 2 copies" },
  { "!file objects/key.lua=object { id = 'key' }|@script reload all|!gone objects/key.lua|@script reload all|@object delete key|yes|@object show key", "The server forgets the object key and its number.|Done.|There is no object key." },
  { "!file objects/key.lua=object { id = 'key' }|@script reload all|!gone objects/key.lua|@script reload all|@object delete key|no|@object show key", "Nothing was done.|its script is missing" }, { "!file objects/key.lua=object {|@script check all|@script check objects/key.lua", "It has problems:|objects/key.lua" }, { "!file objects/key.lua=object {|@script reload all|@object show key", "Nothing was changed. The old version goes on running.|There is no object key." },
  { "!file objects/key.lua=object { id = 'coin' }|@script check all", "It has problems:" }, { "!file objects/key.lua=object { id = 'key', max_copies = 2 }|@script reload all|@spawn key 3|@object show key", "~Done.|of at most 2" }, { "!file objects/key.lua=object { id = 'key' }|@script check all|@object show key", "No problems|There is no object key." },
  { "!file commands/oops.lua=command {} function cmd_oops(pc) error('far') end|@script reload all|!bob oops|@script errors", "The new version is running|commands/oops.lua|far" }, { "!file commands/oops.lua=command {} function cmd_oops(pc) error('far') end|@script reload all|!bob oops|@stats scripts", "1 errors since the start" },
  { "!file maps/m.lua=return 5|@map list|@map check m|@map import m", "~Type yes" }, { "!gone chargen.lua|@script reload all|quit|2", "The new version is running|No new characters can be made at the moment." }, { "!gone commands/count.lua|@script reload all|count", "The new version is running|Unknown command." }, { "!gone commands/count.lua|count", "coins 3" }
};

/* $P is everybody's password. */
static const talk visits[] = {
  /* The name */
  { "", "Account name, or new: |~letters" }, { "   ", "Account name, or new: |~letters" }, { "x", "The name of an account has 3 to 16 letters and nothing else. Type new if you have no account yet." }, { "abcdefghijklmnopq", "3 to 16 letters" }, { "bob1", "3 to 16 letters" }, { "bob smith", "3 to 16 letters" }, { "b\xc3\xb6""b", "Only the letters A to Z" },
  { "all", "3 to 16 letters" }, { "HERE", "3 to 16 letters" }, { "none", "3 to 16 letters" }, { "quit", "Password: |~Goodbye" }, { "@who", "3 to 16 letters|~Alice" }, { "@help", "3 to 16 letters|~@status" }, { "bob|", "That name and that password do not belong together." }, { "  BOB  |$P", "Welcome back, Bob. You were last here on|~BOB" }, { "nobody|$P", "That name and that password do not belong together.|~nobody" },
  { "bob|bob", "That name and that password do not belong together." }, { "bob|$P ", "That name and that password do not belong together." }, { "bob| $P", "That name and that password do not belong together." }, { "bob|x|bob|$P", "do not belong together.|Welcome back, Bob." }, { "$P", "3 to 16 letters|~$P" }, { "bob|@help", "do not belong together.|~@status" },
  /* Too many wrong passwords */
  { "bob|x|bob|x|bob|x|bob|x|bob|x|bob|$P", "There were too many failed sign-ins. Please try again in a minute.|~Welcome back" }, { "bob|x|bob|x|bob|x|bob|x|bob|$P", "Welcome back, Bob." }, { "bob|x|bob|x|bob|x|bob|x|bob|x|!wait 61|nobody|x", "do not belong together.|~too many" },
  { "nobody|x|nobody|x|nobody|x|nobody|x|nobody|x|nobody|x", "There were too many failed sign-ins.|~unknown" }, { "bob|x|dave|x|erin|x|carol|x|bob|x|bob|$P", "There were too many failed sign-ins." }, { "bob|x|dave|x|erin|x|carol|x|bob|$P", "Welcome back, Bob." },
  /* The time to sign in, and being idle */
  { "!wait 301|", "The time to sign in is over. Please connect again." }, { "bob|!wait 301|$P", "The time to sign in is over.|~Welcome back" }, { "new|!wait 301|Fred", "The time to sign in is over.|~New password" }, { "new|Fred|!wait 301|$P", "The time to sign in is over." }, { "|!wait 200||!wait 101|", "The time to sign in is over." }, { "|!wait 50|bob|$P|!wait 400|count", "Welcome back, Bob.|coins 3|~is over" },
  /* Accounts that may not sign in */
  { "!staff @account lock carol 5m Be {red}patient{/}|!staff yes|carol|$P", "This account is locked until|Reason: Be {red}patient{/}|~Welcome" }, { "!staff @account lock carol forever|!staff yes|carol|$P", "This account is locked.|~until|~Reason" }, { "!staff @account lock carol 5m|!staff yes|carol|x", "do not belong together.|~locked" }, { "!staff @account lock carol 1m|!staff yes|!wait 30|carol|!wait 9|$P", "This account is locked until" },
  { "!staff @maintenance on Back at eight.|!staff yes|carol|$P", "Only the staff can sign in at the moment. Please try again later.|Back at eight.|~Welcome back" }, { "!staff @maintenance on Fishing.|!staff yes|!staff @maintenance on|!staff yes|carol|$P", "Only the staff can sign in at the moment.|~ishing." }, { "!staff @maintenance on|!staff yes|erin|$P", "Welcome back, Erin.|~Only the staff" }, { "!staff @maintenance on|!staff yes|new", "No new accounts can be made at the moment. Please try again later.|~Name for your account" },
  { "new|Fred|!staff @maintenance on|!staff yes|$P|$P", "No new accounts can be made at the moment.|~Your account is ready" }, { "!staff @maintenance on|!staff yes|!staff @maintenance off|!staff yes|carol|$P", "Welcome back, Carol." }, { "!staff @motd set {red}Fish{/} today!|carol|$P", "Welcome back, Carol.|Fish today!" }, { "!staff @motd set Fish today!|new|Fred|$P|$P", "Your account is ready.|Fish today!" },
  /* One-time passwords */
  { "!staff @account password carol|!staff yes|carol|$P", "do not belong together." }, { "!once carol|carol|$P", "Your password was for one use only. Please choose a new one.|New password: |~Play" }, { "!once carol|carol|$P||", "New password: |That password is too short. It needs at least 12 characters.|~Play" }, { "!once carol|carol|$P|$P|$P", "That is the password you have now. Please choose another.|~Play" },
  { "!once carol|carol|$P|a whole new secret|a whole new secret", "Your password is changed.|Play Carol" }, { "!once carol|carol|$P|a whole new secret|a whole new secrex", "Those were not the same.|~Play" }, { "!once carol|carol|$P|a whole new secret|a whole new secret|5|carol|$P", "Your password is changed.|do not belong together." }, { "!once erin|erin|$P|@who", "~Alice" },
  /* New accounts */
  { "new|", "Name for your account (your characters get their own names later): |Account name, or new: " }, { "NEW", "Name for your account" }, { "new|x", "The name of an account needs 3 to 16 letters and nothing else, and a few words cannot be used." }, { "new|new", "a few words cannot be used" }, { "new|ALL", "a few words cannot be used" }, { "new|here", "a few words cannot be used" }, { "new|none", "a few words cannot be used" },
  { "new|bob", "That name is taken." }, { "new|BOB", "That name is taken." }, { "new|Fred|", "Account name, or new: |~ready" }, { "new|Fred|short", "That password is too short. It needs at least 12 characters." }, { "new|Fred|$P|", "Those were not the same." }, { "new|Fred|$P|$P ", "Those were not the same.|~ready" }, { "new|Fred|fredfredfred|fredfredfred", "~ready" }, { "new|Fred|aaaaaaaaaaaaaaaaaa", "~again" },
  { "new|fRED|$P|$P", "Your account is ready. Welcome, Fred.|Make a new character|Sign out|Choose 1-4: |~Play|~Administration" }, { "new|Fred|short|$P|$P", "That password is too short. It needs at least 12 characters.|Your account is ready." }, { "new|Fred|$P|x|$P|$P", "Those were not the same.|Your account is ready." }, { "new|Fred|$P|$P|4|Fred|$P", "You are signed out.|Welcome back, Fred.|Choose 1-4: " },
  { "new|Fred|!staff @account create Fred|$P|$P", "Somebody else has just taken that name.|~ready" }, { "!limit rate.signups_per_ip_hour 6|new|Fred|$P|$P|4|new", "Your account is ready.|There were many new accounts from your address. Please try again in an hour." }, { "!limit rate.signups_per_ip_hour 6|new|Fred|$P|$P|4|!wait 3601|", "The time to sign in is over." },
  { "new|Abcdefghijklmnop|$P|$P|1|Abcdefghijklmnop|quit|3|Abcdefghijklmnop|yes|4|Abcdefghijklmnop|$P", "Welcome, Abcdefghijklmnop.|Play Abcdefghijklmnop|Abcdefghijklmnop is gone.|You are signed out.|Welcome back, Abcdefghijklmnop." }, { "new|Abcdefghijklmnopq", "3 to 16 letters" }, { "Abcdefghijklmnopq", "3 to 16 letters" }, { "Abcdefghijklmnop|$P", "do not belong together." }, { "new|Abcdefghijklmnop|$P|$P|1|Abcdefghijklmnopq|Abcdefghijklmnop", "Your name? |> |~Abcdefghijklmnopq" },
  /* The menu */
  { "carol|$P", "1 Play Carol last played|2 Make a new character|3 Delete a character|4 Change your password|5 Sign out|Choose 1-5: |~Administration" }, { "erin|$P", "1 Make a new character|5 Administration|Choose 1-5: " }, { "carol|$P|0", "Please type one of the numbers above, or the name of a character." }, { "carol|$P|6", "Please type one of the numbers" }, { "carol|$P|-1", "Please type one of the numbers" }, { "carol|$P|00001", "Please type one of the numbers" },
  { "carol|$P|99999999999999999999", "Please type one of the numbers" }, { "carol|$P|1x", "Please type one of the numbers" }, { "carol|$P|bob", "Please type one of the numbers" }, { "carol|$P|", "Choose 1-5: |~Please type" }, { "carol|$P|quit", "You are signed out.|Account name, or new: " }, { "carol|$P|5|@who", "You are signed out.|~Alice" }, { "carol|$P|@who", "Unknown command.|~Alice" }, { "carol|$P|@", "Unknown command." },
  { "carol|$P|carol", "> |~Please type" }, { "carol|$P| CAROL ", "> |~Please type" }, { "carol|$P|1|quit", "Play Carol" }, { "carol|$P|2", "Your name? " }, { "carol|$P|2|x", "~> " }, { "carol|$P|2|bob", "taken|Your name? " }, { "carol|$P|2|carol", "taken" }, { "carol|$P|2|Fred", "> " }, { "carol|$P|2|Fred|quit", "Play Carol|Play Fred|Choose 1-6: " },
  { "!limit account.characters_max 1|carol|$P|2", "You have as many characters as an account may have.|~Your name" }, { "dave|$P|2", "You have no character." }, { "erin|$P|5", "@status" }, { "erin|$P|@who", "Alice|Bob|Erin" }, { "bob|$P", "Welcome back, Bob.|> |~Choose" }, { "bob|$P|quit", "Welcome back, Bob.|Play Bob" },
  /* Deleting a character */
  { "carol|$P|3|", "Which one? Type the whole name, or just press Enter to keep them all: |Play Carol|~Nothing was deleted" }, { "carol|$P|3|bob", "You have no character of that name.|Play Carol" }, { "carol|$P|3|1", "You have no character of that name." }, { "carol|$P|3|car", "You have no character of that name." }, { "carol|$P|3|carol|", "Carol and everything they carry will be gone for good. Type yes to go on: |Nothing was deleted.|Play Carol" },
  { "carol|$P|3|carol|no", "Nothing was deleted." }, { "carol|$P|3|carol|y", "Nothing was deleted." }, { "carol|$P|3|carol|carol", "Nothing was deleted." }, { "carol|$P|3|CAROL|YES", "Carol is gone.|Choose 1-4: |~Nothing was deleted" }, { "carol|$P|3|carol|yes|1|Carol", "Carol is gone.|Your name? |> " }, { "carol|$P|3|carol|!staff @char transfer carol dave|!staff yes|yes", "~Carol is gone." }, { "carol|$P|3|carol|!staff @char delete carol|!staff yes|yes", "~Carol is gone.|Choose 1-4: " },
  /* Another password */
  { "carol|$P|4|", "Your password now: |Choose 1-5: |~New password" }, { "carol|$P|4|x", "That is not your password.|~New password" }, { "carol|$P|4|$P|", "New password: |Choose 1-5: |~changed" }, { "carol|$P|4|$P|$P|$P", "That is the password you have now. Please choose another." }, { "carol|$P|4|$P|short", "That password is too short. It needs at least 12 characters.|New password: " }, { "carol|$P|4|$P|a whole new secret|another secret", "Those were not the same.|~changed" },
  { "carol|$P|4|$P|a whole new secret|a whole new secret", "A password has 12 to 128 characters. A few words that do not belong together are easy to remember and hard to guess.|Your password is changed.|Choose 1-5: " }, { "carol|$P|4|$P|a whole new secret|a whole new secret|5|carol|a whole new secret", "Your password is changed.|You were last here on" }, { "carol|$P|4|x|4|x|4|x|4|x|4|x|4|$P", "There were too many failed sign-ins.|~New password" },
  /* What the staff does meanwhile */
  { "carol|$P|1|!staff @session kick carol Go {red}away{/}.|", "The staff has disconnected you. Reason: Go {red}away{/}." }, { "carol|$P|1|!staff @session kick carol|", "The staff has disconnected you.|~Reason" }, { "carol|$P|1|!staff @account mute carol 5m Shouting|", "The staff has muted you until|. Reason: Shouting" }, { "carol|$P|1|!staff @account mute carol 5m|!staff @account unmute carol|", "The staff has muted you until|~Reason" },
  { "carol|$P|1|!staff @say The tide {blue}comes{/}.|", "The tide comes." }, { "carol|$P|1|!staff @tell carol Come here.|", "Come here." }, { "carol|$P|1|!staff @char rename carol Carla|!staff yes|", "The staff has renamed you. You are Carla now." }, { "carol|$P|1|!staff @char transfer carol dave|!staff yes||", "The staff has given this character to another account.|Choose 1-4: |~coins" },
  { "carol|$P|1|!staff @session hold carol 5m|!staff @session release carol|count", "The staff asks you to wait. What you type now has to wait, too.|coins 3" }, { "carol|$P|1|!staff @shutdown 5 New hardware|!staff yes|", "5 minutes|New hardware" }, { "carol|$P|1|!staff @ban add 127.0.0.1 5m|count", "coins" }, { "carol|$P|1|!staff @char give carol coin 5|count", "coins 8" },
  { "carol|$P|!staff @account lock carol 5m Rude|!staff yes|1", "~coins" }, { "carol|$P|!staff @account delete carol|!staff yes|1", "~coins" }, { "carol|$P|!staff @char delete carol|!staff yes|1", "Choose 1-4: |~coins" }, { "carol|$P|!staff @char rename carol Carla|!staff yes||carla", "Play Carla|> " }, { "carol|$P|!staff @account rename carol Carla|!staff yes|", "Carla" }, { "carol|$P|!staff @account level carol admin|!staff yes||@who", "Choose 1-6: |Alice" },
  { "erin|$P|@who|!staff @account level erin player|!staff yes|@who", "Alice|Unknown command." }, { "erin|$P|@shutdown 5|!staff @account level erin player|!staff yes|yes", "Type yes to do it: |Unknown command." }, { "carol|$P|1|!staff @account lock carol 5m Rude|!staff yes|quit", "~Play Carol last played 2026-12-25 2 Make a new character 3 Delete a character 4 Change your password 5 Sign out Choose 1-5: Play" },
  { "erin|$P|!wait 301|@shutdown 5|yes|x", "Your password: |That is not your password.|~The server stops in 5 minutes. Done" }, { "erin|$P|!wait 301|@shutdown 5|yes|", "Your password: |~That is not" }, { "erin|$P|!wait 301|@shutdown 5|yes|$P|@status", "Your password: |Countdown" }, { "erin|$P|!wait 301|@shutdown 5|yes|$P|@shutdown cancel|@restart 5|yes|@status", "Your password: |Countdown" }
};

/* $c and $b are the coins and the bag of Bob, $C the coins of Alice, and $T is where she stands. */
static uint64_t meant(game *g, char what)
{
  const pc *p = player(g, what == 'C' || what == 'T' ? "alice" : "bob");
  const ref *r;
  if (what == 'T') return location_id(ID_TERRAIN, &p->at);
  for (r = p->body->first; r; r = r->next) if (strcmp(r->obj->name->data, what == 'b' ? "bag" : "coin") == 0) return r->by_id.id;
  CHECK(0);
  return 0;
}

static const char KINDS[] = "cbCT";

/* Until the server waits for the next line. */
static void type_line(game *g, client *a, buffer *all, const char *line, size_t n, const uint64_t ids[4])
{
  static const char *const ends[] = { "> ", "Type yes to do it: ", "Your password: ", "Choose 1-4: ", "Choose 1-5: ", "Choose 1-6: ", "Choose 1-7: ", "or new: ", "later): ", "Password: ", "New password: ",
                                      "The same password again: ", "Your password now: ", "keep them all: ", "to go on: ", "Your name? " };
  size_t k, i;
  int turn;
  char text[400];
  for (i = k = 0; i < n; i++) {
    if (line[i] == '$' && line[i + 1] == 'P') { k += (size_t)sprintf(text + k, "%s", PASS); i++; continue; }
    if (line[i] == '$' && strchr(KINDS, line[i + 1])) { k += (size_t)sprintf(text + k, "#%lu", UL(ids[strchr(KINDS, line[++i]) - KINDS])); continue; }
    text[k++] = line[i];
  }
  settle_log(g);                                           /* nobody types a password faster than that */
  client_read(a);
  buf_add(all, a->in.data, a->in.len);
  buf_clear(&a->in);
  client_send(a, text, k);
  SEND(a, "\r\n");
  for (turn = 0; turn < 3000; turn++) {
    server_round(g->v, 2);
    client_read(a);
    for (i = 0; i < ARRAY_LEN(ends); i++) if (a->in.len >= strlen(ends[i]) && memcmp(a->in.data + a->in.len - strlen(ends[i]), ends[i], strlen(ends[i])) == 0) break;
    if (a->eof || i < ARRAY_LEN(ends)) break;
    if (client_saw(a, "q to stop")) { SEND(a, "\r\n"); buf_add(all, a->in.data, a->in.len); buf_clear(&a->in); }
  }
  buf_add(all, a->in.data, a->in.len);
  buf_add_c(all, '\n');
  buf_clear(&a->in);
  if (turn == 3000) { fprintf(stderr, "  no end after %.*s: %.*s\n", (int)n, line, (int)all->len, all->data); CHECK(0); }
}

static const char *after(const char *step, const char *word)
{
  size_t n = strlen(word);
  return strncmp(step, word, n) == 0 ? step + n : NULL;
}

/* Bob's line is cut, time goes by, files change, and many others are there. */
static void happens(game *g, client *a, client *b, const char *step)
{
  const char *v;
  char text[600];
  if (strcmp(step, "!cut") == 0) { hang_up(g, b); return; }
  if ((v = after(step, "!staff ")) != NULL) { buffer said; buf_init(&said, MEM_GENERAL, 0); type_line(g, a, &said, v, strlen(v), NULL); buf_free(&said); return; }
  if ((v = after(step, "!once ")) != NULL) { (void)sprintf(text, "UPDATE accounts SET must_change = 1 WHERE name = '%s' COLLATE NOCASE", v); (void)ask_db(g, text); return; }
  if ((v = after(step, "!limit ")) != NULL) {
    const char *value = strchr(v, ' ');
    server_admin(g->v)->cfg->v[config_find(v, (size_t)(value - v))] = atoi(value);
    return;
  }
  if ((v = after(step, "!wait ")) != NULL) { seconds(g, (unsigned)atoi(v)); return; }
  if ((v = after(step, "!bob ")) != NULL) {
    int turn;
    client_read(b);
    buf_clear(&b->in);
    client_send(b, v, strlen(v));
    SEND(b, "\r\n");
    SETTLE(b);
    for (turn = 0; turn < 300 && !client_saw(b, "> "); turn++) { server_round(g->v, 1); client_read(b); }      /* none while Bob is held */
    rounds(g, 20);                                         /* whoever watches Bob has it as well */
    return;
  }
  if ((v = after(step, "!gone ")) != NULL) { (void)sprintf(text, "content/%s", v); CHECK_OK(file_remove(test_path(text))); return; }
  if ((v = after(step, "!file ")) != NULL) { strcpy(text, v); *strchr(text, '=') = 0; write_file(g, text, strchr(v, '=') + 1); return; }
  if ((v = after(step, "!conf ")) != NULL) {
    (void)sprintf(text, "%.500s/mud.conf.lua", g->cfg.base_dir);
    CHECK_OK(file_write_all(text, v, strlen(v)));
    strcpy(server_admin(g->v)->cfg->path, text);
    return;
  }
  if ((v = after(step, "!crowd ")) != NULL) {
    (void)sprintf(text, "WITH RECURSIVE n(i) AS (SELECT 0 UNION ALL SELECT i + 1 FROM n WHERE i + 1 < %d) INSERT INTO accounts(name, pass_hash, created_at) "
                        "SELECT 'Crowd' || char(97 + i / 676, 97 + i / 26 %% 26, 97 + i %% 26), (SELECT pass_hash FROM accounts LIMIT 1), 5 FROM n", atoi(v));
    (void)ask_db(g, text);
    return;
  }
  v = after(step, "!audit ");
  CHECK(v != NULL);
  (void)sprintf(text, "WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < %d) INSERT INTO audit(at, account, address, action, target, outcome) "
                      "SELECT unixepoch(), 'planter', '192.0.2.1', 'planted', '{red}', 'succeeded' FROM n", v ? atoi(v) : 0);
  (void)ask_db(g, text);
}

/* What was seen, against what must and must not be. */
static void compare(const talk *t, buffer *all)
{
  const char *p;
  size_t i, k;
  for (i = k = 0; i < all->len; i++) {                     /* where a line ends is nothing to compare */
    char c = all->data[i] == '\n' || all->data[i] == '\r' ? ' ' : all->data[i];
    if (c != ' ' || k == 0 || all->data[k - 1] != ' ') all->data[k++] = c;
  }
  buf_truncate(all, k);
  buf_add_c(all, 0);
  CHECK_OK(buf_err(all));
  for (p = t->want;; p++) {
    char want[300];
    size_t n = strcspn(p, "|");
    int never = *p == '~';
    CHECK(n < sizeof want);
    (void)sprintf(want, "%.*s", (int)n - never, p + never);
    if ((strstr(all->data, want) != NULL) == never) { fprintf(stderr, "  %s\n%s\n  %s: %s\n", t->lines, all->data, never ? "it should not say" : "missing", want); CHECK(0); }
    p += n;
    if (!*p) break;
  }
  CHECK(!strstr(all->data, "(null)") && !strstr(all->data, "Something went wrong"));
}

static void talks(const talk *t, int visitor)
{
  const char *p;
  game g;
  client a, b, x, *who = visitor ? &x : &a;
  buffer all;
  uint64_t ids[4];
  size_t i;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  plays(&g, &x, "carol");
  expect(&g, &x, "quit", "Choose 1-");
  hang_up(&g, &x);
  sign_up(&g, &x, "dave");
  hang_up(&g, &x);
  sign_up(&g, &x, "erin");
  hang_up(&g, &x);
  make_admin(&g, "erin");
  boss_plays(&g, &a, "alice");
  plays(&g, &b, "bob");
  a.plain = 1;
  for (i = 0; i < 4; i++) ids[i] = meant(&g, KINDS[i]);
  if (visitor) arrive(&g, &x);
  client_read(who);
  buf_clear(&who->in);
  buf_init(&all, MEM_GENERAL, 0);
  for (p = t->lines;; p++) {
    char step[500];
    size_t n = strcspn(p, "|");
    CHECK(n < sizeof step);
    memcpy(step, p, n);
    step[n] = 0;
    if (*p == '!') happens(&g, &a, &b, step); else type_line(&g, who, &all, p, n, ids);
    p += n;
    if (!*p) break;
  }
  compare(t, &all);
  buf_free(&all);
  client_close(&a);
  if (visitor) client_close(&x);
  if (!strstr(t->lines, "!cut")) client_close(&b);
  game_close(&g);
}

static void t_staff(void) { talks(&orders[test_row()], 0); }
static void t_visits(void) { talks(&visits[test_row()], 1); }

const test_case suite_talk[] = {
  { "staff", t_staff, T_ROWS(ARRAY_LEN(orders)) },
  { "visits", t_visits, T_ROWS(ARRAY_LEN(visits)) },
  { NULL, NULL, 0 }
};
