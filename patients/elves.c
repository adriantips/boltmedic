// elves: who works which shift.
//   ASSIGN hour elf     WHO hour     (hours run 0 to 23)
#include "bolt.h"

static char *roster[24];

PULSE("ASSIGN 9 Pip", "WHO 9", "ASSIGN 22 Juniper", "WHO 22", "WHO 3");
LETHAL("ASSIGN 90000000 Pip");

static void assign(int hour, const char *elf) {
    if (hour < 0 || hour > 23) { say("There is no such hour."); return; }
    char *name = malloc(strlen(elf) + 1);
    if (!name) { say("No room for more elves."); return; }
    strcpy(name, elf);
    free(roster[hour]);
    roster[hour] = name;
    say("%s takes %d:00.", name, hour);
}

static void who(int hour) {
    if (hour < 0 || hour > 23) { say("There is no such hour."); return; }
    say(roster[hour] ? "%s is on at %d:00." : "Nobody%s is on at %d:00.",
        roster[hour] ? roster[hour] : "", hour);
}

void request(char *line) {
    char *cmd = word(&line);
    if (!strcmp(cmd, "ASSIGN"))   { int h = atoi(word(&line)); assign(h, word(&line)); }
    else if (!strcmp(cmd, "WHO")) who(atoi(word(&line)));
    else say("Try ASSIGN or WHO.");
}
