// santa: the naughty-or-nice list. It lives in memory, so a restart would
// lose Christmas.
//   ADD name nice|naughty     CHECK name     COUNT
#include "bolt.h"

#define MAX 256
struct child { char name[24]; int nice; };
static struct child list[MAX];
static int count;

PULSE("ADD Mia nice", "CHECK Mia", "COUNT", "ADD Theo naughty", "CHECK Theo", "CHECK Nobody");
LETHAL("ADD Bartholomew-Maximilian-Fitzgerald-von-Christmas-the-Third nice");

static struct child *find(const char *name) {
    for (int i = 0; i < count; i++)
        if (!strcmp(list[i].name, name)) return &list[i];
    return NULL;
}

static void add(const char *name, const char *verdict) {
    char clean[24];
    strncpy(clean, name, sizeof(clean) - 1);
    clean[sizeof(clean) - 1] = '\0';
    int nice = !strcmp(verdict, "nice");
    struct child *c = find(clean);
    if (!c) {
        if (count == MAX) { say("The list is full."); return; }
        c = &list[count++];
        strncpy(c->name, clean, sizeof(c->name) - 1);
        c->name[sizeof(c->name) - 1] = '\0';
    }
    c->nice = nice;
    say("%s is on the %s list.", c->name, nice ? "nice" : "naughty");
}

static void check(const char *name) {
    struct child *c = find(name);
    if (!c) say("Never heard of %s.", name);
    else say("%s has been %s.", c->name, c->nice ? "nice" : "naughty");
}

void request(char *line) {
    char *cmd = word(&line);
    if (!strcmp(cmd, "ADD"))        { char *n = word(&line); add(n, word(&line)); }
    else if (!strcmp(cmd, "CHECK")) check(word(&line));
    else if (!strcmp(cmd, "COUNT")) say("%d children on the list.", count);
    else say("Try ADD, CHECK or COUNT.");
}
