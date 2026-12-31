// cards: greeting cards from templates. {name} pulls in another template.
//   SET name text...     PRINT name
#include "bolt.h"

#define MAX 32
struct card { char name[16]; char text[96]; };
static struct card cards[MAX];
static int count;

PULSE("PRINT hello", "SET from Adrian", "PRINT from", "PRINT season", "SET ps See you {when}", "PRINT ps");
LETHAL("LOOP");

static struct card *find(const char *name, int len) {
    for (int i = 0; i < count; i++)
        if ((int)strlen(cards[i].name) == len && !strncmp(cards[i].name, name, (size_t)len)) return &cards[i];
    return NULL;
}

static void set(const char *name, const char *text) {
    if (strlen(name) >= 16 || strlen(text) >= 96 || !*name) { say("That won't fit on a card."); return; }
    struct card *c = find(name, (int)strlen(name));
    if (!c) {
        if (count == MAX) { say("The card rack is full."); return; }
        c = &cards[count++];
        strcpy(c->name, name);
    }
    strcpy(c->text, text);
    say("Card %s saved.", c->name);
}

static int depth[MAX];
static int ndepth;
static void print(const char *text) {
    while (*text) {
        const char *end = *text == '{' ? strchr(text, '}') : NULL;
        if (!end) { say("%c", *text++); continue; }
        struct card *c = find(text + 1, (int)(end - text) - 1);
        if (c) {
            int loop = 0;
            for (int i = 0; i < ndepth; i++)
                if (depth[i] == (int)(c - cards)) { loop = 1; break; }
            if (loop) say("?");
            else {
                depth[ndepth++] = (int)(c - cards);
                print(c->text);
                ndepth--;
            }
        } else say("?");
        text = end + 1;
    }
}

void setup(void) {
    set("name", "friend"); set("when", "at the tree");
    set("hello", "Dear {name}, merry Christmas!");
    set("season", "{hello} {ps}"); set("ps", "Bring cookies.");
}

void request(char *line) {
    char *cmd = word(&line);
    if (!strcmp(cmd, "SET"))        { char *n = word(&line); set(n, line); }
    else if (!strcmp(cmd, "PRINT")) { char *n = word(&line); struct card *c = find(n, (int)strlen(n)); print(c ? c->text : "No such card."); }
    else if (!strcmp(cmd, "LOOP"))  { set("ouro", "A snake eats {boros}"); set("boros", "its tail, {ouro}"); print("{ouro}"); }
    else say("Try SET or PRINT.");
}
