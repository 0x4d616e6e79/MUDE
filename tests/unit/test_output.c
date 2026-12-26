/* SPDX-License-Identifier: GPL-2.0-only */
#include "test.h"

#include "output.h"
#include "textfmt.h"
#include "widgets.h"
#include "utf8.h"

static term_caps caps(int32_t colors, int utf8)
{
  term_caps c;
  caps_default(&c);
  c.colors = colors;
  c.utf8 = (uint8_t)utf8;
  return c;
}

static void expect_render(int32_t colors, int utf8, const char *in, const char *want)
{
  buffer b;
  term_caps c = caps(colors, utf8);
  buf_init(&b, MEM_GENERAL, 0);
  out_render(&b, &c, in, strlen(in));
  buf_add_c(&b, 0);
  if (strcmp(b.data, want) != 0) {
    size_t i;
    fprintf(stderr, "  in:   %s\n  got:  ", in);
    for (i = 0; i + 1 < b.len; i++) fprintf(stderr, b.data[i] < 32 ? "\\%o" : "%c", b.data[i]);
    fprintf(stderr, "\n");
  }
  CHECK(strcmp(b.data, want) == 0);
  buf_free(&b);
}

static void t_render(void)
{
  expect_render(0, 0, "{red}hi{reset} {{x}", "hi {x}");
  expect_render(16, 0, "{red}hi{/} yo", "\x1b[0;31mhi\x1b[0m yo");
  expect_render(16, 0, "{bright_green bold}a", "\x1b[0;1;92ma\x1b[0m");
  expect_render(16, 0, "{bold}{red}a{/}b{/}c", "\x1b[0;1;31ma\x1b[0;1mb\x1b[0mc");
  expect_render(16777216, 0, "{#ff8800 on_#000}a", "\x1b[0;38;2;255;136;0;48;2;0;0;0ma\x1b[0m");
  expect_render(256, 0, "{#ff0000}a{208}b", "\x1b[0;38;5;196ma\x1b[0;38;5;208mb\x1b[0m");
  expect_render(16, 0, "{#ff5555}a", "\x1b[0;91ma\x1b[0m");
  expect_render(16, 0, "{red}{blue}{/}{/}plain", "plain");
  expect_render(16, 0, "{nonsense} {} { {red", "{nonsense} {} { {red");
  expect_render(16, 0, "{/}{/}{/}a{reset}{/}", "a");
  expect_render(0, 0, "a\nb", "a\r\nb");
  expect_render(16, 0, "{on_red}a\nb", "\x1b[0;41ma\x1b[0m\r\n\x1b[0;41mb\x1b[0m");
  expect_render(16, 0, "a\x1b[2Jb\x07\x08\x7f\r", "a [2Jb    ");      /* nothing gets through */
  expect_render(0, 1, "\xc2\x9b" "31m", " 31m");                       /* nor the 8-bit form */
  expect_render(0, 1, "caf\xc3\xa9 \xe2\x94\x80", "caf\xc3\xa9 \xe2\x94\x80");
  expect_render(0, 0, "caf\xc3\xa9 \xe2\x94\x80\xe2\x94\x82\xe4\xb8\xad", "cafe -|??");
  expect_render(0, 1, "\xff\xfe\xfb", "\xef\xbf\xbd\xef\xbf\xbd\xef\xbf\xbd");
  expect_render(0, 0, "\xff", "?");
}

/* What a terminal that knows only ASCII shows: something as wide. */
static const char *const plain[][2] = {
  { "\342\224\200", "-" },
  { "\342\224\201", "-" },
  { "\342\225\220", "-" },
  { "\342\224\204", "-" },
  { "\342\224\205", "-" },
  { "\342\224\202", "|" },
  { "\342\224\203", "|" },
  { "\342\225\221", "|" },
  { "\342\224\206", "|" },
  { "\342\224\207", "|" },
  { "\342\225\261", "/" },
  { "\342\225\262", "\\" },
  { "\342\224\214", "+" },
  { "\342\224\220", "+" },
  { "\342\224\224", "+" },
  { "\342\224\230", "+" },
  { "\342\224\234", "+" },
  { "\342\224\244", "+" },
  { "\342\224\254", "+" },
  { "\342\224\264", "+" },
  { "\342\224\274", "+" },
  { "\342\225\224", "+" },
  { "\342\225\254", "+" },
  { "\342\225\255", "+" },
  { "\342\225\277", "+" },
  { "\342\226\201", "_" },
  { "\342\226\217", "#" },
  { "\342\226\200", "#" },
  { "\342\226\210", "#" },
  { "\342\226\220", "#" },
  { "\342\226\223", "#" },
  { "\342\226\221", "." },
  { "\342\226\222", ":" },
  { "\302\240", " " },
  { "\342\200\230", "'" },
  { "\342\200\231", "'" },
  { "\342\200\262", "'" },
  { "\342\200\234", "\"" },
  { "\342\200\235", "\"" },
  { "\342\200\263", "\"" },
  { "\342\200\220", "-" },
  { "\342\200\221", "-" },
  { "\342\200\222", "-" },
  { "\342\200\223", "-" },
  { "\342\200\224", "-" },
  { "\342\210\222", "-" },
  { "\342\200\246", "." },
  { "\342\200\242", "*" },
  { "\342\227\217", "*" },
  { "\342\230\205", "*" },
  { "\342\230\206", "." },
  { "\303\227", "x" },
  { "\342\206\220", "<" },
  { "\342\206\222", ">" },
  { "\342\206\221", "^" },
  { "\342\206\223", "v" },
  { "\303\240", "a" },
  { "\303\245", "a" },
  { "\303\250", "e" },
  { "\303\253", "e" },
  { "\303\254", "i" },
  { "\303\257", "i" },
  { "\303\262", "o" },
  { "\303\266", "o" },
  { "\303\270", "o" },
  { "\303\271", "u" },
  { "\303\274", "u" },
  { "\303\261", "n" },
  { "\303\247", "c" },
  { "\303\211", "E" },
  { "\342\223\277", "?" },
  { "\342\226\224", "?" },
  { "\342\226\225", "?" },
  { "\342\200\225", "?" },
  { "\344\270\255", "??" },
  { "\360\237\230\200", "??" },
  { "\314\201", "" },
  { "\342\200\215", "" },
  { "\357\277\277", "?" },
  { "\177", " " },
  { "\302\233", " " },
  { "\302\255", "?" },
  { "\303\200", "A" },
  { "\303\201", "A" },
  { "\303\202", "A" },
  { "\303\203", "A" },
  { "\303\204", "A" },
  { "\303\205", "A" },
  { "\303\206", "A" },
  { "\303\207", "C" },
  { "\303\210", "E" },
  { "\303\211", "E" },
  { "\303\212", "E" },
  { "\303\213", "E" },
  { "\303\214", "I" },
  { "\303\215", "I" },
  { "\303\216", "I" },
  { "\303\217", "I" },
  { "\303\220", "D" },
  { "\303\221", "N" },
  { "\303\222", "O" },
  { "\303\223", "O" },
  { "\303\224", "O" },
  { "\303\225", "O" },
  { "\303\226", "O" },
  { "\303\227", "x" },
  { "\303\230", "O" },
  { "\303\231", "U" },
  { "\303\232", "U" },
  { "\303\233", "U" },
  { "\303\234", "U" },
  { "\303\235", "Y" },
  { "\303\236", "T" },
  { "\303\237", "s" },
  { "\303\240", "a" },
  { "\303\241", "a" },
  { "\303\242", "a" },
  { "\303\243", "a" },
  { "\303\244", "a" },
  { "\303\245", "a" },
  { "\303\246", "a" },
  { "\303\247", "c" },
  { "\303\250", "e" },
  { "\303\251", "e" },
  { "\303\252", "e" },
  { "\303\253", "e" },
  { "\303\254", "i" },
  { "\303\255", "i" },
  { "\303\256", "i" },
  { "\303\257", "i" },
  { "\303\260", "d" },
  { "\303\261", "n" },
  { "\303\262", "o" },
  { "\303\263", "o" },
  { "\303\264", "o" },
  { "\303\265", "o" },
  { "\303\266", "o" },
  { "\303\267", "/" },
  { "\303\270", "o" },
  { "\303\271", "u" },
  { "\303\272", "u" },
  { "\303\273", "u" },
  { "\303\274", "u" },
  { "\303\275", "y" },
  { "\303\276", "t" },
  { "\303\277", "y" }
};

static void t_plain(void)
{
  const char *const *r = plain[test_row()];
  char in[40], want[40];
  uint32_t cp;
  (void)utf8_next(r[0], strlen(r[0]), &cp, NULL);
  (void)sprintf(in, "[%s]", r[0]);
  (void)sprintf(want, "[%s]", r[1]);
  expect_render(0, 0, in, want);
  if (cp >= 0xa0) { (void)sprintf(want, "[%s]", r[0]); expect_render(0, 1, in, want); }       /* and one that knows more shows it */
}

static void t_deep_styles(void)
{
  buffer in, out;
  term_caps c = caps(256, 1);
  int i;
  buf_init(&in, MEM_GENERAL, 0);
  buf_init(&out, MEM_GENERAL, 0);
  for (i = 0; i < 10000; i++) buf_add_z(&in, "{red}{bold}");
  buf_add_c(&in, 'x');
  for (i = 0; i < 30000; i++) buf_add_z(&in, "{/}");
  buf_add_c(&in, 'y');
  out_render(&out, &c, in.data, in.len);
  CHECK(out.data[out.len - 1] == 'y' && out.len < 60);
  buf_free(&in);
  buf_free(&out);
}

typedef void (*make_fn)(buffer *out, const char *in, size_t n);

static void expect(const char *what, buffer *b, const char *want)
{
  buffer plain;
  buf_init(&plain, MEM_GENERAL, 0);
  text_strip(&plain, b->data, b->len);
  buf_add_c(&plain, 0);
  if (strcmp(plain.data, want) != 0) fprintf(stderr, "  %s\n  want:\n%s\n  got:\n%s\n", what, want, plain.data);
  CHECK(strcmp(plain.data, want) == 0);
  buf_free(&plain);
  buf_clear(b);
}

#define S(z) (z), strlen(z)

static cell cl(const char *z) { cell c; c.p = z; c.n = strlen(z); return c; }

static void t_wrap(void)
{
  buffer b;
  buf_init(&b, MEM_GENERAL, 0);
  text_wrap(&b, S("the quick brown fox"), 10, 0);
  expect("wrap", &b, "the quick\nbrown fox");
  text_wrap(&b, S("the {red}quick{/} brown fox"), 10, 2);
  CHECK_MEM(b.data, b.len, "the {red}quick{/}\n  brown\n  fox");
  buf_clear(&b);
  text_wrap(&b, S("abcdefghij klm"), 4, 0);
  expect("long word", &b, "abcd\nefgh\nij\nklm");
  text_wrap(&b, S("  keep  inner  \n\nx "), 20, 0);
  expect("spaces", &b, "  keep  inner\n\nx");
  text_wrap(&b, S("abc"), 0, 5);
  expect("width 0", &b, "a\nb\nc");
  text_wrap(&b, S("\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad"), 5, 0);
  CHECK(text_width(b.data, b.len) == 4);
  buf_clear(&b);
  text_wrap(&b, S(""), 10, 0);
  CHECK(b.len == 0);
  buf_free(&b);
}

static void t_layout(void)
{
  bar_opts hp;
  buffer b;
  box_opts o;
  table_opts t;
  cell cells[6], heads[2], items[5];
  buf_init(&b, MEM_GENERAL, 0);
  memset(&o, 0, sizeof o);
  o.border = BORDER_ASCII;
  o.title = cl("Hi");
  o.spec = cl("red");
  text_box(&b, S("one {bold}two\nthree{/} x"), &o);
  expect("box", &b, "+- Hi ----+\n| one two |\n| three x |\n+---------+");
  o.width = 9;
  text_box(&b, S("one two three"), &o);
  expect("box width", &b, "+- Hi --+\n| one   |\n| two   |\n| three |\n+-------+");
  o.width = 1;
  text_box(&b, S("ab"), &o);
  expect("tiny box", &b, "+---+\n| a |\n| b |\n+---+");
  o.width = 0;
  text_box(&b, S(""), &o);
  expect("empty box", &b, "+- Hi -+\n|      |\n+------+");
  memset(&t, 0, sizeof t);
  heads[0] = cl("Name");
  heads[1] = cl("HP");
  cells[0] = cl("goblin");
  cells[1] = cl("8");
  cells[2] = cl("{green}troll{/}");
  cells[3] = cl("120");
  t.headers = heads;
  t.cols = 2;
  t.align[1] = ALIGN_RIGHT;
  t.border = BORDER_ASCII;
  text_table(&b, cells, 2, &t);
  expect("table", &b, "+--------+-----+\n| Name   |  HP |\n+--------+-----+\n| goblin |   8 |\n| troll  | 120 |\n+--------+-----+");
  t.border = BORDER_NONE;
  t.max_width = 8;
  text_table(&b, cells, 2, &t);
  CHECK(text_width(b.data, b.len) <= 8);
  buf_clear(&b);
  t.border = BORDER_ASCII;
  t.max_width = 1;                       /* cannot fit: as narrow as possible, no loop */
  text_table(&b, cells, 2, &t);
  CHECK(text_width(b.data, b.len) == 9);
  buf_clear(&b);
  items[0] = cl("a");
  items[1] = cl("bb");
  items[2] = cl("ccc");
  items[3] = cl("d");
  items[4] = cl("e");
  text_columns(&b, items, 5, 13);
  expect("columns", &b, "a    ccc  e\nbb   d");
  text_columns(&b, items, 5, 1);
  expect("one column", &b, "a\nb\nc\nd\ne");
  text_list(&b, items, 3);
  expect("list", &b, "a, bb and ccc");
  memset(&hp, 0, sizeof hp);
  hp.label = cl("HP");
  hp.spec = cl("red");
  hp.width = 10;
  text_bar(&b, 12, 20, &hp);
  CHECK(text_width(b.data, b.len) == 21);
  buf_clear(&b);
  text_rule(&b, 12, cl("Go"), cl(""));
  CHECK(text_width(b.data, b.len) == 12);
  buf_clear(&b);
  text_cut(&b, S("{red}abcdef{/}"), 4);
  CHECK(text_width(b.data, b.len) == 4);
  buf_clear(&b);
  text_pad(&b, S("{red}ab{/}"), 5, ALIGN_CENTER);
  expect("pad", &b, " ab  ");
  text_gradient(&b, S("abc"), COLOR_RGB, COLOR_RGB | 0x0000ff);
  CHECK_MEM(b.data, b.len, "{#000000}a{/}{#000080}b{/}{#0000ff}c{/}");
  buf_free(&b);
}

static void t_english(void)
{
  static const char *const plurals[][2] = {
    { "goblin", "goblins" }, { "wolf", "wolves" }, { "Wolf", "Wolves" }, { "torch", "torches" },
    { "ruby", "rubies" }, { "key", "keys" }, { "human", "humans" }, { "old man", "old men" }, { "box", "boxes" }, { "", "" },
    { "sack of flour", "sacks of flour" }, { "loaf of bread", "loaves of bread" }, { "man in black", "men in black" }, { "bottle with a wolf on it", "bottles with a wolf on it" },
    { "Knife of the Elf", "Knives of the Elf" }, { "{red}sack{/} of coal", "sacks of coal" }, { "leather boots", "leather boots" }, { "pair of gloves", "pairs of gloves" },
    { "glass", "glasses" }, { "cutlass", "cutlasses" }, { "lens", "lenses" }, { "octopus", "octopuses" }, { "s", "ses" }, { " of ", " of s" }, { "of flour", "of flours" },
    { "a of ", "a of s" }, { "sack of", "sack ofs" }, { "sack  of  flour", "sack  of  flours" }, { "proof", "proofs" }, { "sack OF flour", "sack OF flours" },
    { "swordsman", "swordsmen" }, { "Fisherman", "Fishermen" }, { "woman", "women" }, { "shaman", "shamans" }, { "talisman", "talismans" }, { "HUMAN", "HUMANs" }, { "man-at-arms", "man-at-arms" }, { "werewolf", "werewolves" },
    { "bookshelf", "bookshelves" }, { "grandchild", "grandchildren" }, { "quarterstaff", "quarterstaves" }, { "swordfish", "swordfish" }, { "reindeer", "reindeer" }, { "mongoose", "mongooses" }, { "goose", "geese" }, { "wild goose", "wild geese" },
    { "box", "boxes" }, { "musk ox", "musk oxen" }, { "ox", "oxen" }, { "fox", "foxes" }, { "belief", "beliefs" }, { "elf", "elves" }, { "half-elf", "half-elves" }, { "shelf", "shelves" }, { "afterlife", "afterlifes" }, { "potato", "potatoes" },
    { "piano", "pianos" }, { "hero of the realm", "heroes of the realm" }, { "dormouse", "dormice" }, { "mouse", "mice" }, { "blouse", "blouses" }, { "die", "dice" }, { "eddie", "eddies" }, { "hoof", "hooves" }, { "roof", "roofs" }, { "ma", "mas" }, { "an", "ans" }
  };
  static const char *const articles[][2] = {
    { "apple", "an apple" }, { "sword", "a sword" }, { "unicorn", "a unicorn" }, { "hour", "an hour" },
    { "{red}axe{/}", "an axe" }, { "uninspired rat", "an uninspired rat" }, { "", "a " },
    { "Excalibur", "Excalibur" }, { "{red}Anna's axe{/}", "Anna's axe" }, { "the old bell", "the old bell" }, { "The bell", "The bell" }, { "a bell", "a bell" }, { "some water", "some water" },
    { "theater", "a theater" }, { "the", "a the" }, { "a", "an a" }, { "ant", "an ant" }, { "somebody", "a somebody" },
    { "unidentified potion", "an unidentified potion" }, { "unidirectional door", "a unidirectional door" }, { "unimpressive rat", "an unimpressive rat" }, { "utility belt", "a utility belt" }, { "utter fool", "an utter fool" },
    { "useless key", "a useless key" }, { "usher", "an usher" }, { "urn", "an urn" }, { "ukulele", "a ukulele" }, { "one-eyed orc", "a one-eyed orc" }, { "onerous task", "an onerous task" }, { "onion", "an onion" },
    { "once proud knight", "a once proud knight" }, { "hourglass", "an hourglass" }, { "horse", "a horse" }, { "heirloom", "an heirloom" }, { "honeycomb", "a honeycomb" }, { "umbrella", "an umbrella" }, { "eel", "an eel" }, { "ewe", "a ewe" },
    { "un", "an un" }, { "uni", "a uni" }, { "u", "an u" }, { "{", "a {" }, { "{red}unidentified{/} ring", "an unidentified ring" }, { "{red}{bold}utility{/}{/} belt", "a utility belt" }, { "12 coins", "a 12 coins" }, { "\303\244pfel", "a \303\244pfel" }
  };
  size_t i;
  buffer b;
  buf_init(&b, MEM_GENERAL, 0);
  for (i = 0; i < ARRAY_LEN(plurals); i++) {
    text_plural(&b, S(plurals[i][0]));
    expect(plurals[i][0], &b, plurals[i][1]);
  }
  for (i = 0; i < ARRAY_LEN(articles); i++) {
    text_article(&b, S(articles[i][0]));
    expect(articles[i][0], &b, articles[i][1]);
  }
  text_capital(&b, S("{red}rat"));
  CHECK_MEM(b.data, b.len, "{red}Rat");
  buf_free(&b);
}

static void t_escape(void)
{
  buffer a, b, c;
  int i, k;
  term_caps caps1 = caps(16, 0);
  buf_init(&a, MEM_GENERAL, 0);
  buf_init(&b, MEM_GENERAL, 0);
  buf_init(&c, MEM_GENERAL, 0);
  for (i = 0; i < 2000; i++) {      /* whatever a player types comes back unchanged */
    static const char *const bits[] = { "{", "}", "red", "{red}", "{{", "/", "{/}", "reset", " ", "x", "#", "on_" };
    buf_clear(&a);
    buf_clear(&b);
    buf_clear(&c);
    for (k = 0; k < 12; k++) buf_add_z(&a, bits[test_below(ARRAY_LEN(bits))]);
    text_escape(&b, a.data, a.len);
    out_render(&c, &caps1, b.data, b.len);
    CHECK(c.len == a.len && memcmp(c.data, a.data, a.len) == 0);
  }
  buf_free(&a);
  buf_free(&b);
  buf_free(&c);
}

/* Random text through every function: no crash, balanced styles, right widths. */
static void t_layout_random(void)
{
  static const char *const bits[] = {
    "{red}", "{/}", "{bold on_blue}", "{reset}", "word", " ", "  ", "\n", "{{", "{", "}",
    "\xe4\xb8\xad", "e\xcc\x81", "\xff", "longerwordhere", "\xf0\x9f\x98\x80", "{#12f}", "a", "\x1b"
  };
  buffer in, out, r;
  int i, k;
  buf_init(&in, MEM_GENERAL, 0);
  buf_init(&out, MEM_GENERAL, 0);
  buf_init(&r, MEM_GENERAL, 0);
  for (i = 0; i < 4000; i++) {
    size_t width = test_below(30);
    box_opts o;
    table_opts t;
    cell cells[4];
    term_caps c = caps(test_below(2) ? 256 : 0, (int)test_below(2));
    buf_clear(&in);
    for (k = (int)test_below(25); k > 0; k--) buf_add_z(&in, bits[test_below(ARRAY_LEN(bits))]);
    if (!in.data) continue;
    buf_clear(&out);
    text_wrap(&out, in.data, in.len, width, test_below(4));
    if (text_width(out.data, out.len) > (width < 2 ? 2 : width))
      fprintf(stderr, "  width %d\n--\n%.*s\n--\n%.*s\n--\n", (int)width, (int)in.len, in.data, (int)out.len, out.data);
    CHECK(text_width(out.data, out.len) <= (width < 2 ? 2 : width));
    memset(&o, 0, sizeof o);
    o.border = (int)test_below(6);
    o.width = width;
    o.align = (int)test_below(3);
    o.title.p = in.data;
    o.title.n = memchr(in.data, '\n', in.len) ? 0 : in.len;
    buf_clear(&out);
    text_box(&out, in.data, in.len, &o);
    if (o.border && width >= 8) {       /* every line exactly as wide as asked */
      const char *p = out.data, *end = out.data + out.len;
      while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        size_t n = nl ? (size_t)(nl - p) : (size_t)(end - p);
        CHECK_U(text_width(p, n), width);
        p += n + 1;
      }
    }
    memset(&t, 0, sizeof t);
    for (k = 0; k < 4; k++) { cells[k].p = in.data; cells[k].n = test_below(in.len + 1); }
    t.cols = 2;
    t.border = (int)test_below(6);
    t.max_width = width;
    buf_clear(&out);
    text_table(&out, cells, 2, &t);
    buf_clear(&r);
    (void)out_render_wrapped(&r, &c, out.data, out.len, 0);
    CHECK(c.colors || !memchr(r.data ? r.data : "", 27, r.len));
    buf_clear(&out);
    text_cut(&out, in.data, in.len, width);
    text_columns(&out, cells, 4, width);
    text_gradient(&out, in.data, in.len, 1, COLOR_RGB | 0x123456);
    text_plural(&out, in.data, in.len);
    text_article(&out, in.data, in.len);
    text_capital(&out, in.data, in.len);
    text_pad(&out, in.data, in.len, width, (int)test_below(3));
    CHECK(buf_err(&out) == ERR_OK);
  }
  buf_free(&in);
  buf_free(&out);
  buf_free(&r);
}

static void t_layout_sweep(void)
{
  buffer out;
  box_opts o;
  table_opts t;
  cell cells[2];
  term_caps c = caps(16, 1);
  memset(&o, 0, sizeof o);
  memset(&t, 0, sizeof t);
  buf_init(&out, MEM_GENERAL, 0);
  o.border = BORDER_LINE;
  o.title = cl("t");
  text_box(&out, S("some text that is long enough to wrap around the box"), &o);
  t.cols = 2;
  cells[0] = cl("a");
  cells[1] = cl("some more text");
  text_table(&out, cells, 1, &t);
  text_columns(&out, cells, 2, 40);
  text_rule(&out, 20, cl("t"), cl("red"));
  (void)out_render_wrapped(&out, &c, "x", 1, 0);
  CHECK(buf_err(&out) == ERR_OK || test_sweeping());
  buf_free(&out);
}

static void t_colors(void)
{
  int i;
  int32_t c;
  style_change s;
  CHECK(color_to_16(1) == 1 && color_to_16(COLOR_RGB | 0xffffff) == 15 && color_to_16(COLOR_RGB) == 0);
  for (i = 0; i < 256; i++) CHECK(color_to_256(i) == i && color_to_16(i) >= 0 && color_to_16(i) < 16);
  for (i = 0; i < 20000; i++) {
    int k = color_to_256(COLOR_RGB | (int32_t)test_below(0x1000000));
    CHECK(k >= 16 && k < 256);
  }
  CHECK(color_parse("#f80", 4, &c) && c == (COLOR_RGB | 0xff8800));
  CHECK(!color_parse("#f8", 3, &c) && !color_parse("#ggg", 4, &c) && !color_parse("256", 3, &c));
  CHECK(!color_parse("", 0, &c) && !color_parse("1000", 4, &c) && color_parse("255", 3, &c) && c == 255);
  CHECK(!style_parse("", 0, &s) && !style_parse("  ", 2, &s) && !style_parse("on_", 3, &s) && !style_parse("red on_bold", 11, &s));
}

/* Any number of columns up to the most there can be, and one more. */
static void t_table_cols(void)
{
  size_t cols = test_row() + 1, border, rows, r, c;
  for (border = 0; border <= BORDER_ASCII; border++) for (rows = 0; rows < 3; rows++) {
    char text[4 * (TABLE_COLS_MAX + 1)][8];
    cell heads[TABLE_COLS_MAX + 1], cells[3 * (TABLE_COLS_MAX + 1)];
    size_t wide = border ? 5 * cols + 1 : 4 * cols - 2, seen = 0, from, i;
    table_opts o;
    buffer b;
    memset(&o, 0, sizeof o);
    for (c = 0; c < cols; c++) { (void)sprintf(text[c], "%c%c", (int)('a' + c % 26), (int)('a' + c / 26)); heads[c] = cl(text[c]); }
    for (r = 0; r < rows; r++) for (c = 0; c < cols; c++) {
      char *z = text[(r + 1) * cols + c];
      (void)sprintf(z, "%02u", (unsigned)(r * 40 + c));
      cells[r * cols + c] = cl(z);
    }
    o.cols = cols;
    o.headers = heads;
    o.border = (int)border;
    o.max_width = 200;
    buf_init(&b, MEM_GENERAL, 0);
    text_table(&b, cells, rows, &o);
    CHECK_OK(buf_err(&b));
    if (cols > TABLE_COLS_MAX) { CHECK_U(b.len, 0); buf_free(&b); continue; }
    for (i = from = 0; i <= b.len; i++) {
      if (i < b.len && b.data[i] != '\n') continue;
      CHECK_U(text_width(b.data + from, i - from), wide);
      from = i + 1;
      seen++;
    }
    CHECK_U(seen, rows + (border ? 4 : 2));
    buf_add_c(&b, 0);
    for (i = r = 0; r < (rows + 1) * cols; r++) {          /* every cell is there, in its order */
      const char *p = strstr(b.data + i, text[r]);
      CHECK(p != NULL);
      i = (size_t)(p - b.data) + 2;
    }
    buf_free(&b);
  }
}

/* Against a second, simpler way to do it: down first, then to the right, and nothing behind the last. */
static void t_columns(void)
{
  int turn;
  for (turn = 0; turn < 200; turn++) {
    char text[40][24], want[4000];
    cell items[40];
    size_t count = test_below(41), width = 1 + test_below(100), widest = 1, cols, high, r, c, k = 0, i;
    buffer b;
    for (i = 0; i < count; i++) {
      size_t n = 1 + test_below(width < 20 ? (uint32_t)width : 20u);
      memset(text[i], 'a' + (int)(i % 26), n);
      text[i][n] = 0;
      items[i] = cl(text[i]);
      if (n > widest) widest = n;
    }
    for (cols = 1; (cols + 1) * widest + cols * 2 <= width; cols++) { }
    for (high = 1; high * cols < count; high++) { }
    want[0] = 0;
    for (r = 0; r < high; r++) {
      if (r) want[k++] = '\n';
      for (c = 0; c < cols && c * high + r < count; c++) k += (size_t)sprintf(want + k, "%-*s", (int)widest + 2, text[c * high + r]);
      while (k > 0 && want[k - 1] == ' ') k--;
      want[k] = 0;
    }
    buf_init(&b, MEM_GENERAL, 0);
    text_columns(&b, items, count, width);
    if (count == 0) { CHECK_U(b.len, 0); } else expect("columns", &b, want);
    buf_free(&b);
  }
}

/* Whatever a script writes, a plain client gets printable ASCII of the same
 * width, or its lines would not fit. One row for each 65536 characters. */
static void t_every_character(void)
{
  static const char *const alike[] = {
    "\xe2\x96\xb2\xe2\x96\xbc\xe2\x97\x80\xe2\x96\xb6", "^v<>", "\xe2\x86\x90\xe2\x86\x91\xe2\x86\x92\xe2\x86\x93", "<^>v",
    "\xe2\x86\x96\xe2\x86\x97\xe2\x86\x98\xe2\x86\x99", "\\/\\/", "\xe2\x9c\x93\xe2\x9c\x97", "vx", "\xe2\x97\x8b\xe2\x97\x8f", "o*"
  };
  term_caps c = caps(0, 0);
  uint32_t cp, from = (uint32_t)test_row() << 16;
  size_t i;
  buffer b;
  char text[8];
  buf_init(&b, MEM_GENERAL, 0);
  for (cp = from; cp < from + 0x10000u; cp++) {
    size_t n;
    if (cp == '\n' || cp == '{' || (cp >= 0xd800 && cp < 0xe000)) continue;
    n = utf8_put(cp, text);
    buf_clear(&b);
    out_render(&b, &c, text, n);
    for (i = 0; i < b.len && b.data[i] >= 0x20 && b.data[i] < 0x7f; i++) { }
    if (i == b.len && b.len == (cp < 0x20 || (cp >= 0x7f && cp < 0xa0) ? 1 : utf8_width(cp))) continue;
    fprintf(stderr, "  U+%04lX becomes %lu bytes\n", UL(cp), UL(b.len));
    CHECK(0);
  }
  for (i = 0; from == 0 && i < ARRAY_LEN(alike); i += 2) expect_render(0, 0, alike[i], alike[i + 1]);
  buf_free(&b);
}

const test_case suite_output[] = {
  { "table_cols", t_table_cols, T_ROWS(TABLE_COLS_MAX + 1) },
  { "columns", t_columns, T_ROWS(20) },
  { "plain", t_plain, T_ROWS(ARRAY_LEN(plain)) },
  { "render", t_render, T_PLAIN },
  { "deep_styles", t_deep_styles, T_PLAIN },
  { "wrap", t_wrap, T_PLAIN },
  { "layout", t_layout, T_PLAIN },
  { "english", t_english, T_PLAIN },
  { "escape", t_escape, T_PLAIN },
  { "layout_random", t_layout_random, T_PLAIN },
  { "layout_sweep", t_layout_sweep, T_SWEEP },
  { "colors", t_colors, T_PLAIN },
  { "every_character", t_every_character, T_ROWS(17) },
  { NULL, NULL, 0 }
};
